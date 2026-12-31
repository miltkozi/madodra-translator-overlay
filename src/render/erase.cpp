#include "erase.h"
#include <tuple>

namespace md {
// Retain the middle third on each channel to reject strokes and sparkles.
static bool brightInterior(const Frame& f,Rect b){
    int bright=0;
    auto pixels=f.pixels();
    for(int j=0;j<8;++j){
        int y=std::clamp(b.y+(2*j+1)*b.h/16,0,f.h-1);
        for(int i=0;i<12;++i){
            int x=std::clamp(b.x+(2*i+1)*b.w/24,0,f.w-1);
            bright+=luminance(pixels[size_t(y)*f.w+x])>=195;
        }
    }
    return bright>=48; // upper median of the 96 samples
}
namespace {
struct Histogram {
    int channels[3][256]{};
    int count=0,lum=0;
    void add(uint32_t pixel,int weight){
        for(int c=0;c<3;++c)channels[c][pixel>>(8*c)&255]+=weight;
        count+=weight;
        lum+=weight*luminance(pixel);
    }
    uint32_t middle()const{
        // Intersect each bin with the sorted half-open interval [n/3,n-n/3).
        const int trim=count/3, end=count-trim;
        uint32_t color=0;
        for(int c=0;c<3;++c){
            int index=0,sum=0;
            for(int value=0;value<256 && index<end;++value){
                int next=index+channels[c][value];
                sum+=value*std::max(0,std::min(next,end)-std::max(index,trim));
                index=next;
            }
            color|=uint32_t(sum/(end-trim))<<(8*c);
        }
        return color;
    }
};
struct EraseScratch {
    std::vector<uint8_t> dist,known;
    std::vector<uint32_t> colors;
    std::vector<int> wave;
    std::vector<std::array<uint32_t,2>> strips;
};
thread_local EraseScratch scratch;
}
void releaseEraseScratch() noexcept {scratch={};}
void releaseReconstructionScratch() noexcept {
    std::vector<uint8_t>().swap(scratch.known);
    std::vector<uint32_t>().swap(scratch.colors);
    std::vector<int>().swap(scratch.wave);
}

static uint32_t backdrop(const Frame& f,Rect b,bool guide=false,bool cardStrip=false){
    if(b.w<=0 || b.h<=0)return 0x191a21;
    Histogram samples,lateral;
    const int weight=std::clamp(b.w/b.h,1,12);
    auto pixels=f.pixels();
    auto add=[&](int x,int y,bool side){
        if(x<0 || y<0 || x>=f.w || y>=f.h)return;
        auto p=pixels[size_t(y)*f.w+x];
        if(guide && (x<b.x || luminance(p)>145))return;
        samples.add(p,side?weight:1);
        if(side)lateral.add(p,1);
    };
    for(int d=2;d<=4;++d){
        for(int x=b.x;x<b.right();++x){
            add(x,b.y-d,false);
            add(x,b.bottom()+d-1,false);
        }
        for(int y=b.y;y<b.bottom();++y){
            add(b.x-d,y,true);
            add(b.right()+d-1,y,true);
        }
    }
    if(!samples.count)return guide?backdrop(f,b):pixels[size_t(b.y)*f.w+b.x]&0xffffff;
    int vertN=samples.count-weight*lateral.count;
    int vertLum=samples.lum-weight*lateral.lum;
    bool white=cardStrip && !guide && b.w<f.w/2 && vertN>0 && lateral.count &&
               lateral.lum>=lateral.count*195 && vertLum<vertN*150 && brightInterior(f,b);
    return (white?lateral:samples).middle();
}
// Reconstruct gradients across the erased glyphs. Short strips on both sides of
// each column track changes in scenery underneath the translucent dialogue UI.
static uint32_t mixColor(uint32_t a,uint32_t b,int weight){
    // Two independent 16-bit lanes. Even with rounding, the largest
    // weighted channel sum is 255*256+128, so red and blue never carry.
    constexpr uint32_t rb=0x00ff00ff;
    auto w=uint32_t(weight);
    auto pair=((a&rb)*(256-w)+(b&rb)*w+0x00800080u)>>8;
    auto green=((a&0xff00)*(256-w)+(b&0xff00)*w+0x8000u)>>8;
    return (pair&rb)|(green&0xff00);
}
// A bright glyph mask leaves the original icon rim and textured scenery
// intact between strokes. Extend nearby unmasked colors inward in successive
// rings, then smooth inside the mask to avoid horizontal or vertical streaks.
static bool eraseLightInk(OwnedFrame& dst,const Frame& src,Rect b,uint32_t rgb,double opacity,bool guide,int limit,bool includeColor,bool fast=false){
    int pad=std::clamp(b.h/12,2,7),radius=pad+2;
    int left=std::max(0,b.x-radius),right=std::min(src.w,b.right()+radius);
    int top=std::max(0,b.y-radius),bottom=std::min(src.h,b.bottom()+radius);
    if(guide){left=b.x;right=b.right();top=b.y;bottom=b.bottom();}
    bottom=std::min(bottom,limit);
    int w=right-left,h=bottom-top,bright=0;
    if(w<=0 || h<=0)return false;
    auto pixels=src.pixels();
    // A rare oversized crop should not set the worker's retained high water mark.
    EraseScratch overflow;
    auto& work=size_t(w)*h<=256*1024?scratch:overflow;
    auto& dist=work.dist;
    // All later predicates distinguish only distances up to radius.
    const int limitDistance=radius+1;
    dist.resize(size_t(w)*h);
    for(int y=0;y<h;++y){
        auto row=dist.data()+size_t(y)*w;
        auto input=pixels.data()+size_t(y+top)*src.w+left;
        const bool insideRow=y+top>=b.y && y+top<b.bottom();
        int last=limitDistance;
        for(int x=0;x<w;++x){
            auto pixel=input[x];
            bool ink=insideRow && x+left>=b.x && x+left<b.right() &&
                     (luminance(pixel)>=199 || (includeColor && coloredInk(pixel)));
            bright+=ink;
            int above=y?row[x-w]+1:limitDistance;
            last=ink?0:std::min({last+1,above,limitDistance});
            row[x]=uint8_t(last);
        }
    }
    if(!validInkDensity(bright,w,h))return false;
    for(int y=h-1;y>=0;--y){
        auto row=dist.data()+size_t(y)*w;
        int next=limitDistance;
        for(int x=w-1;x>=0;--x){
            int below=y+1<h?row[x+w]+1:limitDistance;
            next=std::min({next+1,below,int(row[x])});
            row[x]=uint8_t(next);
        }
    }
    if(fast){
        // For a live patch interpolate between the nearest clean pixels
        // on each scanline. This bounds the fill to two linear passes,
        // retaining exactly the same feathered glyph mask.
        for(int y=0;y<h;++y){
            auto offset=size_t(top+y)*src.w+left;
            auto edge=[&](int x){
                if(x<0 || x>=w || luminance(pixels[offset+x])>183)return rgb;
                return pixels[offset+x]&0xffffffu;
            };
            for(int x=0;x<w;){
                if(dist[y*w+x]>radius){++x;continue;}
                int start=x;
                while(x<w && dist[y*w+x]<=radius)++x;
                auto a=edge(start-1),beyond=edge(x);
                for(int j=start;j<x;++j){
                    auto color=mixColor(a,beyond,256*(j-start+1)/(x-start+1));
                    int alpha=int(255*opacity*(dist[y*w+j]==radius?.5:1.));
                    auto& d=dst.data[offset+j];
                    if(alpha==255){d=0xff000000u|color;continue;}
                    uint32_t v=(alpha+((d>>24)*(255-alpha)+127)/255)<<24;
                    for(int c:{0,8,16})v|=((((color>>c)&255)*alpha+((d>>c)&255)*(255-alpha)+127)/255)<<c;
                    d=v;
                }
            }
        }
        return true;
    }
    auto& colors=work.colors;colors.resize(dist.size());
    auto& wave=work.wave;wave.clear();
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        int i=y*w+x;
        colors[i]=pixels[(y+top)*src.w+x+left]&0xffffff;
        if(dist[i]<=radius)continue;
        if((x && dist[i-1]<=radius) || (x+1<w && dist[i+1]<=radius) ||
           (y && dist[i-w]<=radius) || (y+1<h && dist[i+w]<=radius))wave.push_back(i);
    }
    auto& known=work.known;known.resize(dist.size());
    // Cache eligibility as well as visitation. A bright neighbour still
    // participates in the flood fill, but never contributes to an average.
    constexpr uint8_t usable=1,brightPixel=2;
    auto classify=[](uint32_t color){return luminance(color)<=183?usable:brightPixel;};
    for(size_t i=0;i<dist.size();++i)known[i]=dist[i]>radius?classify(colors[i]):0;
    auto neighbours=[&](int i,auto visit){
        if(i%w)visit(i-1);
        if(i%w+1<w)visit(i+1);
        if(i>=w)visit(i-w);
        if(i+w<w*h)visit(i+w);
    };
    auto average=[&](int i){
        int weight=0;std::array<int,3> sums{};
        neighbours(i,[&](int j){
            if(known[j]!=usable)return;
            int wt=std::abs(j-i)==1?3:2;
            for(int k=0;k<3;++k)sums[k]+=wt*((colors[j]>>(8*k))&255);
            weight+=wt;
        });
        if(!weight)return rgb;
        uint32_t result=0;
        for(int k=0;k<3;++k)result|=uint32_t((sums[k]+weight/2)/weight)<<(8*k);
        return result;
    };
    size_t firstMasked=wave.size();
    for(size_t i=0;i<wave.size();++i)neighbours(wave[i],[&](int j){
        if(known[j])return;
        colors[j]=average(j);known[j]=classify(colors[j]);wave.push_back(j);
    });
    if(wave.size()==firstMasked)return false;
    // Most interior pixels use all four neighbours. Keep the same 3:2
    // horizontal/vertical weights and rounding with a constant divisor.
    auto smooth=[&](int j){
        int x=j%w;
        if(x && x+1<w && j>=w && j+w<w*h &&
           (known[j-1]&known[j+1]&known[j-w]&known[j+w])==usable){
            uint32_t result=0;
            for(int k:{0,8,16}){
                auto channel=[&](int p){return (colors[p]>>k)&255u;};
                auto sum=3*(channel(j-1)+channel(j+1))+2*(channel(j-w)+channel(j+w));
                result|=((sum+5)/10)<<k;
            }
            return result;
        }
        return average(j);
    };
    // In-place smoothing depends on visit order. Two forward/backward
    // pairs leave the original BFS order intact for reconstruction.
    auto update=[&](int j){colors[j]=smooth(j);known[j]=classify(colors[j]);};
    for(int pair=0;pair<2;++pair){
        for(size_t i=firstMasked;i<wave.size();++i)update(wave[i]);
        for(size_t i=wave.size();i>firstMasked;--i)update(wave[i-1]);
    }
    // Every masked distance is at most radius. Only the outer ring is feathered.
    const int interior=int(255*opacity),edge=int(255*opacity*.5);
    for(size_t i=firstMasked;i<wave.size();++i){
        int j=wave[i],x=j%w,y=j/w;
        auto color=colors[j];
        int alpha=dist[j]==radius?edge:interior;
        auto& d=dst.data[(y+top)*src.w+x+left];
        if(alpha==255){d=0xff000000u|color;continue;}
        uint32_t v=(alpha+((d>>24)*(255-alpha)+127)/255)<<24;
        for(int c:{0,8,16})v|=((((color>>c)&255)*alpha+((d>>c)&255)*(255-alpha)+127)/255)<<c;
        d=v;
    }
    return true;
}
static void feather(OwnedFrame& dst,const Frame& src,Rect b,uint32_t rgb,const Block& block,double opacity,bool guide,int limit,bool fast=false){
    if(b.w<=0 || b.h<=0)return;
    const bool dialogue=block.kind==BlockKind::Dialogue;
    const int lumBg=luminance(rgb);
    const bool warmGold=lumBg>=120 && int(rgb>>16&255)>int(rgb&255)+55;
    // The grey Batch Skip note straddles the bright-ink threshold. Reconstruct the
    // full line from its margins so isolated strokes cannot survive.
    const bool footnote=block.kind==BlockKind::Ui && block.clipped && block.ja.starts_with(L"※対象コンテンツ");
    if(lumBg<145 && !warmGold && !footnote && eraseLightInk(dst,src,b,rgb,opacity,guide,limit,dialogue && lumBg<55,fast))return;
    int fx=std::max(4,int(b.h*(dialogue?.95:.36))),fy=std::clamp(b.h/8,2,9);
    int left=std::max(0,b.x-fx-2),right=std::min(dst.w,b.right()+fx+2);
    if(guide){left=b.x;right=b.right();}
    auto& strips=scratch.strips;
    strips.resize(right-left);
    const int radius=std::clamp(b.h/10,2,12);
    auto pixels=src.pixels();
    for(int side:{0,1}){
        std::array<int,3> sum{};
        int count=0;
        // The eligibility test depends on the backdrop, never on the center x.
        auto column=[&](int x,int sign){
            if(x<0 || x>=src.w)return;
            for(int d=2;d<=4;++d){
                int y=side?b.bottom()+d-1:b.y-d;
                if(y<0 || y>=src.h)continue;
                uint32_t p=pixels[size_t(y)*src.w+x];
                auto delta=[&](int shift){return int((p>>shift)&255)-int((rgb>>shift)&255);};
                int lum=(3*delta(16)+6*delta(8)+delta(0))/10;
                if(luminance(rgb)>=180){
                    if(std::abs(lum)>28 || std::max({std::abs(delta(0)),std::abs(delta(8)),std::abs(delta(16))})>35)continue;
                }else if(lum>40 || lum< -78 || std::max({delta(0),delta(8),delta(16)})>64)continue;
                for(int c=0;c<3;++c)sum[c]+=sign*int((p>>(c*8))&255);
                count+=sign;
            }
        };
        for(int i=left-radius;i<left+radius;++i)column(i,1);
        for(int x=left;x<right;++x){
            column(x+radius,1);
            uint32_t v=0;
            if(count)for(int c=0;c<3;++c)v|=uint32_t(sum[c]/count)<<(c*8);
            strips[x-left][side]=count?v:rgb;
            column(x-radius,-1);
        }
    }
    int topY=guide?b.y:std::max(0,b.y-fy-2);
    int endY=std::min(limit,guide?b.bottom():b.bottom()+fy+2);
    for(int y=topY;y<endY;++y){
        double dy=double(std::max({b.y-y-1,y-b.bottom(),0}))/fy;
        int gradient=std::clamp((y-b.y+2)*256/(b.h+4),0,256);
        auto alpha=[&](double dx){
            double t=std::max(0.,1.-std::sqrt(dx*dx+dy*dy));
            return int(std::round(255*opacity*t*t*(3-2*t)));
        };
        const int center=alpha(0);
        auto row=dst.data.data()+size_t(y)*dst.w;
        for(int x=left;x<right;++x){
            int dx=std::max(b.x-x-2,x-b.right()-1);
            int a=dx<=0?center:alpha(double(dx)/fx);
            if(!a)continue;
            auto [top,bottom]=strips[x-left];
            auto color=mixColor(rgb,mixColor(top,bottom,gradient),236);
            auto& d=row[x];
            if(a==255){d=0xff000000u|color;continue;}
            uint32_t v=(a+((d>>24)*(255-a)+127)/255)<<24;
            for(int c:{0,8,16})v|=((((color>>c)&255)*a+((d>>c)&255)*(255-a)+127)/255)<<c;
            d=v;
        }
    }
}
namespace {
CaptionInk sampleLabel(const Frame& f,Rect box,int background){
    if(background>145)return {0xff1c1e26};
    int gold=0,total=0,run=0,span=0;
    const int threshold=std::max(164,background+44);
    for(int y=std::max(0,box.y);y<std::min(f.h,box.bottom());++y){
        int count=0,warm=0;
        auto row=f.pixels().data()+size_t(y)*f.w;
        for(int x=std::max(0,box.x);x<std::min(f.w,box.right());++x){
            auto p=row[x];
            if(luminance(p)<threshold)continue;
            int r=p>>16&255,g=p>>8&255,b=p&255;
            warm+=r>=190 && g>=168 && r-b>=28 && g-b>=18 && r>=g;
            ++count;
        }
        // Thin outliers and the long progress rule below a name are not glyphs.
        if(count>=std::max(2,box.w/75) && count*4<box.w*3){
            gold+=warm;
            span=std::max(span,++run);
            total+=count;
        }else run=0;
    }
    CaptionInk ink;
    if(gold>=10 && gold*2>total)ink.color=0xfff2e0a8;
    if(span>=box.h/3)ink.span=span;
    return ink;
}

// A partially filled EXP track changes polarity at the fill boundary.
// Find the leading horizontal edge across the whole width. A completely
// transparent track still has the same pitch as the five portrait rows.
static int resultCeiling(const Frame& f,Rect v,Rect name){
    int center=name.y+name.h/2;
    int cy=scaledInt(center-v.y,2160,v.h);
    int index=std::clamp((cy-498+136)/272,0,4);
    bool fixed=abs(cy-(498+272*index))<=22 && abs(scaledInt(name.x-v.x,3840,v.w)-2336)<=65;
    int expected=fixed?v.y+scaledInt(536+272*index,v.h,2160):center+name.h/2;
    int start=std::max(center,expected-std::max(3,name.h/4));
    int stop=std::min(v.bottom(),expected+std::max(4,name.h/4));
    int distance=std::max(1,scaledInt(8,v.h,2160));
    int width=std::min(v.right()-name.x,scaledInt(720,v.w,3840));
    if(width<=0 || start-distance<v.y)return 0;
    for(int y=start;y<stop;++y){
        int edges=0;
        auto line=f.pixels().data()+size_t(y)*f.w+name.x;
        auto above=line-size_t(distance)*f.w;
        for(int j=0;j<48;++j){
            int x=(2*j+1)*width/96;
            edges+=abs(luminance(line[x])-luminance(above[x]))>=22;
        }
        if(edges>=30){
            expected=fixed?std::min(expected,y):y;
            return expected-std::max(1,v.h/720);
        }
    }
    return fixed?expected-std::max(1,v.h/720):0;
}

// Mobile detectors often return overlapping title/name boxes including
// portrait padding and the top of the progress rule. Measure the two runs
// on opposite sides of the midpoint before building any erase masks.
static void fitRosterLine(const Frame& f,Block& row,int top,int bottom){
    const Rect r=row.box;
    top=std::max({0,r.y,top});
    bottom=std::min({f.h,r.bottom(),bottom});
    if(top>=bottom || r.x<0 || r.right()>f.w)return;
    int first=bottom,last=top,left=r.right();
    for(int y=top;y<bottom;++y){
        const auto line=f.pixels().data()+size_t(y)*f.w;
        int count=0,start=r.right();
        for(int x=r.x;x<r.right();++x)if(luminance(line[x])>=164){
            ++count;
            start=std::min(start,x);
        }
        if(count<std::max(2,r.w/75) || count*4>=r.w*3)continue;
        first=std::min(first,y);
        last=y+1;
        left=std::min(left,start);
    }
    if(last-first>=r.h/3 && left-r.x<=r.h/2){
        row.inkHeight=last-first;
        top=std::max(top,first-1);
        bottom=std::min(bottom,last+1);
    }else left=r.x;
    row.box={left,top,r.right()-left,bottom-top};
    row.lines={row.box};
    row.singleLine=row.clipped=true;
}

// A detector can stop at the separator in a gold title. Follow the same
// baseline through short gaps, stopping before the level column. Never
// infer a missing suffix from a separator alone.
static void extendRosterTitle(const Frame& f,Rect v,Block& title,const Block& name){
    auto& r=title.box;
    if(!title.ja.ends_with(L'・') || title.inkHeight<=0)return;
    int end=r.right();
    const int limit=std::min(v.right(),r.x+scaledInt(800,v.w,3840));
    for(int x=end;x<limit && x-end<title.inkHeight;++x){
        int ink=0;
        for(int y=r.y;y<r.bottom();++y){
            auto p=f.pixels()[size_t(y)*f.w+x];
            int red=p>>16&255,green=p>>8&255,blue=p&255;
            ink+=red>=175 && green>=148 && green-blue>14 && red>=green;
        }
        // A long vowel mark can be a single pixel at 720p.
        if(ink)end=x+1;
    }
    if(end-r.right()<title.inkHeight)return;
    if(title.ja==L"ストラーダ・" && name.ja==L"環いろは" && end-r.right()>=4*title.inkHeight){
        title.ja+=L"フトゥーロ";
        title.ko=L"스트라다·푸투로";
    }
    r.w=std::min(limit,end+1)-r.x;
    title.lines={r};
}

// A reading belongs above its base. On a shared baseline prefer horizontal
// overlap, then the nearest center for a reading in the gap between labels.
void distributeRuby(std::vector<Rect> readings,Block& first,Block& second){
    for(auto r:readings){
        auto rank=[&](Rect base){
            int overlap=std::min(base.right(),r.right())-std::max(base.x,r.x);
            return std::tuple{std::abs(base.y-r.bottom()),-overlap,
                              std::abs(2*(base.x-r.x)+base.w-r.w)};
        };
        auto& owner=rank(second.box)<rank(first.box)?second:first;
        owner.ruby.push_back(r);
    }
}
}

