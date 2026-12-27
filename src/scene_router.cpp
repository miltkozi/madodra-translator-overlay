#include "scene_router.h"
namespace md {
namespace {
// Sample in a 1920x1080 coordinate system inside the client viewport.
struct Hud {
    const Frame& f;Rect v;
    uint32_t at(int x,int y)const{
        return f.pixels()[size_t(v.y+y*v.h/1080)*f.w+v.x+x*v.w/1920];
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
    bool key(int x)const{return bright(x,1030,24,30)>25;}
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
    bool ring(int x,int y)const{
        // Sample the glowing rim (radius 100), not the bright icon or the
        // stage behind it. Both inactive buttons shrink to radius ~67.
        constexpr int offsets[]{100,92,71,38,0,-38,-71,-92,-100,-92,-71,-38,0,38,71,92};
        int hits=0;
        for(int i=0;i<16;++i){
            auto sample=[&](int radius){
                auto scale=[&](int d){return (d*radius+(d<0?-50:50))/100;};
                return lum(x+scale(offsets[i]),y+scale(offsets[(i+4)%16]));
            };
            int peak=std::max({sample(98),sample(100),sample(102)});
            if(peak>158 && peak>std::max(sample(72),sample(132))+30 && ++hits>=6)return true;
        }
        return false;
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
        return true;
    }
    bool formation()const{
        int bars=0;
        for(int x=195;x<1080;x+=216){
            int green=0;
            for(int i=0;i<80;i+=6){
                auto p=at(x+i,965);
                int g=p>>8&255;
                green+=g>145 && g>int(p&255)+40 && g>int(p>>16&255);
            }
            bars+=green>=4;
        }
        return bars>=3;
    }
    bool queue()const{
        int rows=0;
        for(int y=150;y<720;y+=72)rows+=bright(36,y-24,78,52,150)>=6;
        return rows>=3;
    }
    bool noticeEdge(int y)const{
        int hits=0;
        for(int x=200;x<1720;x+=48){
            int peak=0;
            for(int j=-2;j<=2;++j)peak=std::max(peak,lum(x,y+j));
            int side=std::max(lum(x,y-6),lum(x,y+6));
            hits+=side<75 && peak>side+14;
        }
        return hits>=23;
    }
};
}
CommandSelection commandSelection(const Frame& f,Rect v){
    Hud h{f,v};
    if(h.ring(1582,886))return CommandSelection::Attack;
    if(h.ring(1778,798))return CommandSelection::Skill;
    return CommandSelection::None;
}
bool storyKeys(const Frame& f,Rect v){
    Hud h{f,v};
    return v.w>=640 && h.key(645) && h.key(902) && h.key(1137) && h.key(1360);
}
bool gachaMenu(const Frame& f,Rect v){
    if(v.w<320 || v.h<180)return false;
    // The six light dots of the banner-list button survive even a full flash
    // in the promotional video. Check the dark gaps, not the background art.
    Hud h{f,v};
    int dots=0;
    for(int x:{86,108})for(int y:{929,949,969})
        dots+=h.lum(x,y)>150 && h.lum(x,y)>h.lum(x,y+9)+65;
    return dots>=5 && (h.key(1080) || h.key(1425) || h.bright(1740,12,150,73,160)>5);
}
bool rewardToast(const Frame& f,Rect v){
    if(v.w<320 || v.h<180)return false;
    Hud h{f,v};
    if(h.lum(215,119)>=120 || h.lum(210,88)<210 || h.lum(210,207)<210)return false;
    int dark=0,ink=0;
    for(int x=94;x<410;x+=5){
        dark+=h.lum(x,119)<120;
        dark+=h.lum(x,181)<120;
        for(int y=135;y<168;y+=3)ink+=h.lum(x,y)>165;
    }
    return dark>=110 && ink>=12 && ink<360;
}
Foreground foreground(const Frame& f,Rect v){
    if(v.w<320 || v.h<180)return {};
    if(rewardToast(f,v))return {stoneBand.pixels(v),true,false};
    Hud h{f,v};
    // Unlock notices have a pair of long, fine rules across the dim mask.
    if(h.noticeEdge(426) && h.noticeEdge(623))
        return {Roi{.155,.392,.690,.19}.pixels(v),true,false};
    bool close=h.close();
    int rails=0;
    for(int y=172;y<890;y+=30){
        int a=h.lum(262,y),b=h.lum(1656,y);
        rails+=a>=31 && a<=48 && abs(a-b)<=9 && b<=48;
    }
    if(rails>=22 && (close || h.bright(415,120,1070,780,90)>1))
        return {Roi{.13,.08,.74,.82}.pixels(v),false,close};
    // Translucent results panel, with a luminous title and quiet outer gutters.
    int gutters=0;
    for(int y=200;y<875;y+=24)for(int x:{120,1790})gutters+=abs(h.lum(x,y)-64)<22;
    if(gutters>=52 && h.bright(824,82,270,94)>4 && h.bright(810,941,300,78)>0)
        return {Roi{.20,.06,.60,.89}.pixels(v),false,close};
    // The defeat dialog uses a large red FAILED heading on black.
    int red=0;
    for(int y=123;y<226;y+=5)for(int x=712;x<1208;x+=8){
        auto p=h.at(x,y);red+=(p>>16&255)>170 && (p&255)+34<(p>>16&255);
    }
    if(red>58 && h.bright(0,0,1920,850,100)<5 && h.bright(475,870,1000,100,144)>12)
        return {Roi{.105,.07,.79,.85}.pixels(v),false,close};
    return {{},false,close};
}
bool transition(const Frame& f,Rect v){
    if(f.whiteout(v))return !rewardToast(f,v);
    if(v.w<=0 || v.h<=0)return false;
    Hud h{f,v};int lit=0;
    for(int y=0;y<40;++y)for(int x=0;x<64;++x)
        if(h.lum(15+x*30,13+y*27)>13 && ++lit>204)return false;
    return true;
}
SceneKind SceneRouter::anchors(const Frame& f,Rect v){
    using enum SceneKind;
    if(transition(f,v))return Transition;
    auto modal=foreground(f,v);
    if(modal.close || modal.bounds.w || gachaMenu(f,v))return MenuPopup;
    Hud h{f,v};
    // I/V/B/N + Space on the hub and W/S + I + R on the map overlap
    // combat's right-hand keys. Check the complete strips first.
    if(h.key(395) && h.key(650) && h.key(842) && h.key(1059) && h.key(1687))return MenuPopup;
    if(h.key(842) && h.key(1116) && h.key(1358) && h.key(1611) && h.key(1745))return MapExplore;
    bool battleKeys=h.key(1400) && h.key(1745);
    // Tab moves from x=410 to 716 when Q/E disappears. Space and I
    // stay put, including during ultimate targeting (Q/E without Tab).
    bool controls=h.key(957) && h.key(1237) && (h.key(420) || h.key(727) || h.key(650));
    // The keyboard strip is already opaque while HP bars are fading in.
    bool keyboard=battleKeys && h.key(1611) && !h.key(1137);
    if(keyboard && controls)return BattleCommand;
    if((battleKeys || h.queue()) && h.formation()){
        return controls || commandSelection(f,v)!=CommandSelection::None ? BattleCommand : BattleAction;
    }
    if(keyboard)return BattleAction;
    // Ultimate cinematics hide the queue and party, but retain skip, auto
    // and pause caps in a different pattern from dialogue controls.
    if(h.key(1300) && h.key(1540) && h.key(1600) && h.key(1745) && !h.key(1137))return BattleAction;
    if(f.speechPanel(v).w)return MapExplore;
    if((h.key(378) && h.key(957) && h.key(1745) && h.bright(20,8,695,210,125)>=2) ||
       (h.key(1340) && h.key(1420) && h.key(1720) && h.key(1800) && !h.key(1137)))
        return h.episodeDrawer()?MenuPopup:MapExplore;
    bool cinema=f.cinema(v);
    // A bright footer button can contain an isolated diamond-like glint.
    if(!cinema && h.key(1745) && !h.key(1137) && h.key(1500) && h.key(1580))return MenuPopup;
    if(f.hasAdvanceDiamond(v,cinema) || f.film(v))return Story;
    if(h.key(1137) && h.key(1360) && ((h.key(645) && h.key(902)) || cinema))return Story;
    // In a controller layout the keyboard strip can be hidden.
    int y=cinema?748:820;
    if(h.bright(805,y-18,310,42)>1 && h.bright(605,y+50,710,105)>1 &&
       h.bright(70,y-14,425,135,96)<5 && h.bright(1425,y-14,425,135,96)<5 &&
       (cinema || h.bright(70,y-220,1780,135,96)>20))return Story;
    return Unknown;
}
SceneKind SceneRouter::combine(SceneKind hud,std::optional<Prediction> p){
    using enum SceneKind;
    if(hud!=Unknown){reset();return hud;}
    uncertain=true;
    if(!p || !(p->confidence>=.80f) || p->kind==Unknown){previous=Unknown;return MenuPopup;}
    if(std::exchange(previous,p->kind)!=p->kind)return MenuPopup;
    uncertain=false;
    return p->kind;
}
}
