#pragma once
#include "scene_router.h"

namespace md {
namespace hud_detail {
enum class SkillGuide { Missing, Faint, Clear };

// Sample in a 1920x1080 coordinate system inside the client viewport.
struct Hud {
    const Frame& f;Rect v;
    std::span<const uint32_t> pixels=f.pixels();
    uint32_t at(int x,int y)const{
        return pixels[size_t(v.y+y*v.h/1080)*f.w+v.x+x*v.w/1920];
    }
    int lum(int x,int y)const{
        return luminance(at(x,y));
    }
    int bright(int x,int y,int w,int h,int threshold=185)const{
        int hits=0;
        for(int j=0;j<6;++j)for(int i=0;i<10;++i)
            hits+=lum(x+(2*i+1)*w/20,y+(2*j+1)*h/12)>threshold;
        return hits;
    }
    // The close guide can lose bright samples when the capture is scaled.
    // Faint evidence is usable only on an independently verified skill card.
    SkillGuide skillCloseGuide()const{
        const int hits=bright(1770,1025,100,40,v.h<=432?140:198);
        if(hits>=12)return SkillGuide::Clear;
        return hits>=8?SkillGuide::Faint:SkillGuide::Missing;
    }
    int keyLight(int x,int threshold=185)const{
        return bright(x,hud::key::top,hud::key::width,hud::key::height,threshold);
    }
    bool key(int x)const{return keyLight(x)>25;}
    bool keys(std::span<const int> xs)const{
        return std::ranges::all_of(xs,[&](int x){return key(x);});
    }
    bool cap(int x)const{
        // Keycap fill stays near white over even the brightest cinematic.
        return keyLight(x,220)>29;
    }
    // Independent of bar/plate detection: the observatory omits Space
    // and I but keeps all four of the right-hand story shortcuts.
    GuideLayout storyKeyboard()const{
        if(keys(hud::key::story)){
            bool space=key(hud::key::space),log=key(hud::key::log);
            if(space && log)return GuideLayout::Story;
            // A single partially sampled keycap must not turn a normal
            // plate into the observatory's four-shortcut layout.
            if(keys(hud::key::shortStory))return space || log?GuideLayout::Story:GuideLayout::ShortStory;
        }
        return GuideLayout::None;
    }
    bool skipOnly()const;
    GuideLayout layout()const{
        using enum GuideLayout;
        if(!supportedView(v.w,v.h))return None;
        // At low resolutions a keycap spans only a few averaged pixels.
        // Require the separate mouse glyph beside R even on small clients:
        // party menus and upgrade dialogs share both outer caps.
        if(f.movie(v))return Movie;
        int movieLum=v.h<=360?208:220;
        auto movieKey=[&](int x){return keyLight(x,movieLum)>(v.h<=360?23:29);};
        if(movieKey(hud::key::pause) && movieKey(hud::key::moviePause) && keyLight(hud::key::movieMouse,movieLum)>20 &&
           !movieKey(hud::key::battle) && !movieKey(hud::key::autoPlay))return movieKey(hud::key::movieSkip)?Cinema:PauseOnly;
        bool home=keys(hud::key::home);
        if(!home && v.h<300){
            // A Home cap may straddle two pixels on tiny clients. Require
            // the full five-key pattern, with three unambiguous anchors.
            int solid=0,visible=0;
            for(int x:hud::key::home){
                solid+=key(x);
                visible+=keyLight(x,170)>22;
            }
            home=solid>=3 && visible==5;
        }
        if(home){
            // A staircase or horizontal flare lights every key position, including
            // Corridor's. Require separate caps with darker adjacent gaps.
            int distinct=0;
            for(int x:hud::key::home){
                int sides=std::min(keyLight(x-30),keyLight(x+30));
                distinct+=keyLight(x)>=sides+12;
            }
            return distinct>=3?Home:None;
        }
        if(keys(hud::key::corridor))return Corridor;
        auto keyboard=storyKeyboard();
        if(keyboard==Story || (keyboard==ShortStory && f.cinema(v)))return keyboard;
        if(keyboard==None && skipOnly())return SkipOnly;
        if(!key(hud::key::pause) || key(hud::key::autoPlay))return None;

        // Space and I survive both targeting variants. The raised BS/Esc
        // cap distinguishes them from the Tab layout even on a lone enemy.
        if(keys(hud::key::commands)){
            if(key(hud::key::tab))return Tab;
            if(key(hud::key::singleTab))return SingleTab;
            if(bright(1780,860,90,34)>26)return key(hud::key::target)?Target:SingleTarget;
        }
        if(cap(hud::key::battle) && cap(hud::key::speed) && cap(hud::key::pause) && !cap(hud::key::details))return Battle;
        return None;
    }
    bool episodeDrawer()const{
        // The episode list keeps the map keys. Its narrow right border
        // stays bright against both gutters across most of the list.
        constexpr int rail=773;
        int hits=0;
        for(int y=300;y<900;y+=30){
            int peak=0;
            for(int x=rail-2;x<=rail+2;++x)peak=std::max(peak,lum(x,y));
            int side=std::max(lum(rail-6,y),lum(rail+6,y));
            hits+=peak>=110 && peak>side+40;
        }
        return hits>=16;
    }
    bool underline(int x,int y)const{
        int count=0;
        for(int i=x-70;i<=x+70;i+=4){
            int peak=0;
            for(int d=-3;d<=3;++d)peak=std::max(peak,lum(i,y+d));
            count+=peak>157 && peak>lum(i,y-6)+32;
        }
        return count>=28;
    }
    bool ring(int x,int y,bool compact=false,int contrast=30,int resizingRadius=0)const{
        // Sample the glowing rim (radius 100), not the bright icon or the
        // stage behind it. Both inactive buttons shrink to radius ~67.
        constexpr int offsets[]{100,92,71,38,0,-38,-71,-92,-100,-92,-71,-38,0,38,71,92};
        int hits=0;
        for(int i=0;i<16;++i){
            auto sample=[&](int radius){
                auto scale=[&](int d){return (d*radius+(d<0?-50:50))/100;};
                return lum(x+scale(offsets[i]),y+scale(offsets[(i+4)%16]));
            };
            if(resizingRadius){
                // A shrinking Tab ring briefly overshoots the compact
                // radius. Require a coherent rim at a single radius.
                if(sample(resizingRadius)>sample(resizingRadius-5)+contrast && ++hits>=12)return true;
                continue;
            }
            if(compact){
                int rim=std::max({sample(65),sample(66),sample(67),sample(68),sample(69)});
                if(rim>sample(61)+contrast && ++hits>=9)return true;
                continue;
            }
            int peak=std::max({sample(98),sample(100),sample(102)});
            if(peak>158 && peak>std::max(sample(72),sample(132))+30 && ++hits>=6)return true;
        }
        return false;
    }
    // At small scales several nominal offsets alias the same pixel. Count
    // each physical pixel once in the interior of each possible menu tile.
    bool filledTiles()const{
        int filled=0;
        for(int dx:{-26,10})for(int dy:{-26,10}){
            int left=v.x+scaledInt(1835+dx,v.w,1920);
            int right=v.x+scaledInt(1835+dx+16,v.w,1920);
            int top=v.y+scaledInt(51+dy,v.h,1080);
            int bottom=v.y+scaledInt(51+dy+16,v.h,1080);
            int brightPixels=0;
            for(int y=top;y<bottom;++y){
                auto row=pixels.data()+size_t(y)*f.w;
                for(int x=left;x<right;++x)brightPixels+=luminance(row[x])>160;
            }
            filled+=brightPixels*3>=2*(right-left)*(bottom-top);
        }
        return filled>=3;
    }
    bool close()const{
        // Both gold diagonals must be visible against a dim local background.
        for(int d:{-1,1}){
            int hits=0;
            for(int i=-21;i<=21;i+=3){
                if(abs(i)<6)continue;
                int x=1835+i*d;
                hits+=std::max({lum(x-1,51+i),lum(x,51+i),lum(x+1,51+i)})>160 && lum(1835,51+i)<145;
            }
            if(hits<7)return false;
        }
        // Four filled menu tiles also cover the diagonal samples. A real X
        // leaves gaps on both sides of the vertical axis between its arms.
        int open=0;
        for(int dy:{-18,-12,12,18})for(int dx:{-6,6})
            open+=lum(1835+dx,51+dy)<145;
        return open>=6 && !filledTiles();
    }
    // At small scales several samples of each diagonal land on one pixel.
    // Only for ambiguous panel crops, check all four arms independently
    // within one physical pixel of the expected stroke.
    bool smallClose()const{
        if(v.h>=720)return false;
        for(int dx:{-1,1})for(int dy:{-1,1}){
            int hits=0;
            for(int i=12;i<=24;i+=3){
                int x=1835+i*dx,y=51+i*dy;
                auto p=pixels.data()+size_t(v.y+y*v.h/1080)*f.w+v.x+x*v.w/1920;
                int peak=std::max({luminance(p[-1]),luminance(p[0]),luminance(p[1])});
                hits+=peak>=155 && peak-lum(1835,y)>=58;
            }
            if(hits<2)return false;
        }
        return !filledTiles();
    }
    int formationCount(int y=965)const{
        int bars=0;
        for(int x=195;x<1080;x+=216){
            int green=0;
            for(int i=0;i<80;i+=6){
                auto p=at(x+i,y);
                int g=p>>8&255;
                green+=g>145 && g>int(p&255)+40 && g>int(p>>16&255);
            }
            bars+=green>=4;
        }
        return bars;
    }
    bool formation()const{return formationCount()>=3;}
    int queueCount()const{
        int rows=0;
        for(int y=150;y<720;y+=72)rows+=bright(36,y-24,78,52,150)>=6;
        return rows;
    }
    bool queue()const{return queueCount()>=3;}
    bool touchControls()const{
        // Separate strokes on AUTO, speed and pause. Disabled controls
        // remain dark but their outlines still contrast with the disc.
        int controls=0;
        for(int x:{1598,1718,1838}){
            int edges=0;
            for(int j=60;j<=85;j+=2)for(int i=x-22;i<=x+22;i+=2)
                edges+=abs(lum(i,j)-lum(i+5,j))>28;
            controls+=edges>=15;
        }
        return controls>=2;
    }
    bool rule(int y,int contrast,int minimum=21)const{
        int hits=0;
        for(int x=200;x<1720;x+=48){
            int peak=0;
            for(int j=-2;j<=2;++j)peak=std::max(peak,lum(x,y+j));
            int side=std::max(lum(x,y-6),lum(x,y+6));
            hits+=peak>side+contrast;
        }
        return hits>=minimum;
    }
    // Each column samples the same physical band. Even when a 1px rail
    // straddles two rows, both reference rows lie outside that band.
    bool playerRule(int y,int contrast,int minimum,bool lower=false)const{
        int row=v.y+y*v.h/1080;
        int radius=std::max(1,scaledInt(2,v.h,1080));
        int side=std::max(radius+1,scaledInt(6,v.h,1080))*f.w;
        auto line=pixels.data()+size_t(row)*f.w+v.x;
        int hits=0,right=0;
        for(int x=200;x<1720;x+=48){
            auto p=line+x*v.w/1920;
            int peak=0;
            for(int dy=-radius;dy<=radius;++dy)peak=std::max(peak,luminance(p[dy*f.w]));
            int delta=peak-std::max(luminance(p[-side]),luminance(p[side]));
            hits+=delta>contrast;
            right+=x>=960 && delta>contrast+std::clamp((v.h-215)/25,0,6);
        }
        return hits>=minimum && (!lower || right>=12);
    }
    int rowMean(int y,int left,int right)const{
        int sum=0;
        for(int i=0;i<64;++i)sum+=lum(left+(right-left)*(2*i+1)/128,y);
        return sum/64;
    }
    bool noticeEdges()const{
        // Test both darkening steps at the same lateral positions.
        // Party and quest panels only have a few coincident steps.
        int pairs=0;
        for(int x=180;x<1780;x+=160){
            int top=rowMean(397,x,x+160)-rowMean(450,x,x+160);
            int bottom=rowMean(653,x,x+160)-rowMean(596,x,x+160);
            pairs+=top>10 && bottom>10;
        }
        return pairs>=7;
    }
    bool notice()const{
        // Downsampling blends the thin rules into the notice. Test the
        // two wider step edges and the local text contrast in that case.
        if(v.h<1080){
            int above=rowMean(397,200,1720),below=rowMean(653,200,1720);
            int top=rowMean(450,200,1720),bottom=rowMean(596,200,1720);
            if(above-top>21 && below-bottom>16 && top<112 && bottom<112){
                int flanks=(rowMean(481,630,1290)+rowMean(562,630,1290))/2;
                int center=0;
                for(int y=512;y<=534;y+=3)center=std::max(center,rowMean(y,630,1290));
                // A wrapped unlock puts the gap between lines at the center.
                // Require contrast against the mask as well as that gap.
                int mask=(top+bottom)/2;
                bool wrapped=flanks>=center+5 && flanks>mask+20 && 10*flanks>=13*mask;
                if(((v.h<720 && center>flanks+14) || wrapped) && noticeEdges())return true;
            }
        }
        if(!rule(426,7,20) || !rule(623,7,20))return false;
        // Exclude menu rules without a dark translucent surface and dense
        // lettering in the center. A fading panel loses both cues.
        int dark=0,edges=0;
        for(int y=459;y<592;y+=4)for(int x=545;x<1375;x+=8){
            auto l=lum(x,y);
            dark+=l<128;
            edges+=l>162 && l-lum(x+3,y)>48;
        }
        return dark>2100 && edges>26;
    }
    bool memoryResult()const{
        // Sharp Result wordmark plus a book/portrait. The blurred copy
        // behind a reward lacks both edges.
        auto edges=[&](int x,int y,int w,int h){
            int n=0;
            for(int j=y;j<y+h;j+=3)for(int i=x;i<x+w;i+=3)
                n+=abs(lum(i,j)-lum(i+2,j))>56;
            return n;
        };
        // Result leaves the middle-right footer empty. Exchange and
        // shop grids retain Help and Quick Menu even when the mascot jumps.
        if(bright(1285,1025,355,42,140)>=4 || edges(1290,1025,345,42)>26)return false;
        int quiet=0;
        for(int x:{112,1808})for(int y=220;y<870;y+=31)quiet+=abs(lum(x,y)-64)<42;
        // A shop mascot can cross the portrait probe. A sharp page
        // header in the upper left excludes the full-screen Result.
        return quiet>=35 && edges(0,0,415,118)<100 && edges(820,98,280,84)>74 && edges(483,378,49,46)>10;
    }
    int openingTitle()const{
        // The limit-break plaque expands vertically around y=523. Track
        // the top rail and verify its opposite before accepting a title.
        for(int x:{344,1576}){
            int peak=0;
            for(int y=182;y<=444;y+=2)peak=std::max(peak,lum(x,y));
            if(peak<108)return 0;
        }
        for(int y=442;y>=181;y-=3){
            if(lum(410,y)<lum(410,y-6)+17 && lum(410,y+1)<lum(410,y-6)+17)continue;
            if(rule(y,18) && (rule(1042-y,18) || rule(1045-y,18)) &&
               bright(830,y+45,260,68,160)>3)return y+82;
        }
        return 0;
    }
};
}
}