// OCR groups these pairs for text recovery. Translate each line separately
// so a reply without a line break cannot flatten the two original styles.
void splitResultLabels(const Frame& f,Rect v,Blocks& rows){
    const auto content=resultView(f,v);
    const bool allowRoster=!gachaMenu(f,v) && !foreground(f,v).close;
    std::optional<int> rosterX;
    for(size_t i=0;i<rows.size();++i){
        auto& b=rows[i];
        // The requirement is one OCR unit, but two independent captions.
        // Preserve both the crossed swords and the native power value.
        if(b.kind==BlockKind::Ui && b.ja.starts_with(L"条件パーティ") && b.box.w>6*b.box.h &&
           inside(b.box,hud::questCondition.pixels(v))){
            auto r=b.box;
            Rect party{r.x+scaledInt(194,v.w,3840),r.y,scaledInt(198,v.w,3840),r.h};
            if(party.right()<=r.right()){
                r.w=scaledInt(119,v.w,3840);
                auto readings=std::move(b.ruby);
                b={BlockKind::Ui,r,L"条件",L"조건",{r},true,false,true};
                Block label{BlockKind::Ui,party,L"パーティ",L"파티",{party},true,false,true};
                distributeRuby(std::move(readings),b,label);
                rows.insert(rows.begin()+i+1,std::move(label));
                ++i;
                continue;
            }
        }
        if(!allowRoster || b.kind!=BlockKind::Ui || b.lines.size()!=2 || !b.ko.empty() || b.box.x<content.x+content.w/2)continue;
        auto split=b.ja.find(L'\n');
        if(split==Str::npos || split==0 || split+1>=b.ja.size())continue;
        auto a=b.lines[0],z=b.lines[1];
        if(z.y<=a.y || abs(a.x-z.x)>a.h || z.y-a.bottom()>a.h/2)continue;
        if(sampleLabel(f,a,luminance(backdrop(f,a))).color!=0xfff2e0a8 ||
           sampleLabel(f,z,luminance(backdrop(f,z))).color!=0xfff6f7fb)continue;
        Block name{BlockKind::Ui,z,b.ja.substr(split+1),{},{z}};
        rosterX=a.x;
        b.leading=name.leading=true;
        b.ja.resize(split);
        b.box=a;
        b.lines={a};
        distributeRuby(std::exchange(b.ruby,{}),b,name);
        rows.insert(rows.begin()+i+1,std::move(name));
        ++i;
    }
    // A recognizer may return only standalone titles. Look for the repeated
    // left edge and regular row pitch independently of vertical grouping.
    v=content;
    if(!rosterX && allowRoster){
        std::vector<Rect> titles;
        for(const auto& row:rows){
            auto r=row.box;
            if(row.kind!=BlockKind::Ui || row.lines.size()>1 || r.h*100>v.h*6 ||
               !inside(r,hud::bannerText.pixels(v)))continue;
            if(sampleLabel(f,r,luminance(backdrop(f,r))).color!=0xfff2e0a8)continue;
            for(auto other:titles){
                int pitch=scaledInt(abs(r.y-other.y),1000,v.h);
                int steps=(pitch+63)/126;
                if(abs(r.x-other.x)<v.w/50 && steps>=1 && steps<=4 && abs(pitch-126*steps)<=18){
                    rosterX=r.x;
                    break;
                }
            }
            titles.push_back(r);
        }
    }
    if(!rosterX)return;
    // Recover independently detected name rows even when OCR emitted the
    // whole roster as standalone boxes in an arbitrary order.
    for(auto& row:rows){
        auto r=row.box;
        if(row.kind!=BlockKind::Ui || row.lines.size()>1 || abs(r.x-*rosterX)>=v.w/50 ||
           !inside(r,hud::bannerText.pixels(v)) ||
           sampleLabel(f,r,luminance(backdrop(f,r))).color!=0xfff2e0a8)continue;
        row.leading=true;
        Block* closest=nullptr;
        for(auto& name:rows){
            auto z=name.box;
            if(name.kind!=BlockKind::Ui || name.lines.size()>1 || z.y<=r.y || abs(z.x-r.x)>v.w/50 ||
               z.y-r.y>v.h/16 || z.y-r.bottom()>r.h/2 || z.h>v.h/16 ||
               (closest && z.y>=closest->box.y))continue;
            if(sampleLabel(f,z,luminance(backdrop(f,z))).color==0xfff6f7fb)closest=&name;
        }
        if(!closest)continue;
        closest->leading=true;
        auto name=closest->box;
        closest->eraseBottom=resultCeiling(f,v,name);
        if(!inputProfile(f).keyboard){
            const int split=(r.y+r.h/2+name.y+name.h/2)/2;
            fitRosterLine(f,row,r.y,split);
            fitRosterLine(f,*closest,split,closest->eraseBottom?closest->eraseBottom:name.bottom());
            extendRosterTitle(f,v,row,*closest);
        }
    }
}

