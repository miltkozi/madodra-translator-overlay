#include "frame_observations.h"
#include "config.h"
#include "hud_sampler.h"
#include <bit>

namespace md {
using hud_detail::Hud;
// The thin rule follows the selected action before its ring finishes resizing.
CommandSelection underlinedCommand(const Frame& f,Rect v){
    Hud h{f,BattleViews(v,f.w).right};
    if(h.underline(hud::attackRule.x,hud::attackRule.y))return CommandSelection::Attack;
    if(h.underline(hud::skillRule.x,hud::skillRule.y))return CommandSelection::Skill;
    return CommandSelection::None;
}
// Touch ultimates hide the formation. Require the independent playback
// controls and a long, isolated title baseline on the lower-right ribbon.
static bool ultimateRibbon(const Frame& f,const BattleViews& views){
    const Hud controls{f,{views.right.x,views.center.y,views.right.w,views.center.h}};
    if(!controls.touchControls())return false;
    const Hud title{f,views.center};
    int occupied=0;
    for(int x=1350;x<1750;x+=50){
        int edges=0,flanks=0;
        for(int j=x;j<x+48;j+=3){
            for(int y=908;y<950;y+=4)
                edges+=title.lum(j,y)>165 && title.lum(j,y)-title.lum(j+3,y)>50;
            flanks+=title.lum(j,890)>145 || title.lum(j,967)>145;
        }
        occupied+=edges>=6 && flanks<=5;
    }
    return occupied>=5;
}
bool touchUltimate(const Frame& f,Rect v){
    return FrameAnalysis::get(f,v,&FrameAnalysis::touchUltimate,[&]{
        return supportedView(v.w,v.h) && ultimateRibbon(f,BattleViews(v,f.w));
    });
}
bool battlePresence(const Frame& f,Rect v){
    BattleViews views(v,f.w);
    Hud left{f,views.left};
    if(!inputProfile(f).keyboard && touchUltimate(f,v))return true;
    if(!views.wide)return left.queue() && left.formation();
    Hud right{f,{views.right.x,v.y,views.right.w,v.h}};
    int bars=left.formationCount(1001);
    return (bars>=3 && left.queue()) || (bars>=2 && right.touchControls() && left.queueCount()>=2);
}
BattleSurface battleSurface(const Frame& f,Rect v){
    using enum GuideLayout;
    auto strip=guideLayout(f,v);
    BattleViews views(v,f.w);
    if(!inputProfile(f).keyboard && touchUltimate(f,v))return BattleSurface::Cinema;
    if(!battleStrip(strip) && !battlePresence(f,v))return BattleSurface::None;
    if(strip==Cinema || strip==PauseOnly)return BattleSurface::Cinema;
    Hud h{f,views.right};
    // During ultimate selection the cancel key and underline can arrive
    // on different frames. Either must veto both ordinary button slots.
    if(strip==Target || strip==SingleTarget || (!views.wide && h.bright(1780,860,90,34)>26) || h.underline(1622,730))
        return BattleSurface::Target;
    auto ring=[&](Point p){
        // On entry the selected button crosses radius 92 before settling.
        if(h.ring(p.x,p.y,true,6) || h.ring(p.x,p.y) || h.ring(p.x,p.y,false,15,92))return true;
        return (strip==Tab || strip==SingleTab) &&
               (h.ring(p.x,p.y,false,15,71) || h.ring(p.x,p.y,false,15,99));
    };
    if(!ring(hud::attackRing) || !ring(hud::skillRing))return BattleSurface::Inactive;
    // Glitter on the stage and the ENEMY TURN ornament can satisfy both
    // rim tests. The attack arrow has a bright shaft and a separate diamond
    // against a dark disc at both sizes, even during the first faint fade-in.
    auto arrow=[&](int scale){
        auto light=[&](int x,int y){
            return h.lum(hud::attackRing.x+x*scale/2,hud::attackRing.y+y*scale/2);
        };
        int hits=0;
        for(int y:{-15,-9,17,20}){
            int center=(light(-3,y)+light(0,y)+light(3,y))/3;
            // A single scaled pixel can land on the fine inner arc at
            // 1440p. Sample the disc on both sides of that arc as well.
            auto side=[&](int sign){return (light(sign*19,y)+light(sign*21,y)+light(sign*23,y))/3;};
            int sides=std::max(side(-1),side(1));
            auto p=h.at(hud::attackRing.x,hud::attackRing.y+y*scale/2);
            hits+=center>=50 && center>sides+28 && abs(int(p>>16&255)-int(p&255))<25;
        }
        return hits>=3;
    };
    return arrow(2) || arrow(3)?BattleSurface::Ordinary:BattleSurface::Inactive;
}
bool compactCommands(const Frame& f,Rect v){
    Hud h{f,BattleViews(v,f.w).right};
    return h.ring(hud::attackRing.x,hud::attackRing.y,true) && h.ring(hud::skillRing.x,hud::skillRing.y,true);
}
CommandSelection commandSelection(const Frame& f,Rect v,bool keyboard){
    return FrameAnalysis::get(f,v,keyboard?&FrameAnalysis::command:&FrameAnalysis::commandNoKeys,[&]() -> CommandSelection {
        Hud h{f,BattleViews(v,f.w).right};
        auto strip=keyboard?guideLayout(f,v):GuideLayout::None;
        if(BattleViews(v,f.w).wide || strip==GuideLayout::Tab || strip==GuideLayout::SingleTab){
            if(auto command=underlinedCommand(f,v);command!=CommandSelection::None)return command;
        }
        if(h.ring(hud::attackRing.x,hud::attackRing.y))return CommandSelection::Attack;
        if(h.ring(hud::skillRing.x,hud::skillRing.y))return CommandSelection::Skill;
        return CommandSelection::None;
    });
}
bool Hud::skipOnly()const{
    // The full-frame player shares Y with Home and the Enter + Skip strip.
    // Require the dark Y stem between two filled sides and isolated gaps
    // before the cap, between the controls and before the caption.
    if(lum(1695,1052)<195 || lum(1716,1052)<195 || !inputProfile(f).movie)return false;
    // Rounding the viewport can move a thin stem by a physical pixel.
    // Sample across the junction and the light notch above it. At six
    // pixels per cap one arm may vanish between two sample columns.
    if(bright(1691,1037,30,24,195)<39 || bright(1703,1034,5,7,182)<40)return false;
    const int stem=bright(1703,1045,6,10,176);
    int left=bright(1697,1036,7,8,176),right=bright(1708,1036,7,8,176);
    if(v.h<300){
        // The stem can occupy just one of the six sampled rows. Still
        // require separate dark evidence in the arms and in the stem.
        if(stem>50 || left+right>96)return false;
    }else if(stem>42 || std::max(left,right)>50)return false;
    for(int x:{1676,1727,1781})if(bright(x,1044,5,16,155)>6)return false;

    // The mouse has an ivory button, a dark split below the wheel and
    // a gold button. Two ordinary white caps must never suffice.
    if(bright(1740,1042,9,18,190)<46 || bright(1754,1039,7,9,185)<36 ||
       bright(1755,1051,6,10,165)>34)return false;
    int gold=0;
    for(int y=1042;y<=1060;y+=3)for(int x=1768;x<=1775;x+=2){
        auto p=at(x,y);
        int r=p>>16&255,g=p>>8&255,b=p&255;
        gold+=r>185 && g>150 && r>g && g>b+24;
    }
    if(gold<22 || f.strokeCount(hud::movieSkip.pixels(v))<18)return false;

    // Veto even one additional cap (including player Space, otherKeys,
    // Tab and the wide Enter key) anywhere left of Y.
    for(int x=4;x<1676;x+=6){
        int lit=0;
        for(int y=1035;y<=1060;y+=5)lit+=lum(x,y)>185;
        if(lit>=4)return false;
    }
    // Do not re-enter guideLayout while checking the foreground.
    const auto front=foreground(f,v,false);
    return !front.close && !front.bounds.w && !gachaMenu(f,v) && !pairedModal(f,v) && !battlePresence(f,v);
}
GuideLayout storyKeyboard(const Frame& f,Rect v){
    if(!inputProfile(f).keyboard)return GuideLayout::None;
    return FrameAnalysis::get(f,v,&FrameAnalysis::keyboard,[&]() -> GuideLayout {
        return Hud{f,v}.storyKeyboard();
    });
}
GuideLayout guideLayout(const Frame& f,Rect v){
    if(!inputProfile(f).keyboard)return GuideLayout::None;
    return FrameAnalysis::get(f,v,&FrameAnalysis::layout,[&]() -> GuideLayout {
        return Hud{f,v}.layout();
    });
}
bool storyKeys(const Frame& f,Rect v){
    auto layout=guideLayout(f,v);
    return layout==GuideLayout::Story || layout==GuideLayout::ShortStory;
}
bool homeSpeechVisible(const Frame& f,Rect v){
    if(guideLayout(f,v)!=GuideLayout::Home)return false;
    auto front=foreground(f,v);
    if(front.bounds.w || front.close || front.toast || pairedModal(f,v) || gachaMenu(f,v))return false;
    auto r=hud::homeSpeech.pixels(v);
    // The dark card spans both the logo and chapter link. Its left-aligned
    // text starts well to the left of either, even for a short utterance.
    int dark=0,left=0,edge=0,structured=0,changes=0;
    std::array<int,24> above{};
    unsigned columns=0;
    for(int j=0;j<48;++j){
        auto row=f.pixels().data()+size_t(r.y+(2*j+1)*r.h/96)*f.w+r.x;
        int last=0,edges=0;
        for(int i=0;i<80;++i){
            int lum=luminance(row[(2*i+1)*r.w/160]);
            dark+=lum<100;
            if(i<24){
                if(lum>165){++left;columns|=1u<<i;}
                edges+=i && abs(lum-last)>80;
                changes+=j && abs(lum-above[i])>80;
                above[i]=lum;
            }
            last=lum;
        }
        edge+=edges;
        structured+=edges>=4;
    }
    return dark>=2920 && left>=14 && edge>=20 && structured>=3 &&
           changes>=14 && std::popcount(columns)>=6;
}

bool letterboxMovie(const Frame& f,Rect v,bool allowHybridMask){
    if(!supportedView(v.w,v.h))return false;
    Hud h{f,v};
    // The opening movie fills 13–87% of the screen. Sample both black
    // gutters away from the subtitles and require picture at both seams
    // to distinguish the deeper desktop cinema layout and black fades.
    for(int y:{32,127,954,1065}){
        int lit=0;
        // A recording may include controls in the upper left corner.
        for(int x=y==127?600:24;x<1920;x+=48)
            if(h.lum(x,y)>20 && ++lit>4)return false;
    }
    auto litRow=[&](int y){
        int lit=0;
        for(int x=24;x<1920;x+=48)lit+=h.lum(x,y)>25;
        return lit;
    };
    if(litRow(910)>=4){
        if(litRow(165)>=4)return true;
        // The hybrid bar can cover even the outermost seam samples. Use
        // its declared geometry and two exposed picture rows below it.
        const auto mask=f.hybridSubtitleMask;
        const int seam=v.y+165*v.h/1080;
        if(allowHybridMask && mask.w && mask.y<=seam && mask.bottom()>seam){
            const int overlap=std::min(mask.right(),v.right())-std::max(mask.x,v.x);
            const int below=scaledInt(mask.bottom()-v.y,1080,v.h)+32;
            if(overlap>=v.w*3/4 && below<400 && litRow(below)>=4 && litRow(below+60)>=4)return true;
        }
    }
    // A line survives a fade to black. Battle emblems and vertical streaks
    // cross the blank rows above or below it, even on an otherwise black cut.
    for(int y:{966,1050})for(int x=640;x<1280;x+=2)
        if(h.lum(x,y)>100)return false;
    int ink=0;
    for(int y=985;y<1040;y+=4)for(int x=640;x<1280;x+=5)
        if(h.lum(x,y)>100 && ++ink>=12)return true;
    return false;
}
// The second line of ordinary dialogue occupies the same band as the
// touch player's subtitle. Look for evidence outside that band.
bool touchStory(const Frame& f,Rect v,bool keyboard){
    if(!supportedView(v.w,v.h) || (keyboard && guideLayout(f,v)!=GuideLayout::None))return false;
    if(f.hasAdvanceDiamond(v,false))return true;
    // On ultrawide phones the five gold controls are positioned from the
    // safe right edge, independently of the centered game viewport.
    const auto safe=FrameAnalysis::safeArea(f);
    if(safe.w>=v.w && (!keyboard || safe.w>v.w) && v.w>=v.h){
        Hud screen{f,{safe.right()-v.w,v.y,v.w,v.h}};
        int buttons=0;
        for(int i=0;i<5;++i){
            int gold=0,dark=0;
            for(int y=68;y<=100;y+=2)for(int x=1800;x<=1832;x+=2){
                auto p=screen.at(x-124*i,y);
                int red=p>>16&255,green=p>>8&255,blue=p&255;
                gold+=red>155 && red>green && green>blue+12 && red>blue+35;
                dark+=luminance(p)<135;
            }
            // A glyph is sparse. A gold wall or a flare can fill an entire
            // dark sample on the gacha animation while the controls are absent.
            if(gold>=8 && (keyboard || gold<=120) && dark>=120)++buttons;
            else if(i-buttons>=1)break;
        }
        if(buttons>=4)return true;
    }
    const auto bands=LayoutConfig{}.regions;
    if(!f.plateInterior(v,bands[0].pixels(v)).w)return false;
    auto upper=bands[1].pixels(v);
    upper.h/=2;
    return storyBaselineInk(f,upper).w!=0;
}

// The touch player draws a single line at 90.3% height. Find the inner
// rectangle of its rounded plate, not the outer video (which can be darker
// than the plate itself). The Japanese glyphs can be white or pale pink.
Rect mobileSubtitlePill(const Frame& f,Rect v,bool keyboard){
    return FrameAnalysis::get(f,v,keyboard?&FrameAnalysis::subtitlePill:&FrameAnalysis::subtitlePillNoKeys,[&]() -> Rect {
        if(!supportedView(v.w,v.h) || (keyboard && guideLayout(f,v)!=GuideLayout::None))return {};
        const int cx=v.x+v.w/2,gap=v.h/27;
        auto band=hud::subtitlePill.pixels(v);
        auto light=[&](int x,int y){return luminance(f.pixels()[size_t(y)*f.w+x]);};
        // Stop at a gap wider than one character or at the bright scenery
        // beside the plate. Leave room for ellipses and Japanese punctuation.
        auto end=[&](int dir){
            int last=cx;
            for(int x=cx;x>=band.x && x<band.right() && abs(x-last)<=gap;x+=dir){
                if(light(x,band.y)>115 || light(x,band.bottom()-1)>115)break;
                for(int y=band.y+1;y<band.bottom()-1;++y)
                    if(light(x,y)>115){last=x;break;}
            }
            return last;
        };
        int left=end(-1),right=end(1);
        if(right-left<v.h/14 || abs(left+right-2*cx)>v.h/26)return {};
        int ink=0,dark=0,edges=0,rim=0,top=band.bottom(),bottom=band.y;
        for(int x=left;x<=right;++x){
            int prev=light(x,band.y);
            for(int y:{band.y,band.bottom()-1}){
                const int l=light(x,y);
                rim+=l>=12 && l<80;
            }
            for(int y=band.y;y<band.bottom();++y){
                int l=light(x,y);
                dark+=l<72;
                edges+=l>115 && prev<90;
                if(l>115){
                    ++ink;
                    top=std::min(top,y);
                    bottom=std::max(bottom,y+1);
                }
                prev=l;
            }
        }
        const int width=right-left+1,area=width*band.h;
        if(bottom-top<v.h/45 || bottom-top>v.h/19 ||
           abs(top+bottom-band.y-band.bottom())>v.h/75 ||
           ink<area/28 || ink>area/3 || dark<area*3/5 || edges<width/3 || rim<width)return {};
        const auto modal=foreground(f,v,keyboard);
        if(modal.close || modal.bounds.w || gachaMenu(f,v,keyboard) || f.speechPanel(v,keyboard).w || touchStory(f,v,keyboard))return {};
        const int pad=std::min(v.h/60,v.w/12);
        return {left-pad,band.y,width+2*pad,band.h};
    });
}
LayoutConfig storyLayout(const LayoutConfig& cfg,const Frame& f,Rect v){
    const auto profile=inputProfile(f);
    bool player=profile.movie && profile.keyboard && f.movie(v);
    bool film=player || (profile.movie && f.film(v,profile.keyboard));
    // The Soul Gem on a black intertitle also lights the middle of the
    // legacy deep-letterbox probe. Its full story keyboard remains visible.
    if(film && !player && storyKeys(f,v)){
        auto center=f.hash(narrationBand.pixels(v),false);
        if(std::ranges::count_if(center,[](int l){return l<20;})>int(center.size())/2)film=false;
    }
    auto layout=cfg.layout(f.cinema(v,profile.keyboard),film);
    auto pill=profile.movie && profile.touch?mobileSubtitlePill(f,v,profile.keyboard):Rect{};
    if(player || pill.w || (profile.movie && letterboxMovie(f,v,profile.hybridMask))){
        layout.subtitles=true;
        layout.episode=layout.choices=false;
        layout.regions[1]=player?movieBand:pill.w?Roi::ratio(pill,v):letterboxBand;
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
static void readMap(const Frame& f,Rect v,MapHud& result){
    if(!inputProfile(f).keyboard)return;
    if(!supportedView(v.w,v.h))return;
    Hud h{f,v};
    if(guideLayout(f,v)==GuideLayout::Corridor){
        // Require two keycaps on dark backplates and the cream speech surface.
        result.bubble=h.bright(668,680,650,90)>32 && h.bright(753,836,193,54)<27 &&
                      h.bright(748,700,450,41)>35;
        if(result.bubble){
            if(h.bright(1579,368,30,31)>27 && h.bright(1579,443,30,31)>27)
                result.path=PathChoice::Pair;
            result.ink[3]=f.hash(hud::pathInk.pixels(v),true,false);
        }
        result.pickups=f.pickupRows(v);
        for(int i=0;i<3;++i)if(result.pickups&(1u<<i)){
            int y=hud::pickupY(i);
            result.ink[i]=f.hash(hudBox(v,178,y-32,895,y+33),true,false);
        }
    }else if(h.bright(622,447,29,31)>27 && h.bright(675,447,29,31)>27 &&
             h.bright(659,445,9,34)<10 && h.keys(hud::key::path)){
        result.path=PathChoice::Single;
    }
}
MapHud mapHud(const Frame& f,Rect v){
    MapHud result;
    readMap(f,v,result);
    return result;
}
const MapHud& FrameAnalysis::mapFor(const Frame& f,Rect v,std::optional<MapHud>& scratch){
    auto* owner=current(f);
    if(!owner){
        readMap(f,v,scratch.emplace());
        return *scratch;
    }
    auto& slot=owner->map;
    if(!slot.current(owner->epoch,v)){
        slot.stamp=0;
        slot.value={};
        readMap(f,v,slot.value);
        slot.view=v;
        slot.stamp=owner->epoch;
    }
    return slot.value;
}
bool gachaMenu(const Frame& f,Rect v,bool keyboard){
    keyboard=keyboard && inputProfile(f).keyboard;
    return FrameAnalysis::get(f,v,keyboard?&FrameAnalysis::gacha:&FrameAnalysis::gachaNoKeys,[&]() -> bool {
        if(v.w<320 || v.h<180)return false;
        // The six light dots of the banner-list button survive even a full flash
        // in the promotional video. Check the dark gaps, not the background art.
        Hud h{f,v};
        int dots=0,contrast=std::clamp(v.h/4,44,65);
        for(int x:{86,108})for(int y:{929,949,969})
            dots+=h.lum(x,y)>150 && h.lum(x,y)>h.lum(x,y+9)+contrast;
        return dots>=5 && ((keyboard && (h.key(hud::key::gacha) || h.key(hud::key::quickMenu))) ||
                           h.bright(1740,12,150,73,160)>5);
    });
}
bool rewardToast(const Frame& f,Rect v){
    return FrameAnalysis::get(f,v,&FrameAnalysis::reward,[&]() -> bool {
        if(v.w<320 || v.h<180)return false;
        Hud h{f,v};
        // The upper row of letters crosses y=119 while sliding. Require
        // darkness in the margin above it, never at a single glyph pixel.
        if(h.bright(95,104,310,10,119)>10)return false;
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
    });
}
}
