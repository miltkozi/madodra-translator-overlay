#pragma once
#include "banner_page.h"
#include "scene_router.h"

namespace md {
enum class UiPhase { manualRequest, autoRequest, displayed };
constexpr int sceneCutPercent(UiPhase phase) {
    return phase == UiPhase::manualRequest ? 35 : phase == UiPhase::autoRequest ? 30 : 25;
}

class UiSnapshot {
    using Samples = std::array<uint8_t, 48 * 12>;

    struct Tile {
        Rect region;
        int edges;
        uint64_t lastInk = 0;
        bool pending = false;
    };

    using TileInk=std::array<uint8_t,144>;
    enum class CardRejection { None, Suppressed, Rearmed };
    struct PopupTile {
        Rect region;
        int edges = 0;
        int meanLum = 0;
        int prevEdges = 0;
        int prevLum = 0;
        int settled=0,arrivalEdges=0;
        bool strong=false,paired=false,separated=false;
        uint64_t lastInk = 0;
        TileInk quiet{},current{},card{};
        TileInk priorQuiet{};
        int priorLum=0;
        CardRejection rejection=CardRejection::None;
        int vacantPolls=0;
    };

    struct Box {
        size_t index;
        Rect region;
        Samples samples;
        std::vector<Tile> neighbors;
    };

    std::vector<Box> boxes;
    std::vector<PopupTile> emptyTiles;
    std::vector<Rect> arrivals;
    struct CardInstance {
        Blocks required;
        struct Signature {Rect region;TileInk ink;};
        std::vector<Signature> signatures;
    } pendingCard;
    std::vector<const Block*> arrivalRows(const Blocks&)const;
    std::optional<POINT> cardOffset(const std::vector<const Block*>&,const Frame*)const;
    void observeTiles(const Frame&,bool pan);
    int lastScrollShift=0;
    enum class CollectionState { Vacant, Confirmed, Rejected };
    struct CollectionProbe {
        Rect slot;
        Samples baseline{},provisional{},confirmed{};
        int vacantPolls=0;
        CollectionState state=CollectionState::Vacant;
        bool candidate=false;
    };
    std::vector<CollectionProbe> collectionProbes;
    std::optional<Roi> lastCollection;
    void seedCollection(const Frame&,Rect);
    bool collectionAppeared(const Frame&,Rect);
    Blocks visible;
    std::vector<size_t> changedLabels;
    Rect panel{};
    Foreground front{};
    MapHud map{};
    GuideLayout strip=GuideLayout::None;
    CommandSelection selected = CommandSelection::None;
    CommandSelection underline = CommandSelection::None;
    std::optional<BannerPage> banner;
    bool exchangeGrid=false;
    bool guideOnly=false,enemyPanel=false;
    std::optional<Rect> rankTitle;
    Samples rankInk{};
    std::optional<Rect> party,collection;
    Samples collectionInk{};
    Samples partyInk{};
    Frame::Hash screen{},popupScreen{};
    static Samples sample(const Frame&, Rect);

  public:
    void begin(const Frame&, const Frame::Hash&, const Blocks&,const UiSnapshot* previous=nullptr);
    void retainTranslated(const Blocks&);
    void stabilizeExchangeHeading(const Frame&,Rect,Blocks&) const;
    void published(const Blocks& rows){visible=rows;}
    std::optional<Blocks> retireChanged();
    bool canPrune() const{return !changedLabels.empty() && !visible.empty();}
    bool growth = false;
    bool popupAppeared = false;
    bool hasArrival()const{return !arrivals.empty();}
    bool rememberArrival(const Blocks&,const Frame*);
    bool coversArrival(const Blocks& recognized,const Blocks* translated=nullptr)const;
    bool hasRejectedCard()const;
    void clearPopups();
    void rejectArrival();
    bool selectionChanged = false, partyChanged = false, collectionMoved = false;
    bool replaced = false;
    bool tracksLabels() const { return !boxes.empty(); }
    bool isBanner() const { return banner.has_value(); }
    bool newModal(const Frame&) const;
    bool changedHud(const Frame&,UiPhase phase=UiPhase::displayed) const;
    bool speakerChanged(const Frame&) const;
    bool grew(const Frame&);
    bool stale(const Frame&, const Frame::Hash&, UiPhase, bool battle = false);
};

}
