#include "frame_observations.h"
#include "portable/unicode.h"
#include "hud_sampler.h"

namespace md {
using hud_detail::Hud;
bool transition(const Frame& f,Rect v){
    return FrameAnalysis::get(f,v,&FrameAnalysis::transition,[&]() -> bool {
        if(storyKeys(f,v) || f.movie(v))return false;
        if(f.whiteout(v))return !mobileSubtitlePill(f,v).w && !rewardToast(f,v) && !actionStrip(guideLayout(f,v));
        if(v.w<=0 || v.h<=0)return false;
        Hud h{f,v};int lit=0;
        for(int y=0;y<40;++y)for(int x=0;x<64;++x)
            if(h.lum(15+x*30,13+y*27)>13 && ++lit>204)return false;
        // OCR, revalidation and routing must agree on subtitles over a fade.
        return !letterboxMovie(f,v) && !mobileSubtitlePill(f,v).w;
    });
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

SceneKind SceneRouter::anchors(const Frame& f,Rect v){
    return FrameAnalysis::get(f,v,&FrameAnalysis::hud,[&]() -> SceneKind {
        using enum SceneKind;
        namespace key=hud::key;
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
        std::optional<MapHud> scratch;
        if(FrameAnalysis::mapFor(f,v,scratch).path==PathChoice::Single)return MapExplore;
        // An open quest party panel adds W/Up and Q/E to the underlying
        // map shortcuts. A visible D branch takes precedence above.
        if(h.keys(key::quest))return MenuPopup;
        bool battleKeys=h.key(key::battle) && h.key(key::pause);
        // Tab moves from x=410 to 716 when Q/E disappears. Space and I
        // stay put, including during ultimate targeting (Q/E without Tab).
        bool controls=h.key(key::details) && h.key(key::enemy) && (h.key(key::tab) || h.key(key::singleTab) || h.key(key::target));
        // The keyboard strip is already opaque while HP bars are fading in.
        bool keyboard=battleKeys && h.key(key::speed) && !h.key(key::autoPlay);
        if(keyboard && controls)return BattleCommand;
        if((battleKeys || h.queue()) && h.formation()){
            return controls || commandSelection(f,v)!=CommandSelection::None ? BattleCommand : BattleAction;
        }
        if(keyboard)return BattleAction;
        if(f.speechPanel(v).w)return MapExplore;
        if((h.key(key::map) && h.key(key::details) && h.key(key::pause) && h.bright(20,8,695,210,125)>=2) ||
           (h.key(key::mapLeft) && h.key(key::mapRight) && h.key(key::mapUp) && h.key(key::mapDown) && !h.key(key::autoPlay)))
            return h.episodeDrawer()?MenuPopup:MapExplore;
        bool cinema=f.cinema(v);
        // A bright footer button can contain an isolated diamond-like glint.
        if(!cinema && h.key(key::pause) && !h.key(key::autoPlay) && h.key(key::footerLeft) && h.key(key::footerRight))return MenuPopup;
        if(!storyKeys(f,v) && pairedModal(f,v))return MenuPopup;
        if(letterboxMovie(f,v) || mobileSubtitlePill(f,v).w || f.hasAdvanceDiamond(v,cinema) || f.film(v))return Story;
        if(touchStory(f,v))return Story;
        if(h.key(key::autoPlay) && h.key(key::fastForward) && ((h.key(key::space) && h.key(key::log)) || cinema))return Story;
        // In a controller layout the keyboard strip can be hidden.
        int y=cinema?748:820;
        if(h.bright(805,y-18,310,42)>1 && h.bright(605,y+50,710,105)>1 &&
           h.bright(70,y-14,425,135,96)<5 && h.bright(1425,y-14,425,135,96)<5 &&
           (cinema || h.bright(70,y-220,1780,135,96)>20))return Story;
        return Unknown;
    });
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
    auto hud = anchors(f, view);
    return combine(hud, hud == SceneKind::Unknown ? infer(f, view) : std::nullopt);
}
}
