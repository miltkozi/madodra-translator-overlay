#include "frame_observations.h"
#include "portable/unicode.h"
#include "config.h"
#include "scene_router.h"
#include "plate_projection.h"
#include "portable/simd.h"
namespace md {
// Locate the paired four-point stars by their cross and the dark gaps
// between the arms. Search symmetrically so a kana cannot move one edge.
Rect Frame::plateInterior(Rect v,Rect band)const{
    int mid=v.x+v.w/2, cy=band.y+band.h/2;
    if(!supportedView(v.w,v.h) || abs(band.x+band.w/2-mid)>v.w/40 || band.w<v.w/6)return {};
    auto dx=[&](int n){return scaledInt(n,v.w,3840);};
    auto dy=[&](int n){return scaledInt(n,v.h,2160);};
    if(cy<v.y+dy(50) || cy>=v.bottom()-dy(50))return {};
    // Measure the full projected row, including the outermost kana.
    // A mouse pointer on only one side is not a symmetric plate edge.
    return FrameAnalysis::plate(*this,v,band,[&](const PlateProjection& projection) -> Rect {
        auto peak=[&](int sign,int d){return projection.peak(sign,d);};
        int extent=0;
        const bool blended=v.w<600;
        for(int d=dx(75);d<dx(885);++d)
            if(std::min(peak(-1,d),peak(1,d))>=(blended?155:195))extent=d;
        // Blending and the bright shifted A-Q plate can put the outer loop
        // above the ink threshold. Allow for its width in those cases.
        bool shiftedShort=cy<v.y+v.h*73/100 && extent<dx(230);
        if(shiftedShort){
            // Short Latin plates have a wide empty gap between the letters
            // and the star. Walk outward through that gap to the first bright
            // edge, before the decorative loop, even when the two blend.
            auto innerEdge=[&](int sign,int d){
                int gap=std::max(peak(sign,d-dx(20)),peak(sign,d-dx(32)));
                if(gap>130 || peak(sign,d)<155 || peak(sign,d)-gap<55)return false;
                int center=0,loop=0;
                for(int j=0;j<=dx(25);++j)center=std::max(center,peak(sign,d+j));
                for(int j=dx(42);j<=dx(90);++j)loop=std::max(loop,peak(sign,d+j));
                return center>190 && loop>110;
            };
            for(int d=dx(84);d<=dx(155);++d){
                if(!innerEdge(-1,d) || !innerEdge(1,d))continue;
                int half=d-int(std::ceil(12.*v.w/3840));
                return {mid-half,band.y,2*half,band.h};
            }
        }
        int first=blended || shiftedShort?extent-dx(92):extent+dx(32);
        if(v.h<720){
            // A downsampled star has a plateau several pixels across.
            // Use the center of the outermost matching run, not its first
            // high-contrast pixel (which may be a stroke within a kana).
            auto ornament=[&](int sign,int d){
                int star=peak(sign,d);
                int gap=std::max(peak(sign,d-dx(36)),peak(sign,d-dx(48)));
                if(star<145 || star-gap<=38 || peak(sign,d+dx(115))>star-26)return false;
                int loop=0,ink=0;
                for(int j=dx(32);j<=dx(78);++j)loop=std::max(loop,peak(sign,d+j));
                for(int j=dx(65);j<=dx(133);++j)ink=std::max(ink,peak(sign,d-j));
                return loop>=68 && ink>=85;
            };
            int start=0,end=0;
            for(int d=dx(880);d>=std::max(dx(100),first);--d){
                if(!ornament(-1,d) || !ornament(1,d)){
                    if(end)break;
                    continue;
                }
                if(!end)end=d;
                start=d;
            }
            if(end){
                int half=(start+end+1)/2-dx(32);
                return {mid-half,band.y,2*half,band.h};
            }
            return {};
        }
        auto star=[&](int x,int y){
            auto at=[&](int i,int j){return luminance(pixels()[size_t(y+dy(j))*w+x+dx(i)]);};
            int core=at(0,0);
            if(core<138)return false;
            for(int sign:{-1,1}){
                if(at(13*sign,0)<core-33 || at(0,13*sign)<core-33)return false;
                if(at(13*sign,13)>core-32 || at(13*sign,-13)>core-32)return false;
            }
            return true;
        };
        for(int d=std::max(first,dx(82));d<=dx(890);++d){
            for(int y=cy-dy(12);y<=cy+dy(12);++y){
                if(!star(mid+d,y) || !star(mid-d-1,y))continue;
                int half=d-dx(32);
                return {mid-half,band.y,2*half,band.h};
            }
        }
        return {};
    });
}
Rect speakerCaption(const Frame& frame,Rect view,Rect box,std::wstring_view name){
    auto r=safeCaption(box,BlockKind::Speaker,view,false);
    int mid=view.x+view.w/2;
    if(r.x+r.right()!=2*mid || name.empty() || !r.h)return r;
    Rect band{mid-view.w/4,r.y,view.w/2,r.h};
    if(auto plate=frame.plateInterior(view,band);plate.w)return plate;
    int expected=name==L"A-Q"?72:40*int(std::min<size_t>(scalarCount(name),24));
    int half=std::min(r.w/2,scaledInt(expected+12,view.w,3840));
    return {mid-half,r.y,2*half,r.h};
}

bool Frame::movie(Rect v)const{
    return FrameAnalysis::get(*this,v,&FrameAnalysis::movie,[&]() -> bool {
        if(!supportedView(v.w,v.h))return false;
        // The player keeps the mouse, Y and mouse caps even on a black hold.
        auto cap=[&](int x){
            auto r=hudBox(v,x,2060,x+44,2128);
            int lit=0;
            for(int i=0;i<8;++i)for(int j=0;j<8;++j)
                lit+=luminance(pixels()[size_t(r.y+j*r.h/8)*w+r.x+i*r.w/8])>178;
            return lit>=23;
        };
        if(!std::ranges::all_of(hud::playerKeys,cap) || std::ranges::any_of(hud::otherKeys,cap))return false;
        int dark=0;
        for(int y:{20,80,920,934})for(int i=1;i<=24;++i)
            dark+=luminance(pixels()[size_t(v.y+v.h*y/1000)*w+v.x+v.w*i/25])<(y>900?32:14);
        return dark>=93 && strokeCount(hud::moviePlay.pixels(v))>=12 &&
               strokeCount(hud::movieSkip.pixels(v))>=12;
    });
}
bool Frame::film(Rect v,bool keyboard)const{
    return FrameAnalysis::get(*this,v,keyboard?&FrameAnalysis::film:&FrameAnalysis::filmNoKeys,[&]() -> bool {
        if(keyboard && movie(v))return true;
        if(v.h<100 || v.w<200)return false;
        // The video player has two deep, black letterbox bars. Require a non-black image between them.
        int black=0,lit=0;
        for(int i=1;i<=20;++i){
            int x=v.x+v.w*i/21;
            auto at=[&](int y){return pixels()[(v.y+v.h*y/100)*w+x]&0xffffff;};
            for(int y:{10,13,84,87})if((at(y)&0xf8f8f8)==0)++black;
            if(at(48)&0xe0e0e0)++lit;
        }
        // The subtitle itself can cover the 87% row. A thin letterbox only
        // extends to 9%, and must not move the dialogue into the bottom bar.
        return black>=68 && lit>=3;
    });
}
Rect Frame::dualBubble(Rect view,bool keyboard)const{
    return FrameAnalysis::get(*this,view,keyboard?&FrameAnalysis::dual:&FrameAnalysis::dualNoKeys,[&]() -> Rect {
        if(view.h<180 || foreground(*this,view,keyboard).close)return {};
        // Require both a cream panel and the opposite dimmed surface.
        auto color=[&](int x,int y){
            auto p=pixels()[size_t(view.y+view.h*y/1000)*w+view.x+view.w*x/1000];
            int r=p>>16&255,g=p>>8&255,b=p&255;
            if(r>195 && g>190 && b>170 && r-b>4 && r-b<38)return 1;
            if(g>35 && g<123 && std::max({r,g,b})-std::min({r,g,b})<31)return -1;
            return 0;
        };
        auto surface=[&](int x){
            int score=0;
            for(int i=0;i<10;++i)for(int y=150;y<250;y+=10)score+=color(x+i*11,y);
            return score;
        };
        int left=surface(135),right=surface(735);
        if(!((left>=70 && right<=-75) || (right>=70 && left<=-75)))return {};
        // Follow the cream fill toward the middle. Bubble width changes with
        // the line, so a fixed half-screen crop also captures the railing.
        int step=left>0?5:-5, edge=left>0?160:810, misses=0;
        for(int x=edge;std::abs(x-500)>48;x+=step){
            int hits=0;
            for(int y=150;y<250;y+=10)hits+=color(x,y)==1;
            if(hits>=5){edge=x;misses=0;}
            else if(++misses==3)break;
        }
        int start=left>0?112:edge, end=left>0?edge:888;
        return Roi{start/1000.,.125,(end-start)/1000.,.142}.pixels(view);
    });
}
Rect Frame::speechPanel(Rect view,bool keyboard)const{
    return FrameAnalysis::get(*this,view,keyboard?&FrameAnalysis::speech:&FrameAnalysis::speechNoKeys,[&]() -> Rect {
        if(view.h<180 || foreground(*this,view,keyboard).close)return {};
        // Pale bedroom walls also match the cream fill. A full dialogue
        // keyboard strip cannot belong to a floating map bubble.
        if(keyboard && guideLayout(*this,view)==GuideLayout::Story)return {};
        if(auto active=dualBubble(view,keyboard);active.w)return active;
        // Floating dialogue has a nearly uniform cream surface, with the portrait
        // at the outer edge. Inspect the text area even if OCR found no words yet.
        for(auto area:{hud::rightHeading,hud::leftHeading,hud::partyHeading}){
            if(area.x>.7){
                // The paired, shorter panels have dark space at the inner edge.
                // A bright sky behind a story scene is not a bubble.
                auto p=pixels()[size_t(view.y+view.h/5)*w+view.x+view.w*64/100];
                if((p>>8&255)>158)continue;
            }
            auto r=area.pixels(view);
            int cream=0;
            for(int y=0;y<12;++y)for(int x=0;x<32;++x){
                auto p=pixels()[(r.y+(2*y+1)*r.h/24)*w+r.x+(2*x+1)*r.w/64];
                int red=p>>16&255,g=p>>8&255,b=p&255;
                cream+=red>195 && g>190 && b>175 && red-b>4 && red-b<36;
            }
            if(cream>=300)return r;
        }
        return {};
    });
}
Rect Frame::speechInkBounds(Rect panel)const{
    if(!panel.w)return panel;
    auto v=view();
    // dualBubble already traces the exact cream surface. Never extend past
    // its inner feathered rim into moving labyrinth backgrounds.
    if(dualBubble(v).w){
        int trim=std::min(panel.w/6,std::max(2,v.w/80));
        if(panel.x+panel.w/2<v.x+v.w/2)panel.w=std::max(1,panel.w-trim);
        else{panel.x+=trim;panel.w=std::max(1,panel.w-trim);}
        return panel;
    }
    // The cream detector only needs the quiet end near the portrait.
    // Track the full writing area, including the last kana near the middle.
    int inset=scaledInt(1460,v.w,3840);
    if(panel.x+panel.w/2<v.x+v.w/2)panel.w=std::max(panel.w,v.x+inset-panel.x);
    else{
        int left=std::min(panel.x,v.right()-inset);
        panel.w=panel.right()-left;
        panel.x=left;
    }
    return panel;
}
unsigned Frame::pickupRows(Rect v)const{
    return FrameAnalysis::get(*this,v,&FrameAnalysis::pickups,[&]() -> unsigned {
        // The chest, book and portrait all have bright outlines within the
        // same dark square. Check each row separately while the stack scrolls.
        unsigned rows=0;
        for(int i=0;i<3;++i){
            int y=hud::pickupY(i);
            auto icon=hudBox(v,74,y-35,161,y+36);
            int gold=0,dark=0,midtones=0;
            for(int j=0;j<16;++j)for(int k=0;k<20;++k){
                auto p=pixels()[size_t(icon.y+j*icon.h/16)*w+icon.x+k*icon.w/20];
                gold+=(p>>16&255)>174 && (p>>8&255)>155 && (p&255)+10<(p>>16&255);
                dark+=luminance(p)<126;
                midtones+=luminance(p)<163;
            }
            // The open-book toast has a translucent beige fill over white
            // clouds. Confirm a dense gold outline and a long title there.
            bool book=gold>=36 && midtones>=202 && strokeCount(hudBox(v,605,y-34,928,y+35))>=14;
            if(gold>=18 && (dark>=130 || book) && strokeCount(hudBox(v,185,y-34,610,y+35))>=14)
                rows|=1u<<i;
        }
        return rows;
    });
}
int Frame::strokeCount(Rect r)const{
    // Count local text-scale edges rather than brightness. A flat patch
    // changing from shadow to sunlight adds no strokes.
    int count=0;
    int prev[12]{};
    for(int j=0;j<12;++j){
        int last=0;
        auto row=pixels().data()+(r.y+(2*j+1)*r.h/24)*w+r.x;
        for(int i=0;i<12;++i){
            auto p=row[(2*i+1)*r.w/24];
            int v=luminance(p);
            count+=i && std::abs(v-last)>62;
            count+=j && std::abs(v-prev[i])>62;
            prev[i]=last=v;
        }
    }
    return count;
}
bool Frame::cinema(Rect v,bool keyboard)const{
    return FrameAnalysis::get(*this,v,keyboard?&FrameAnalysis::cinema:&FrameAnalysis::cinemaNoKeys,[&]() -> bool {
        // The PC cinematic has a black footer at 92%, above the keyboard guide.
        int y=v.y+int(v.h*cinemaSampleY),dark=0;
        if(y<0 || y>=h)return false;
        for(int i=1;i<=32;++i){
            auto c=pixels()[y*w+v.x+v.w*i/33];
            dark+=((c&0xf0f0f0)==0);
        }
        // On small views the first bar row mixes with the bottom of the
        // picture. Check the next interior row before rejecting letterboxing.
        if(dark<30 && v.h<540 && y+1<v.bottom() && y+1<h){
            dark=0;
            for(int i=1;i<=32;++i)dark+=(pixels()[(y+1)*w+v.x+v.w*i/33]&0xf0f0f0)==0;
        }
        if(dark<30)return false;
        if(!supportedView(v.w,v.h))return true;
        // Dialogue can look like a second plate directly below the shifted
        // one. Resolve ambiguous rows with the independent shortcut strip.
        auto strip=keyboard?storyKeyboard(*this,v):GuideLayout::None;
        if(strip==GuideLayout::ShortStory)return true;
        auto band=LayoutConfig{}.regions[0];
        bool normal=plateInterior(v,band.pixels(v)).w!=0;
        if(normal && strip==GuideLayout::Story)return false;
        band.y-=cinemaShift;
        bool shifted=plateInterior(v,band.pixels(v)).w!=0;
        return shifted || !normal;
    });
}
namespace {
// Keep flat highlights below the stroke threshold even when the entire
// backdrop is brighter than 175. Scale the shadow search to the viewport.
int textSample(int lum,int low){
    if(lum<=172)return 0;
    // Grade both brightness and edge strength. A one-level change near
    // the old 48-point cutoff must not switch an entire glyph on or off.
    int light=std::min(16,lum-172);
    return light*(14+std::clamp(lum-low,0,46))/16;
}
}
// Keep full shading for fades. A sparse gold edge flag distinguishes
// dim lettering from a static dark wall even when few cells change.
Frame::Hash Frame::episodeHash(Rect r)const{
    auto signature=hash(r,false);
    int hits=0,step=std::max(1,r.h/50);
    for(int y=r.y;y<r.bottom() && hits<16;y+=step){
        auto row=pixels().data()+size_t(y)*w;
        for(int x=r.x+2*step;x<r.right();x+=step){
            auto p=row[x];
            int red=p>>16&255,green=p>>8&255,blue=p&255;
            if(red>115 && red-blue>22 && red>green+4 && green>blue+8 &&
                luminance(p)>luminance(row[x-2*step])+25)++hits;
        }
    }
    signature.front()=hits>=16?255:0;
    return signature;
}
Frame::Hash Frame::hash(Rect r,bool text,bool outline,bool color,bool pill,bool letterbox)const{
    Hash result{};int n=0;
    const auto dataView=pixels();
    const int radius=std::max(1,std::min(w/640,h/360));
    struct Column {int x,sx;};
    std::array<Column,192> columns;
    for(int i=0;i<192;++i){
        int x=r.x+(2*i+1)*r.w/384;
        columns[i]={x,std::min({radius,x,w-1-x})};
    }
    for(int j=0;j<24;++j){
        struct Row {const uint32_t* start;int sy;};
        auto row=[&](int dy){
            int y=r.y+(4*j+dy)*r.h/96;
            return Row{dataView.data()+size_t(y)*w,std::min({radius,y,h-1-y})*w};
        };
        const Row rows[]{row(1),row(3)};
        for(int i=0;i<192;i+=2){
            int value=0;
            for(auto [start,sy]:rows)for(int k=i;k<i+2;++k){
                auto [x,sx]=columns[k];
                auto p=start+x;
                int lum=luminance(*p);
                if(!text){value+=lum/4;continue;}
                if(!outline){value+=lum>175?60:0;continue;}
                if(pill && lum<=172)continue;
                // Letterbox ink can be dim or neutral. It needs a local black edge.
                bool film=letterbox && lum>100;
                bool colored=(color || film) && coloredInk(*p);
                if(lum<=172 && !film && !colored)continue;
                int l=luminance(p[-sx]),right=luminance(p[sx]);
                int up=luminance(p[-sy]),down=luminance(p[sy]);
                if(pill && (l<135)+(right<135)+(up<135)+(down<135)<2)continue;
                int low=std::min({l,right,up,down});
                if((film && low<48) || (colored && low<92 && lum>low+22))value+=60;
                else value+=textSample(lum,low);
            }
            result[n++]=uint8_t(value);
        }
    }
    return result;
}
namespace {
struct Motion {int cells=0,bands=0;};
Motion motion(const Frame::Hash& a,const Frame::Hash& b){
    // Keep both HUD eighths separate from the stage, even at block boundaries.
    const size_t band=a.size()/8,end=a.size()-band;
    auto count=[&](size_t start,size_t length){
        return simd::differences<36>(a.data()+start,b.data()+start,length);
    };
    int bands=count(0,band)+count(end,band);
    return {bands+count(band,end-band),bands};
}
}
bool Frame::interiorChanged(const Hash& a,const Hash& b){
    auto m=motion(a,b);
    return m.bands<=28 && m.cells*100>int(a.size())*45;
}
bool Frame::panelChanged(const Hash& a,const Hash& b){
    // Fractional row travel can average alternating text bands into gray
    // rows with no matching integer displacement. Look for broad changes
    // of alternating polarity across the same columns, skipping quiet rows.
    for(int x=0;x<=64;x+=8){
        int previous=0,reversals=0;
        for(int y=3;y<21;++y){
            int brighter=0,darker=0;
            for(int i=96*y+x;i<96*y+x+32;++i){
                int delta=int(a[i])-b[i];
                brighter+=delta>28;
                darker+=delta< -28;
            }
            int sign=brighter>=24?1:darker>=24?-1:0;
            if(!sign)continue;
            if(previous==-sign && ++reversals>=3)return true;
            previous=sign;
        }
    }
    // A moving portrait can change most of one tile on a stationary menu.
    // Look for the same vertical displacement in two independent parts of
    // a list. Check both directions so a brightening panel cannot match by
    // shifting its new highlights onto unrelated old ones.
    for(int y=3;y<=15;y+=3){
        std::array<int,7> first;
        first.fill(-1);
        for(int x=0;x<=80;x+=8){
            int cells=0,rows=0;
            for(int j=y;j<y+6;++j){
                int hits=0;
                for(int i=96*j+x;i<96*j+x+16;++i)hits+=std::abs(a[i]-b[i])>28;
                cells+=hits;
                rows+=hits>=3;
            }
            if(rows<3 || cells<20)continue;
            for(int dy:{-3,-2,-1,1,2,3}){
                int forward=0,reverse=0;
                for(int j=y;j<y+6;++j)for(int i=96*j+x;i<96*j+x+16;++i){
                    if(std::abs(a[i]-b[i])<=28)continue;
                    forward+=std::abs(a[i]-b[i+96*dy])<=18;
                    reverse+=std::abs(b[i]-a[i-96*dy])<=18;
                }
                if(std::min(forward,reverse)*3<cells*2)continue;
                auto& column=first[dy+3];
                if(column<0)column=x;
                else if(x-column>=16)return true;
            }
        }
    }
    return false;
}
bool Frame::sceneCut(const Hash& a,const Hash& b,int percent){
    auto m=motion(a,b);
    // A large pan behind fixed controls is common during combat.
    return m.bands>28 && m.cells*100>int(a.size())*percent &&
           (m.bands>48 || m.cells*100>int(a.size())*45);
}
bool Frame::changed(const Hash& a,const Hash& b,bool text){
    if(!text){
        auto m=motion(a,b);
        return m.bands>60 || (m.cells>275 && m.bands>40) || (m.bands>28 && m.cells*100>int(a.size())*45);
    }
    return simd::differences<45,5>(a.data(),b.data(),a.size())==5;
}
bool Frame::whiteout(Rect v)const{
    if(v.w<1 || v.h<1)return false;
    constexpr int cols=64,rows=40,limit=cols*rows*8/100;
    int dark=0;
    const auto dataView=pixels();
    for(int j=0;j<rows;++j){
        int y=v.y+(9+2*j)*v.h/100; // Cell centers over the interior 8%..88%.
        auto row=dataView.data()+size_t(y)*w;
        for(int i=0;i<cols;++i){
            int x=v.x+(2*i+1)*v.w/(2*cols);
            if(luminance(row[x])<242 && ++dark>limit)return false;
        }
    }
    return true;
}
bool Frame::hasAdvanceDiamond(Rect v,bool cinematic)const{
    if(v.w<320 || v.h<180)return false;
    auto frame=pixels();
    // Coordinates below are measured in a 3840x2160 reference viewport.
    // The bright star sits above the center of the bouncing advance marker.
    auto match=[&](int refX,int refY){
        int cx=v.x+scaledInt(refX,v.w,3840),cy=v.y+scaledInt(refY,v.h,2160);
        auto scale=[&](int d){return scaledInt(d,v.h,2160);};
        int step=std::max(1,scale(2));
        for(int y=cy-scale(20);y<=cy+scale(20);y+=step)
        for(int x=cx-scale(4);x<=cx+scale(4);++x){
            auto at=[&](int dx,int dy){return luminance(frame[size_t(y+scale(dy))*w+x+scale(dx)]);};
            int core=at(0,0);
            if(core<140)continue;
            int bright=0,dark=0;
            for(int sign:{-1,1}){
                bright+=at(sign*10,0)>=core-40;
                bright+=at(0,sign*10)>=core-40;
                dark+=at(sign*27,0)<core-60;
                dark+=at(sign*12,12)<core-60;
                dark+=at(sign*12,-12)<core-60;
            }
            if(bright>=3 && dark>=5 && at(0,-27)<core-60)return true;
        }
        return false;
    };
    // The PC letterbox moves the marker left as well as up. Allow the
    // vertically shifted variant on layouts retaining the right alignment.
    return cinematic?(match(3304,1770) || match(3458,1803)):match(3458,1935);
}
}
