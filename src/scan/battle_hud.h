#pragma once
#include "ui_ocr.h"

namespace md {
struct BattleHud {
    struct Plate {
        Rect region{};
        Block label{BlockKind::Ui,{},{},{}};
        Frame::Hash ink{};
        bool confirmed=false; // OCR agreement only.
        bool needsTranslation()const{return confirmed && !label.ja.empty() && label.ko.empty();}
        uint64_t signature{};
        unsigned misses{},legacyFailures{};
        Clock::time_point next{},providerAt{};
    };
    Plate title,action,follow,ultimate;
    enum class Side { Ally, Enemy };
    enum class Band { Title, Follow, Ultimate, Action, Effect };
    struct Crop {
        Band band{};
        Rect region{};
        Side side{};
        int targetId{};
        uint64_t signature{};
        int badge{}; // +1 blue, -1 red, 0 unbadged
        bool operator==(const Crop&)const=default;
    };
    struct Effect {
        Side side;
        int targetId;
        Rect anchorBox;
        Str ja,ko;
        Clock::time_point expiresAt,lastSeen;
        Rect source{};
    };
    std::vector<Effect> ticker;
    Blocks shown;
    bool active=false,ordinary=false;
    CommandSelection expanded=CommandSelection::None;
    using Lookup=std::function<Str(const Str&)>;
    void observeFrame(const Frame&,Rect,Clock::time_point);
    static constexpr size_t frameBudget=4;
    std::vector<Crop> planCrops(size_t budget=frameBudget,bool retryTranslation=false,
                                const std::function<bool(Rect)>& eligible={});
    Plate readPlate(const Frame&,const Crop&,Blocks,const Lookup&);
    void commitPlate(const Crop&,Plate);
    void retry(const Crop&,bool attempted=false,std::optional<Clock::time_point> deadline={});
    bool valid(const Crop&)const;
    bool followCrop(Crop&)const;
    void acceptOcr(const Frame&,const Crop&,Blocks,const Lookup&,Rect originalCrop={});
    Blocks buildBlocks()const;
    Plate* plate(Band);
    Blocks observe(const Frame&,Rect,Clock::time_point,const ReadRegion&,const Lookup&);
    bool different(const Blocks&)const;
    template<class Clear> bool validateScene(SceneKind scene,Clear clear){
        if(scene==SceneKind::BattleAction || scene==SceneKind::BattleCommand)return true;
        clear();
        *this={};
        return false;
    }

private:
    Rect view{},leftView{};
    Blocks fixed;
    std::vector<Crop> candidates,priorCandidates;
    struct Reading {
        Crop crop;
        Str ja;
        Clock::time_point next;
        Str fragment{};
        Rect anchor{};
        unsigned misses{};
        Frame::Hash ink{};
    };
    std::vector<Reading> readings;
    struct CachedPlate {Crop crop; Block label;};
    std::vector<CachedPlate> recent;
    Clock::time_point now{};
    size_t cursor{};
};
}