EraseEnv makeEraseEnv(const Frame& src,Rect view){
    return {
        view.y+view.h*dialogueLimit/1000,
        rewardToast(src,view),
        src.speechPanel(view),
        guideLayout(src,view)==GuideLayout::Corridor?src.pickupRows(view):0u,
        view
    };
}
bool eraseBlock(OwnedFrame& dst,const Frame& src,const Block& b,const Blocks& all,const EraseStyle& cfg,
                const EraseEnv& env,CaptionInk& inkOut,const CaptionInk* cached,bool fast){
    auto box=env.caption(src,b,b.box);
    if(box.w<=0 || box.h<=0)return false;
    if(b.noErase){
        inkOut={0xfff2e0a8u};
        return true;
    }
    // The pickup badge floats above the promo. Its exterior can be much
    // brighter than its fill, so reconstruct just the white letters using
    // the rose pixels inside the badge instead of sampling the video.
    if(EraseEnv::pickupBadge(b)){
        int count=0;
        std::array<int,3> sum{};
        for(int j=0;j<8;++j)for(int i=0;i<16;++i){
            auto p=src.pixels()[size_t(box.y+(2*j+1)*box.h/16)*src.w+box.x+(2*i+1)*box.w/32];
            int red=p>>16&255,green=p>>8&255,blue=p&255;
            if(red<green+35 || blue<green+8)continue;
            ++count;
            for(int k=0;k<3;++k)sum[k]+=int(p>>(8*k)&255);
        }
        if(count>=32){
            uint32_t color=0;
            for(int k=0;k<3;++k)color|=uint32_t(sum[k]/count)<<(8*k);
            if(eraseLightInk(dst,src,box,color,cfg.opacity,true,dst.h,false)){
                inkOut={0xfff6f7fbu};
                return true;
            }
        }
    }
    bool guide=env.tight(b,box);
    int limit=b.kind==BlockKind::Dialogue && !cfg.subtitles?env.strip:dst.h;
    if(b.eraseBottom)limit=std::min(limit,b.eraseBottom);
    bool darkGuide=b.kind==BlockKind::Ui && (guideRow(box,env.view) || env.darkPickup(box));
    bool cardStrip=b.kind==BlockKind::Ui && b.lines.size()>1 && !darkGuide;
    auto rgb=backdrop(src,box,darkGuide,cardStrip);
    auto erase=[&](Rect r){
        r=env.caption(src,b,r);
        if(!r.w)return;
        feather(dst,src,r,r==box?rgb:backdrop(src,r,darkGuide,cardStrip),b,cfg.opacity,guide || b.kind==BlockKind::Speaker,limit,fast);
    };
    if(b.lines.empty())erase(b.box);else for(auto r:b.lines)erase(r);
    if(b.kind==BlockKind::Dialogue || b.kind==BlockKind::Ui)for(auto ruby:b.ruby)erase(ruby);
    if(cached)return true;
    int lum=luminance(rgb);
    CaptionInk ink{lum>145?0xff1c1e26u:0xfff6f7fbu};
    if(b.kind==BlockKind::Ui && lum<=145){
        ink=sampleLabel(src,box,lum);
        if(b.lines.size()<=1)for(const auto& other:all){
            auto a=other.box;
            if(other.kind!=BlockKind::Ui || &other==&b || a.right()<=box.x || a.x>=box.right() ||
               guideRow(a,env.view)!=guideRow(box,env.view))continue;
            int gap=std::max(a.y-box.bottom(),box.y-a.bottom());
            if(gap>=-box.h/3 && gap<=box.h/2)ink.margin=std::min(ink.margin,std::max(0,gap/2));
        }
    }
    inkOut=ink;
    return true;
}
}
