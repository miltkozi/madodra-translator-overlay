#pragma once
#include "ui_layout.h"
namespace md {
enum class SceneKind { Story, BattleCommand, BattleAction, MapExplore, MenuPopup, Transition, Unknown };
enum class CommandSelection { None, Attack, Skill };
CommandSelection commandSelection(const Frame&, Rect);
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
struct Foreground {
    Rect bounds{};
    bool toast=false;
    bool close=false;
};
Foreground foreground(const Frame&,Rect);
bool transition(const Frame&,Rect);
bool rewardToast(const Frame&, Rect);
bool gachaMenu(const Frame&, Rect);
bool storyKeys(const Frame&, Rect);
struct Prediction {
    SceneKind kind=SceneKind::Unknown;
    float confidence=0;
    std::array<float,6> probabilities{};
};
class SceneRouter {
    struct Model;
    std::unique_ptr<Model> model;
    bool uncertain=false;
    void fallback();
    SceneKind previous=SceneKind::Unknown;
public:
    SceneRouter();
    Str diagnostic;
    std::pair<int,int> inputSize()const;
    bool provisional()const{return uncertain;}
    ~SceneRouter();
    bool open(const Path& dir);
    std::optional<Prediction> infer(const Frame&,Rect);
    void reset(){uncertain=false;previous=SceneKind::Unknown;}
    static SceneKind anchors(const Frame&,Rect);
    SceneKind combine(SceneKind hud,std::optional<Prediction>);
    SceneKind classify(const Frame&,Rect);
};
inline bool allowNarration(NarrationScan mode,const Frame& frame,Rect view) {
    return mode==NarrationScan::Confirmed ||
           (mode==NarrationScan::Auto && SceneRouter::anchors(frame,view)==SceneKind::Story);
}

}
