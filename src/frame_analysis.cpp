#include "ui_layout.h"
namespace md {
bool Frame::film(Rect v)const{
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
}
Rect Frame::dualBubble(Rect view)const{
    if(view.h<180)return {};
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
}
Rect Frame::speechPanel(Rect view)const{
    if(view.h<180)return {};
    if(auto active=dualBubble(view);active.w)return active;
    // Floating dialogue has a nearly uniform cream surface, with the portrait
    // at the outer edge. Inspect the text area even if OCR found no words yet.
    for(auto area:{Roi{.611,.148,.258,.113},Roi{.133,.148,.144,.113},Roi{.708,.15,.156,.105}}){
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
bool Frame::cinema(Rect v)const{
    // The PC cinematic has a black footer at 92%, above the keyboard guide.
    int y=v.y+int(v.h*cinemaSampleY),dark=0;
    if(y<0 || y>=h)return false;
    for(int i=1;i<=32;++i){
        auto c=pixels()[y*w+v.x+v.w*i/33];
        dark+=((c&0xf0f0f0)==0);
    }
    return dark>=30;
}
Frame::Hash Frame::hash(Rect r,bool text)const{
    Hash result{};int n=0;
    for(int j=0;j<24;++j)for(int i=0;i<96;++i){
        int value=0;
        for(int dy:{1,3})for(int dx:{1,3}){
            int x=r.x+(4*i+dx)*r.w/384,y=r.y+(4*j+dy)*r.h/96;
            auto p=pixels()[y*w+x];int lum=luminance(p);
            value+=text?(lum>175?60:0):lum/4;
        }
        result[n++]=uint8_t(value);
    }
    return result;
}
namespace {
struct Motion {int cells=0,bands=0;};
Motion motion(const Frame::Hash& a,const Frame::Hash& b){
    Motion m;
    for(size_t i=0;i<a.size();++i){
        if(std::abs(a[i]-b[i])<=36)continue;
        ++m.cells;
        // Top and bottom eighths contain the persistent HUD, not the 3D stage.
        if(i<a.size()/8 || i>=a.size()*7/8)++m.bands;
    }
    return m;
}
}
bool Frame::interiorChanged(const Hash& a,const Hash& b){
    auto m=motion(a,b);
    return m.bands<=28 && m.cells*100>int(a.size())*45;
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
    int changes=0;
    for(size_t i=0;i<a.size();++i)if(std::abs(a[i]-b[i])>45 && ++changes>4)return true;
    return false;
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
        int cx=v.x+MulDiv(refX,v.w,3840),cy=v.y+MulDiv(refY,v.h,2160);
        auto scale=[&](int d){return MulDiv(d,v.h,2160);};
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
