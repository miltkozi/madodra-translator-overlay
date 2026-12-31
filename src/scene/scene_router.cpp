#include "frame_observations.h"
#include "portable/unicode.h"
#include "hud_sampler.h"

namespace md {
using hud_detail::Hud;
LayoutProfile inputProfile(const Frame& f){return FrameAnalysis::layoutFor(f);}

// Title screens have a version, a centered start prompt and credits.
// Home has navigation captions on both sides and resources above the character.
bool touchMenu(const Frame& f,Rect v){
    if(!supportedView(v.w,v.h))return false;
    Hud h{f,v};
    auto ink=[&](int x,int y,int w,int height){
        int strokes=0;
        for(int i=y;i<y+height;i+=3)for(int j=x;j<x+w-3;j+=4){
            int a=h.lum(j,i),b=h.lum(j+3,i);
            if(std::max(a,b)>170 && abs(a-b)>85)++strokes;
        }
        return strokes;
    };
    if(ink(20,15,360,70)>=14 && ink(740,840,440,145)>=32 &&
       ink(520,1000,880,75)>=55 && ink(580,230,760,430)>=150)return true;
    int links=0,strong=0;
    for(int x:{60,360,660,960,1260,1560}){
        int hits=ink(x,935,270,74);
        links+=hits>=9;
        strong+=hits>=25;
    }
    return links>=5 && strong>=3 && ink(50,20,440,90)>=60 && ink(700,20,510,90)>=14;
}
static bool detectTransition(const Frame& f,Rect v,const LayoutProfile& profile){
    if(profile.keyboard){
        auto strip=guideLayout(f,v);
        if(strip==GuideLayout::Story || strip==GuideLayout::ShortStory || (profile.movie && playerStrip(strip)))return false;
    }
    if(f.whiteout(v))return !(profile.movie && profile.touch && mobileSubtitlePill(f,v,profile.keyboard).w) &&
        !rewardToast(f,v) && !(profile.keyboard && actionStrip(guideLayout(f,v)));
    if(v.w<=0 || v.h<=0)return false;
    Hud h{f,v};int lit=0;
    for(int y=0;y<40;++y)for(int x=0;x<64;++x)
        if(h.lum(15+x*30,13+y*27)>13 && ++lit>204)return false;
    // OCR, revalidation and routing must agree on subtitles over a fade.
    return !profile.movie || (!letterboxMovie(f,v,profile.hybridMask) && !(profile.touch && mobileSubtitlePill(f,v,profile.keyboard).w));
}
bool transition(const Frame& f,Rect v){
    return FrameAnalysis::get(f,v,&FrameAnalysis::transition,[&]{return detectTransition(f,v,LayoutProfile::mixed());});
}
// Touch layouts can put the close glyph outside the centered 16:9 view.
// Two separate light action buttons on a dim panel are not story text, even
// when the left caption sits entirely inside the dialogue ROI.
bool pairedModal(const Frame& f,Rect v){
    Hud h{f,v};
    if(h.lum(960,860)>100)return false;
    for(int x:{725,1195}){
        if(h.bright(x-160,830,320,60,120)<48 ||
           h.bright(x-160,772,320,30,100)>5 ||
           h.bright(x-160,920,320,30,100)>5)return false;
    }
    int edges=0;
    for(int y=330;y<=750;y+=60){
        int left=h.lum(290,y),right=h.lum(1630,y);
        edges+=left>=25 && left<=90 && right>=25 && right<=90 &&
               left>h.lum(175,y)+12 && right>h.lum(1745,y)+12;
    }
    return edges>=5;
}

namespace {
namespace key=hud::key;
SceneKind combatAnchor(const Hud& h,const LayoutProfile& profile){
    using enum SceneKind;
    if(profile.touch && !profile.keyboard && touchUltimate(h.f,h.v))return BattleAction;
    if(profile.touch && BattleViews(h.v,h.f.w).wide){
        if(!battlePresence(h.f,h.v))return Unknown;
        return battleSurface(h.f,h.v)==BattleSurface::Ordinary?BattleCommand:BattleAction;
    }
    bool battleKeys=profile.keyboard && h.key(key::battle) && h.key(key::pause);
    // Tab moves when Q/E disappears. Space and I stay during targeting.
    bool controls=profile.keyboard && h.key(key::details) && h.key(key::enemy) &&
                  (h.key(key::tab) || h.key(key::singleTab) || h.key(key::target));
    bool keyboard=battleKeys && h.key(key::speed) && !h.key(key::autoPlay);
    if(keyboard && controls)return BattleCommand;
    if((battleKeys || h.queue()) && h.formation())
        return controls || commandSelection(h.f,h.v,profile.keyboard)!=CommandSelection::None ? BattleCommand : BattleAction;
    return keyboard?BattleAction:Unknown;
}

SceneKind detectAnchors(const Frame& f,Rect v,const LayoutProfile& profile,bool mixed){
    using enum SceneKind;
    using enum LayoutProfile::Detector;
    auto layout=profile.keyboard?guideLayout(f,v):GuideLayout::None;
    if(profile.movie && playerStrip(layout))return Story;
    if(mixed?transition(f,v):detectTransition(f,v,profile))return Transition;
    if(profile.touch && !profile.keyboard && touchMenu(f,v))return MenuPopup;
    Hud h{f,v};
    std::optional<MapHud> scratch;
    std::optional<bool> letterbox;
    auto cinema=[&]{
        if(!letterbox)letterbox=f.cinema(v,profile.keyboard);
        return *letterbox;
    };
    for(auto detector:profile.priority){
        switch(detector){
        case GuideStrip:
            if(layout==GuideLayout::Corridor)return h.notice()?MenuPopup:MapExplore;
            if(layout==GuideLayout::Cinema || layout==GuideLayout::PauseOnly)return BattleAction;
            break;
        case ForegroundPanel:{
            auto modal=foreground(f,v,profile.keyboard);
            if(modal.close || modal.bounds.w || gachaMenu(f,v,profile.keyboard))return MenuPopup;
            break;
        }
        case Navigation:
            // Complete hub and map strips beat the overlapping combat keys.
            if(layout==GuideLayout::Home)return MenuPopup;
            if(layout==GuideLayout::Tab || layout==GuideLayout::SingleTab ||
               layout==GuideLayout::SingleTarget || layout==GuideLayout::Target)return BattleCommand;
            // Single paths require the D-branch keycaps. The rest of
            // MapHud is used by the keyboard strip observer outside routing.
            if(profile.keyboard && FrameAnalysis::mapFor(f,v,scratch).path==PathChoice::Single)return MapExplore;
            if(profile.keyboard && h.keys(key::quest))return MenuPopup;
            break;
        case Combat:
            if(auto scene=combatAnchor(h,profile);scene!=Unknown)return scene;
            break;
        case Map:
            if(f.speechPanel(v,profile.keyboard).w)return MapExplore;
            if(profile.keyboard && ((h.key(key::map) && h.key(key::details) && h.key(key::pause) && h.bright(20,8,695,210,125)>=2) ||
               (h.key(key::mapLeft) && h.key(key::mapRight) && h.key(key::mapUp) && h.key(key::mapDown) && !h.key(key::autoPlay))))
                return h.episodeDrawer()?MenuPopup:MapExplore;
            break;
        case Footer:
            // A bright footer button can contain a diamond-like glint.
            if(profile.keyboard && !cinema() && h.key(key::pause) && !h.key(key::autoPlay) &&
               h.key(key::footerLeft) && h.key(key::footerRight))return MenuPopup;
            break;
        case PairedModal:
            if(profile.touch && !(profile.keyboard && storyKeys(f,v)) && pairedModal(f,v))return MenuPopup;
            break;
        case MovieSeam:
            if(profile.movie && (letterboxMovie(f,v,profile.hybridMask) || (profile.touch && mobileSubtitlePill(f,v,profile.keyboard).w)))return Story;
            break;
        case Advance:
            if(f.hasAdvanceDiamond(v,cinema()))return Story;
            break;
        case Film:
            if(profile.movie && f.film(v,profile.keyboard))return Story;
            break;
        case TouchDialogue:
            if(profile.touch && touchStory(f,v,profile.keyboard))return Story;
            break;
        case StoryKeys:
            if(profile.keyboard && h.key(key::autoPlay) && h.key(key::fastForward) &&
               ((h.key(key::space) && h.key(key::log)) || cinema()))return Story;
            break;
        case ControllerDialogue:{
            if(!profile.controller)break;
            int y=cinema()?748:820;
            if(h.bright(805,y-18,310,42)>1 && h.bright(605,y+50,710,105)>1 &&
               h.bright(70,y-14,425,135,96)<5 && h.bright(1425,y-14,425,135,96)<5 &&
               (cinema() || h.bright(70,y-220,1780,135,96)>20))return Story;
            break;
        }
        }
    }
    return Unknown;
}
}

SceneKind SceneRouter::anchors(const Frame& f,Rect v,const LayoutProfile& profile){
    // The frame cache is keyed only by viewport and capture epoch. Share
    // profile-independent facts, but reserve the final HUD slot for mixed.
    if(profile!=LayoutProfile::mixed())return detectAnchors(f,v,profile,false);
    return FrameAnalysis::get(f,v,&FrameAnalysis::hud,[&]{return detectAnchors(f,v,profile,true);});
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

std::pair<int,int> SceneRouter::inputSize()const{
    return model?model->inputSize():std::pair{0,0};
}
void SceneRouter::fallback(){
    model.reset();
    reset();
    diagnostic=L"Scene HUD fallback";
}
std::optional<Prediction> SceneRouter::infer(const Frame& f, Rect view) {
    if (model) {
        try {
            return model->predict(f, view);
        } catch (const std::exception& e) {
            fallback();
            try{diagnostic+=L": "+Str(scalarPrefix(utf8ToStr(e.what()),140));}
            catch(const std::runtime_error&){} // Some third-party errors are not UTF-8.
        } catch (...) {
            fallback();
        }
    }
    return {};
}

SceneKind SceneRouter::classify(const Frame& f, Rect view) {
    auto hud = anchors(f, view, profile);
    return combine(hud, hud == SceneKind::Unknown ? infer(f, view) : std::nullopt);
}
}
