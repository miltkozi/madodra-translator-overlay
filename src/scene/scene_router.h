#pragma once
#include "hud_geometry.h"
namespace md {
enum class SceneKind { Story, BattleCommand, BattleAction, MapExplore, MenuPopup, Transition, Unknown };
enum class CommandSelection { None, Attack, Skill };
CommandSelection commandSelection(const Frame&, Rect,bool keyboard=true);
CommandSelection underlinedCommand(const Frame&,Rect);
bool compactCommands(const Frame&,Rect);
enum class ScanRoute { Pause, Dialogue, Commands, Skills, Map, Full };
constexpr ScanRoute routeFor(SceneKind kind,bool manual=false){
    if(kind==SceneKind::Transition)return ScanRoute::Pause;
    if(manual)return ScanRoute::Full;
    switch(kind){
    case SceneKind::Story:return ScanRoute::Dialogue;
    case SceneKind::BattleCommand:return ScanRoute::Commands;
    case SceneKind::BattleAction:return ScanRoute::Skills;
    case SceneKind::MapExplore:return ScanRoute::Map;
    default:return ScanRoute::Full;
    }
}
enum class GuideLayout { None, Story, ShortStory, Movie, Home, Cinema, Target, SingleTarget, Corridor, Battle, PauseOnly, Tab, SingleTab, SkipOnly };
GuideLayout guideLayout(const Frame&,Rect);
inline bool playerStrip(GuideLayout strip){
    return strip==GuideLayout::Movie || strip==GuideLayout::SkipOnly;
}
inline auto playerSlots(GuideLayout strip){
    return std::span(hud::captions::movieControls).last(strip==GuideLayout::SkipOnly?1:2);
}
enum class BattleSurface { None, Ordinary, Inactive, Target, Cinema };
bool touchUltimate(const Frame&,Rect);
bool battlePresence(const Frame&,Rect);
BattleSurface battleSurface(const Frame&,Rect);
GuideLayout storyKeyboard(const Frame&,Rect);
inline bool actionStrip(GuideLayout strip){
    return strip==GuideLayout::Cinema || strip==GuideLayout::PauseOnly || strip==GuideLayout::Battle;
}
inline bool battleStrip(GuideLayout strip){
    using enum GuideLayout;
    return actionStrip(strip) || strip==Target || strip==SingleTarget || strip==Tab || strip==SingleTab;
}
enum class RewardPanel { None, Limit, Player, Opening, Result, Stats };
struct Foreground {
    Rect bounds{};
    bool toast=false;
    bool close=false;
    RewardPanel reward=RewardPanel::None;
    int titleY=0;
    bool advance=false;
    bool changed(const Foreground& other) const{
        return advance!=other.advance || toast!=other.toast || reward!=other.reward || titleY!=other.titleY ||
               (toast && bounds!=other.bounds);
    }
};
Foreground foreground(const Frame&,Rect,bool keyboard=true);
bool pairedModal(const Frame&,Rect);
bool transition(const Frame&,Rect);
bool rewardToast(const Frame&, Rect);
bool gachaMenu(const Frame&, Rect,bool keyboard=true);
bool storyKeys(const Frame&, Rect);
enum class PathChoice { None, Single, Pair };
struct MapHud {
    unsigned pickups=0;
    PathChoice path=PathChoice::None;
    bool bubble=false;
    std::array<Frame::Hash,4> ink{};
    bool changed(const MapHud&) const;
    bool active() const{return pickups || bubble || path!=PathChoice::None;}
};
MapHud mapHud(const Frame&,Rect);
struct Prediction {
    SceneKind kind=SceneKind::Unknown;
    float confidence=0;
    std::array<float,6> probabilities{};
};
struct SceneModel {
    virtual ~SceneModel()=default;
    virtual Prediction predict(const Frame&,Rect)=0;
    virtual std::pair<int,int> inputSize()const=0;
};
// Input capabilities are independent of the host OS. A hybrid recording
// can supply a masked movie seam even on a desktop replay. Strong player
// controls and transitions always precede these ordered, weaker anchors.
struct LayoutProfile {
    bool keyboard=true, touch=true, controller=true, hybridMask=true, movie=true;
    enum class Detector {
        GuideStrip, ForegroundPanel, Navigation, Combat, Map, Footer,
        PairedModal, MovieSeam, Advance, Film, TouchDialogue, StoryKeys, ControllerDialogue
    };
    std::array<Detector,13> priority{
        Detector::GuideStrip, Detector::ForegroundPanel, Detector::Navigation, Detector::Combat,
        Detector::Map, Detector::Footer, Detector::PairedModal, Detector::MovieSeam,
        Detector::Advance, Detector::Film, Detector::TouchDialogue, Detector::StoryKeys,
        Detector::ControllerDialogue
    };
    constexpr bool operator==(const LayoutProfile&)const=default;
    static constexpr LayoutProfile mixed(){return {};}
    static constexpr LayoutProfile keyboardOnly(){return {true,false,false,false};}
    static constexpr LayoutProfile touchOnly(){return {false,true,false,false};}
    static constexpr LayoutProfile controllerOnly(){return {false,false,true,false};}
    static constexpr LayoutProfile hybrid(){return {false,true,false,true};}
};

// Capture-local profile, including subsequent OCR and revalidation passes.
LayoutProfile inputProfile(const Frame&);
bool touchMenu(const Frame&,Rect);
class SceneRouter {
    LayoutProfile profile;
    std::unique_ptr<SceneModel> model;
    bool uncertain=false;
    void fallback();
    SceneKind previous=SceneKind::Unknown;
public:
    explicit SceneRouter(std::unique_ptr<SceneModel> backend=nullptr,LayoutProfile layout={})
        :profile(layout),model(std::move(backend)){}
    explicit SceneRouter(LayoutProfile layout):SceneRouter(nullptr,layout){}
    Str diagnostic;
    std::pair<int,int> inputSize()const;
    bool provisional()const{return uncertain;}
#ifdef _WIN32
    // Supplied by the desktop model adapter.
    bool open(const std::filesystem::path& dir);
#endif
    std::optional<Prediction> infer(const Frame&,Rect);
    void reset(){uncertain=false;previous=SceneKind::Unknown;}
    void setProfile(LayoutProfile layout){profile=layout;reset();}
    static SceneKind anchors(const Frame& f,Rect v){return anchors(f,v,inputProfile(f));}
    static SceneKind anchors(const Frame&,Rect,const LayoutProfile&);
    SceneKind combine(SceneKind hud,std::optional<Prediction>);
    SceneKind classify(const Frame&,Rect);
};
}
