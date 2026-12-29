#include "frame_observations.h"
#include "config.h"
#include "hud_sampler.h"

namespace md {
using hud_detail::Hud;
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
    return FrameAnalysis::get(f,v,&FrameAnalysis::command,[&]() -> CommandSelection {
        Hud h{f,v};
        auto strip=guideLayout(f,v);
        if(strip==GuideLayout::Tab || strip==GuideLayout::SingleTab){
            if(auto command=underlinedCommand(f,v);command!=CommandSelection::None)return command;
        }
        if(h.ring(1582,886))return CommandSelection::Attack;
        if(h.ring(1778,798))return CommandSelection::Skill;
        return CommandSelection::None;
    });
}
GuideLayout storyKeyboard(const Frame& f,Rect v){
    return FrameAnalysis::get(f,v,&FrameAnalysis::keyboard,[&]() -> GuideLayout {
        return Hud{f,v}.storyKeyboard();
    });
}
GuideLayout guideLayout(const Frame& f,Rect v){
    return FrameAnalysis::get(f,v,&FrameAnalysis::layout,[&]() -> GuideLayout {
        return Hud{f,v}.layout();
    });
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
static void readMap(const Frame& f,Rect v,MapHud& result){
    if(!supportedView(v.w,v.h))return;
    Hud h{f,v};
    if(guideLayout(f,v)==GuideLayout::Corridor){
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
bool gachaMenu(const Frame& f,Rect v){
    return FrameAnalysis::get(f,v,&FrameAnalysis::gacha,[&]() -> bool {
        if(v.w<320 || v.h<180)return false;
        // The six light dots of the banner-list button survive even a full flash
        // in the promotional video. Check the dark gaps, not the background art.
        Hud h{f,v};
        int dots=0,contrast=std::clamp(v.h/4,44,65);
        for(int x:{86,108})for(int y:{929,949,969})
            dots+=h.lum(x,y)>150 && h.lum(x,y)>h.lum(x,y+9)+contrast;
        return dots>=5 && (h.key(1080) || h.key(1425) || h.bright(1740,12,150,73,160)>5);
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
