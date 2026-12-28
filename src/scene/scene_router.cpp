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
    bool keys(std::initializer_list<int> xs)const{
        return std::ranges::all_of(xs,[&](int x){return key(x);});
    }
    bool cap(int x)const{
        // Keycap fill stays near white over even the brightest cinematic.
        return bright(x,1030,24,30,220)>29;
    }
    // Independent of bar/plate detection: the observatory omits Space
    // and I but keeps all four of the right-hand story shortcuts.
    GuideLayout storyKeyboard()const{
        if(keys({1137,1360})){
            bool space=key(645),log=key(902);
            if(space && log)return GuideLayout::Story;
            // A single partially sampled keycap must not turn a normal
            // plate into the observatory's four-shortcut layout.
            if(keys({1515,1765}))return space || log?GuideLayout::Story:GuideLayout::ShortStory;
        }
        return GuideLayout::None;
    }
    GuideLayout layout()const{
        using enum GuideLayout;
        if(!supportedView(v.w,v.h))return None;
        // At low resolutions a keycap spans only a few averaged pixels.
        // Require the separate mouse glyph beside R even on small clients:
        // party menus and upgrade dialogs share both outer caps.
        if(f.movie(v))return Movie;
        int movieLum=v.h<=360?208:220;
        auto movieKey=[&](int x){return bright(x,1030,24,30,movieLum)>(v.h<=360?23:29);};
        if(movieKey(1745) && movieKey(1540) && bright(1600,1030,24,30,movieLum)>20 &&
           !movieKey(1400) && !movieKey(1137))return movieKey(1300)?Cinema:PauseOnly;
        if(keys({395,650,842,1059,1687}))return Home;
        if(v.h<300){
            // A Home cap may straddle two pixels on tiny clients. Require
            // the full five-key pattern, with three unambiguous anchors.
            int solid=0,visible=0;
            for(int x:{395,650,842,1059,1687}){
                solid+=key(x);
                visible+=bright(x,1030,24,30,170)>22;
            }
            if(solid>=3 && visible==5)return Home;
        }
        if(keys({842,1116,1358,1611,1745}))return Corridor;
        auto keyboard=storyKeyboard();
        if(keyboard==Story || (keyboard==ShortStory && f.cinema(v)))return keyboard;
        if(!key(1745) || key(1137))return None;

        // Space and I survive both targeting variants. The raised BS/Esc
        // cap distinguishes them from the Tab layout even on a lone enemy.
        if(keys({957,1237,1400,1611})){
            if(key(420))return Tab;
            if(key(727))return SingleTab;
            if(bright(1780,860,90,34)>26)return key(650)?Target:SingleTarget;
        }
        if(cap(1400) && cap(1611) && cap(1745) && !cap(957))return Battle;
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
    bool ring(int x,int y,bool compact=false)const{
        // Sample the glowing rim (radius 100), not the bright icon or the
        // stage behind it. Both inactive buttons shrink to radius ~67.
        constexpr int offsets[]{100,92,71,38,0,-38,-71,-92,-100,-92,-71,-38,0,38,71,92};
        int hits=0;
        for(int i=0;i<16;++i){
            auto sample=[&](int radius){
                auto scale=[&](int d){return (d*radius+(d<0?-50:50))/100;};
                return lum(x+scale(offsets[i]),y+scale(offsets[(i+4)%16]));
            };
            if(compact){
                int rim=std::max({sample(65),sample(66),sample(67),sample(68),sample(69)});
                if(rim>sample(61)+30 && ++hits>=9)return true;
                continue;
            }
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
        int radius=std::max(1,MulDiv(2,v.h,1080));
        int side=std::max(radius+1,MulDiv(6,v.h,1080))*f.w;
        auto line=f.pixels().data()+size_t(row)*f.w+v.x;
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
        if(v.h<720){
            int above=rowMean(397,200,1720),below=rowMean(653,200,1720);
            int top=rowMean(450,200,1720),bottom=rowMean(596,200,1720);
            int baseline=(rowMean(481,630,1290)+rowMean(562,630,1290))/2;
            int ink=0;
            for(int y=512;y<=534;y+=3)ink=std::max(ink,rowMean(y,630,1290));
            if(above-top>21 && below-bottom>16 && top<112 && bottom<112 && ink>baseline+14 &&
               noticeEdges())return true;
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
// The thin rule follows the selected action before its ring finishes resizing.
CommandSelection underlinedCommand(const Frame& f,Rect v){
    Hud h{f,v};
    if(h.underline(1582,762))return CommandSelection::Attack;
    if(h.underline(1777,675))return CommandSelection::Skill;
    return CommandSelection::None;
}
bool compactCommands(const Frame& f,Rect v){
    Hud h{f,v};
    return h.ring(1582,886,true) && h.ring(1778,798,true);
}
CommandSelection commandSelection(const Frame& f,Rect v){
    Hud h{f,v};
    auto strip=h.layout();
    if(strip==GuideLayout::Tab || strip==GuideLayout::SingleTab){
        if(auto command=underlinedCommand(f,v);command!=CommandSelection::None)return command;
    }
    if(h.ring(1582,886))return CommandSelection::Attack;
    if(h.ring(1778,798))return CommandSelection::Skill;
    return CommandSelection::None;
}
GuideLayout storyKeyboard(const Frame& f,Rect v){
    return Hud{f,v}.storyKeyboard();
}
GuideLayout guideLayout(const Frame& f,Rect v){
    return Hud{f,v}.layout();
}
bool storyKeys(const Frame& f,Rect v){
    auto layout=guideLayout(f,v);
    return layout==GuideLayout::Story || layout==GuideLayout::ShortStory;
}
Config storyLayout(const Config& cfg,const Frame& f,Rect v){
    bool player=f.movie(v);
    bool film=player || f.film(v);
    // The Soul Gem on a black intertitle also lights the middle of the
    // legacy deep-letterbox probe. Its full story keyboard remains visible.
    if(film && !player && storyKeys(f,v)){
        auto center=f.hash(narrationBand.pixels(v),false);
        if(std::ranges::count_if(center,[](int l){return l<20;})>int(center.size())/2)film=false;
    }
    auto layout=cfg.layout(f.cinema(v),film);
    if(player){
        layout.subtitles=true;
        layout.episode=layout.choices=false;
        layout.regions[1]=movieBand;
    }
    return layout;
}
bool MapHud::changed(const MapHud& other)const{
    if(pickups!=other.pickups || path!=other.path || bubble!=other.bubble)return true;
    for(size_t i=0;i<ink.size();++i){
        if(i==3?!bubble:!(pickups&(1u<<i)))continue;
        int cells=0;
        for(size_t j=0;j<ink[i].size();++j)
            if(abs(ink[i][j]-other.ink[i][j])>=90 && ++cells>=10)return true;
    }
    return false;
}
MapHud mapHud(const Frame& f,Rect v){
    MapHud result;
    if(!supportedView(v.w,v.h))return result;
    Hud h{f,v};
    if(h.layout()==GuideLayout::Corridor){
        // Require two keycaps on dark backplates and the cream speech surface.
        result.bubble=h.bright(668,680,650,90)>32 && h.bright(753,836,193,54)<27 &&
                      h.bright(748,700,450,41)>35;
        if(result.bubble){
            if(h.bright(1579,368,30,31)>27 && h.bright(1579,443,30,31)>27)
                result.path=PathChoice::Pair;
            result.ink[3]=f.hash(hudBox(v,1300,1416,2790,1510),true,false);
        }
        result.pickups=f.pickupRows(v);
        for(int i=0;i<3;++i)if(result.pickups&(1u<<i)){
            int y=300+155*i;
            result.ink[i]=f.hash(hudBox(v,178,y-32,895,y+33),true,false);
        }
    }else if(h.bright(622,447,29,31)>27 && h.bright(675,447,29,31)>27 &&
             h.bright(659,445,9,34)<10 && h.keys({403,700,1183,1730})){
        result.path=PathChoice::Single;
    }
    return result;
}
bool gachaMenu(const Frame& f,Rect v){
    if(v.w<320 || v.h<180)return false;
    // The six light dots of the banner-list button survive even a full flash
    // in the promotional video. Check the dark gaps, not the background art.
    Hud h{f,v};
    int dots=0,contrast=std::clamp(v.h/4,44,65);
    for(int x:{86,108})for(int y:{929,949,969})
        dots+=h.lum(x,y)>150 && h.lum(x,y)>h.lum(x,y+9)+contrast;
    return dots>=5 && (h.key(1080) || h.key(1425) || h.bright(1740,12,150,73,160)>5);
}
bool rewardToast(const Frame& f,Rect v){
    if(v.w<320 || v.h<180)return false;
    Hud h{f,v};
    if(h.lum(215,119)>=120)return false;
    int dark=0,ink=0;
    for(int x=94;x<410;x+=5){
        dark+=h.lum(x,119)<120;
        dark+=h.lum(x,181)<120;
        for(int y=135;y<168;y+=3)ink+=h.lum(x,y)>165;
    }
    if(dark<110 || ink<12 || ink>=360)return false;
    if(h.lum(210,88)>=210 && h.lum(210,207)>=210)return true;
    // Over a dim reward panel, require the gem and both rows independently.
    int pink=0;
    for(int y=134;y<168;y+=2)for(int x=44;x<78;x+=2){
        auto p=h.at(x,y);
        int r=p>>16&255,g=p>>8&255,b=p&255;
        pink+=r>175 && b>150 && r-g>22 && b-g>16;
    }
    return pink>=60 && h.bright(92,114,209,27,151)>=3 && h.bright(92,151,240,28,151)>=3;
}
Foreground foreground(const Frame& f,Rect v){
    if(v.w<320 || v.h<180)return {};
    bool stone=rewardToast(f,v);
    Hud h{f,v};
    // Unlock notices have a pair of long, fine rules across the dim mask.
    if(!stone && h.notice())
        return {hudBox(v,634,869,3206,1231),true,false};
    // No close button on these rewards. The title rail and the lower rail
    // remain at distinct heights even over a blurred, still-visible Result.
    auto layout=guideLayout(f,v);
    Foreground toast{stoneBand.pixels(v),true,false};
    if(layout==GuideLayout::Corridor || layout==GuideLayout::Home)return stone?toast:Foreground{};
    // Subpixel caps and rails blend with their surroundings on small
    // clients. Scale the contrast floor, retaining independent evidence
    // from the upper rail, lower rail, dark half and advance label.
    int scale=std::clamp(v.h,180,600);
    int capHits=h.bright(1790,1030,24,30,170+scale/12);
    int captionHits=h.bright(1844,1030,60,30,115+scale*3/40);
    bool advanceKey=capHits>=std::clamp(scale/14,18,30);
    bool next=advanceKey && captionHits>3;
    const bool close=h.close();
    if(!close && h.rule(177,27) && h.rule(868,27))
        return {hudBox(v,537,330,3303,2017),stone,false,RewardPanel::Limit,0,next};
    int contrast=std::max(8,scale/30);
    int minTop=std::min(21,12+scale/55);
    auto upperRail=[&](int minimum){
        return h.playerRule(163,contrast,minimum) || h.playerRule(159,contrast,minimum);
    };
    bool playerTop=h.rule(161,32) || (stone && h.rule(157,25)) || (next && upperRail(minTop));
    bool playerBottom=h.rule(888,32) || (next && h.playerRule(888,contrast*4/5,14+scale/300,true));
    if(!close && playerTop && playerBottom)
        return {hudBox(v,537,308,3303,2017),stone,false,RewardPanel::Player,0,next};
    // A subpixel shift can dilute either the keycap or the upper rule.
    // Accept one weak anchor only with a distinct advance caption and a
    // strong lower rule corroborated independently across its right half.
    if(!close && captionHits>=6 && capHits>=24 && h.playerRule(888,contrast*4/5,16,true) &&
       upperRail(advanceKey?minTop-3:minTop))
        return {hudBox(v,537,308,3303,2017),stone,false,RewardPanel::Player,0,true};
    // Completed stat/level-up plaques have symmetric rails and live advance
    // keys. Keep their full table, footer, and any concurrent dark gem toast.
    if(!close && next){
        if(h.rule(110,18) && h.rule(934,18))
            return {hudBox(v,537,200,3303,2110),stone,false,RewardPanel::Stats,0,true};
        if(h.rule(247,18) && (h.rule(796,18) || h.rule(800,18)))
            return {hudBox(v,537,460,3303,2110),stone,false,RewardPanel::Stats,0,true};
    }
    if(stone)return toast;
    if(!close && layout==GuideLayout::None && h.memoryResult())
        return {hudBox(v,850,540,2995,2040),false,false,RewardPanel::Result,0,next};
    if(auto y=close || next?0:h.openingTitle())
        return {hudBox(v,840,2*y-100,3000,2*y+100),false,false,RewardPanel::Opening,y};
    // Promotional footage can briefly draw two dark rails behind the
    // fixed gacha controls. A real dialog still has its own close button.
    if(!close && gachaMenu(f,v))return {};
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
    if(storyKeys(f,v) || f.movie(v))return false;
    if(f.whiteout(v))return !rewardToast(f,v) && !actionStrip(guideLayout(f,v));
    if(v.w<=0 || v.h<=0)return false;
    Hud h{f,v};int lit=0;
    for(int y=0;y<40;++y)for(int x=0;x<64;++x)
        if(h.lum(15+x*30,13+y*27)>13 && ++lit>204)return false;
    return true;
}
SceneKind SceneRouter::anchors(const Frame& f,Rect v){
    using enum SceneKind;
    if(f.movie(v))return Story;
    if(transition(f,v))return Transition;
    auto layout=guideLayout(f,v);
    if(layout==GuideLayout::Corridor)return Hud{f,v}.notice()?MenuPopup:MapExplore;
    if(layout==GuideLayout::Cinema || layout==GuideLayout::PauseOnly)return BattleAction;
    auto modal=foreground(f,v);
    if(modal.close || modal.bounds.w || gachaMenu(f,v))return MenuPopup;
    Hud h{f,v};
    // I/V/B/N + Space on the hub and W/S + I + R on the map overlap
    // combat's right-hand keys. Check the complete strips first.
    switch(layout){
    case GuideLayout::Home:return MenuPopup;
    case GuideLayout::Tab:case GuideLayout::SingleTab:return BattleCommand;
    case GuideLayout::SingleTarget:case GuideLayout::Target:return BattleCommand;
    default:break;
    }
    if(mapHud(f,v).path==PathChoice::Single)return MapExplore;
    // An open quest party panel adds W/Up and Q/E to the underlying
    // map shortcuts. A visible D branch takes precedence above.
    if(h.keys({100,160,403,700,875,910,1183,1730}))return MenuPopup;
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
