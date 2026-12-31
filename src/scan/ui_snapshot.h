#pragma once
#include "banner_page.h"
#include "scene_router.h"
#include "content_watch.h"

namespace md {
enum class UiPhase { manualRequest, autoRequest, displayed };
constexpr int sceneCutPercent(UiPhase phase) {
    return phase == UiPhase::manualRequest ? 35 : phase == UiPhase::autoRequest ? 30 : 25;
}

struct UiChangeSet {
    bool stale=false, growth=false, speechReady=false, popupAppeared=false;
    bool selectionChanged=false, partyChanged=false, collectionMoved=false, replaced=false;
    bool bodyArrived=false;
    std::vector<size_t> changedLabels;
    uint64_t arrivalGeneration=0;
    bool hasArrival=false;
};

// The observer replaces a publication on commit or retirement.
// Neither observation nor repaint changes the source samples.
class UiSnapshot {
    friend class UiObserver;
    using Samples = std::array<uint8_t, 48 * 12>;

    struct Box {
        size_t index;
        Rect region;
        Samples samples;
    };

    std::vector<Box> boxes;
    Blocks visible;
    std::vector<bool> retired;
    Rect sourceView{};
    bool touchHome=false,homeSpeaking=false;
    Frame::Hash homeInk{};
    bool speechChanged(const Frame&)const;
    Rect panel{};
    Frame::Hash writingInk{};
    Foreground front{};
    std::optional<Frame::Hash> skillInk;
    MapHud map{};
    GuideLayout strip=GuideLayout::None;
    BattleSurface surface=BattleSurface::None;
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
    Frame::Hash screen{};
    static Samples sample(const Frame&,Rect,int halfX=0,int halfY=0);
    enum class Registration { Label, WholePlate };
    static bool retainedInk(const Box&,const Frame&,const Samples&,Registration=Registration::Label);

public:
    // Preserve a failed label's original samples across unrelated publications.
    struct LabelStamp {
        Block row;
        Samples ink;
        LabelStamp(const Frame&,const Block&);
        bool unchanged(const Frame&,bool requireInk=false)const;
    };
    void reconcile(const Frame&,Blocks&)const;
    bool withdrawn(const Blocks&,const Frame&)const;
    void stabilizeExchangeHeading(const Frame&,Rect,Blocks&) const;
    std::span<const Block> detectedRows()const{return visible;}
    Blocks overlayRows()const{
        Blocks out;
        for(size_t i=0;i<visible.size();++i)if(retired.empty() || !retired[i])out.push_back(visible[i]);
        return out;
    }
    bool mobileHome()const{return touchHome;}
    bool tracksLabels() const { return !boxes.empty(); }
    bool isBanner() const { return banner.has_value(); }
    bool canRepaint(const Frame&,Rect plate={}) const;
    bool retainsPlate(const Frame&,Rect plate)const;
    bool newModal(const Frame&) const;
    bool changedHud(const Frame&,UiPhase phase=UiPhase::displayed) const;
    bool speakerChanged(const Frame&) const;
};

class UiObserver {
    UiSnapshot baseline;
    using Samples=UiSnapshot::Samples;
    using Box=UiSnapshot::Box;
    static Samples sample(const Frame& f,Rect r){return UiSnapshot::sample(f,r);}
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

    struct Neighbors {size_t index; std::vector<Tile> tiles;};
    std::vector<Neighbors> neighbors;
    Frame::Hash popupScreen{};
    std::vector<PopupTile> emptyTiles;
    struct Arrival {Rect region;uint64_t generation;bool retried=false;};
    uint64_t generation=0;
    std::vector<Arrival> arrivals;
    void arrive(Rect region){
        if(std::ranges::find(arrivals,region,&Arrival::region)==arrivals.end())arrivals.emplace_back(region,++generation);
    }
    void withdraw(Rect region){
        std::erase_if(arrivals,[&](const Arrival& a){return a.region==region;});
        if(arrivals.empty())pendingCard={};
    }
    std::vector<Arrival> disconnected(std::vector<Rect> seeds,uint64_t capturedThrough)const;
    struct CardInstance {
        Blocks required;
        struct Signature {Rect region;TileInk ink;};
        std::vector<Signature> signatures;
    } pendingCard;
    std::vector<const Block*> arrivalRows(const Blocks&,uint64_t capturedThrough)const;
    std::optional<Point> cardOffset(const std::vector<const Block*>&,const Frame*)const;
    bool observeTiles(const Frame&,bool pan);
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
    // Central writing is distinct from the animated portrait and side banners.
    using HomeBands=std::array<uint64_t,128>;
    HomeBands homeBaseline{},homePrevious{};
    static HomeBands homeBands(const Frame&);
    bool homeGrowth(const Frame&);
    ContentWatch content;
    bool speechPending=false, speechSettled=false;
    Frame::Hash pendingInk{};
    Clock::time_point speechSince{};
    bool compare(const Frame&,const Frame::Hash&,UiPhase,bool,std::optional<Clock::time_point>,UiChangeSet&);
public:
    const UiSnapshot& snapshot()const{return baseline;}
    void begin(const Frame&,const Frame::Hash&,const Blocks&,const UiObserver* previous=nullptr);
    void retainTranslated(const Blocks&);
    void published(Blocks rows)noexcept;
    std::optional<Blocks> retirePlate(Rect);
    std::optional<Blocks> retireChanged(const UiChangeSet&);
    bool waitingForSpeech()const{return speechPending && !speechSettled;}
    bool hasArrival()const{return !arrivals.empty();}
    bool rememberArrival(const Blocks&,const Frame*,uint64_t capturedThrough);
    bool coversArrival(const Blocks& recognized,const Blocks* translated=nullptr,uint64_t capturedThrough=UINT64_MAX)const;
    bool remoteUpdate(const Blocks&,const Blocks* translated=nullptr)const;
    bool inheritArrival(const UiObserver&,uint64_t capturedThrough,std::span<const Block> rendered);
    bool hasRejectedCard()const;
    bool hasPopupEvidence()const;
    void clearPopups();
    uint64_t arrivalGeneration()const{return generation;}
    bool retryArrivals(uint64_t capturedThrough);
    bool observeGrowth(const Frame&);
    [[nodiscard]] UiChangeSet observe(const Frame&,const Frame::Hash&,UiPhase,bool battle=false,
                                      std::optional<Clock::time_point> observed=std::nullopt);
};
}
