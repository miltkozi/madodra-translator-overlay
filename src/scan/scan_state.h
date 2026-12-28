#pragma once
#include "scene_router.h"

namespace md {
inline constexpr auto diamondSettle = 35ms;
inline constexpr auto subtitleSettle = 60ms;
inline constexpr auto diamondCap = 120ms;
inline constexpr auto subtitleCap = 100ms;
inline constexpr auto dialogueCap = 420ms;

inline auto storyDelay(int debounce, bool diamond, bool subtitles) {
    if (subtitles) return subtitleSettle;
    auto delay = std::chrono::milliseconds(debounce);
    return diamond ? std::min(delay, diamondSettle) : delay;
}

inline bool storyReady(Clock::duration stable, int debounce, bool diamond, bool subtitles = false) {
    return stable >= storyDelay(debounce, diamond, subtitles);
}

struct FlashGate {
    bool paused = false;

    template <class Clear> bool suppress(bool white, Clear clear) {
        if (white && !paused) clear();
        paused = white;
        return paused;
    }
};

struct SkillBanner {
    std::optional<Block> displayed;
    Clock::time_point expires{};
    void remember(const Blocks&, Rect, bool ultimate = false);

    void detached(Clock::time_point now) {
        if (displayed) expires = now + 1500ms;
    }

    bool restore(Blocks&, Rect, Clock::time_point, bool ultimate = false);
};

struct AutoScan {
    static constexpr auto settle = 115ms;
    Clock::time_point changedAt{}, lastStarted{}, firstChange{};
    bool pending = false, verified = false, urgent = false;

    void changed(Clock::time_point t, bool immediate = false) {
        if (!pending) firstChange = t;
        changedAt = t;
        pending = true;
        verified = false;
        urgent = immediate;
    }

    void empty(Clock::time_point t) {
        urgent = false;
        if (!verified) {
            firstChange = changedAt = t;
            pending = true;
            verified = true;
        }
    }

    bool due(Clock::time_point t) const {
        return pending && (urgent || ((t - changedAt >= (verified ? 170ms : settle) || t - firstChange >= 600ms) &&
                            (lastStarted == Clock::time_point{} || t - lastStarted >= 900ms)));
    }
};

struct StoryInk {
    Rect region{};
    Frame::Hash samples{};
    int baselineContrast = 0;
    bool lost(const Frame&,bool checkContrast=false) const;
};

// Capture only title stroke pairs before the next desktop capture reuses
// the worker's DIB. The samples contain no pointers into the frame.
using PendingTitles=std::vector<TitleInk>;
PendingTitles snapshotTitles(const Frame&,const Blocks&);

struct StoryDisplay {
    enum class Action { keep, replace, clear };
    using Text = std::vector<std::pair<int, Str>>;
    Text displayed;
    Blocks layer;
    std::array<StoryInk,2> heads{};
    std::vector<StoryInk> remainingLines;
    bool centered = false;
    TitleInk title, retiredTitle;
    Clock::time_point titleRetry{},filmExitUntil{};
    std::optional<Block> lastSubtitle;
    void filterFilmEcho(const Frame&,Blocks&,Clock::time_point) const;
    bool validatePendingTitle(const PendingTitles&,const Frame&,Blocks&,Clock::time_point) const;
    void rememberInk(const Frame&, Rect);
    bool replaced(const Frame&) const;
    bool retireTitle(const Frame&, Clock::time_point now=Clock::now());
    void preserveTitle(const Frame&,Blocks&,Clock::time_point now=Clock::now()) const;
    bool emptyOnce = false;
    bool showingFilm = false, showingCinema = false;
    Clock::time_point storyEndedAt{};

    static Text identity(const Blocks& blocks) {
        Text text;
        for (auto& b : blocks) text.emplace_back(b.kind, b.ja);
        return text;
    }

    Action inspect(const Text& next) const {
        if (next == displayed) return Action::keep;
        return next.empty() ? Action::clear : Action::replace;
    }

    bool inStory() const { return !displayed.empty(); }
    int delay(int debounce) const { return emptyOnce ? 70 : debounce; }

    void reset(bool sameWindow, Clock::time_point now) {
        auto end = inStory() ? now : storyEndedAt;
        *this = {};
        if (sameWindow) storyEndedAt = end;
    }

    bool confirmEmpty(bool empty) {
        if (!empty || !inStory()) {
            emptyOnce = false;
            return false;
        }
        return !std::exchange(emptyOnce, true);
    }

    bool moved(const Blocks& next) const {
        if (next.size() != layer.size()) return true;
        for (size_t i = 0; i < next.size(); ++i) {
            auto a = layer[i].box, b = next[i].box;
            if (std::max({abs(a.x - b.x), abs(a.y - b.y), abs(a.w - b.w), abs(a.h - b.h)}) > std::max(5, a.h / 4))
                return true;
        }
        return false;
    }

    void commit(Text next, Clock::time_point now) {
        if (inStory() && next.empty()) storyEndedAt = now;
        emptyOnce = false;
        if (next.empty()) {
            layer.clear();
            heads = {};
            remainingLines.clear();
            centered = false;
            title = {};
            showingFilm = showingCinema = false;
        }
        displayed = std::move(next);
    }

    void setLayer(const Blocks& shown, bool film, bool cinema) {
        layer = shown;
        if(film){
            auto body=std::ranges::find(shown,1,&Block::kind);
            if(body!=shown.end())lastSubtitle=*body;
            filmExitUntil={};
        }
        showingFilm = film;
        showingCinema = cinema && !film;
    }

    bool canAutoScan(Clock::time_point now) const {
        return !inStory() && (storyEndedAt == Clock::time_point{} || now - storyEndedAt >= 900ms);
    }
};
enum class UiPhase { manualRequest, autoRequest, displayed };
constexpr int sceneCutPercent(UiPhase phase) {
    return phase == UiPhase::manualRequest ? 35 : phase == UiPhase::autoRequest ? 30 : 25;
}

struct BannerPage {
    Frame::Hash heading{}, cards{};
    static BannerPage read(const Frame&, Rect);
    bool headingChanged(const BannerPage&) const;
    bool changed(const BannerPage&) const;
    bool loading() const {
        return std::ranges::count(heading, uint8_t{240}) * 10 > int(heading.size()) * 9;
    }
};

class UiSnapshot {
    using Samples = std::array<uint8_t, 48 * 12>;

    struct Tile {
        Rect region;
        int edges;
        bool pending = false;
    };

    struct Box {
        size_t index;
        Rect region;
        Samples samples;
        std::vector<Tile> neighbors;
    };

    std::vector<Box> boxes;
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
    std::optional<Rect> rankTitle;
    Samples rankInk{};
    std::optional<Rect> party,collection;
    Samples collectionInk{};
    Samples partyInk{};
    Frame::Hash screen{};
    static Samples sample(const Frame&, Rect);

  public:
    void begin(const Frame&, const Frame::Hash&, const Blocks&);
    void retainTranslated(const Blocks&);
    void stabilizeExchangeHeading(const Frame&,Rect,Blocks&) const;
    void published(const Blocks& rows){visible=rows;}
    std::optional<Blocks> retireChanged();
    bool canPrune() const{return !changedLabels.empty() && !visible.empty();}
    bool growth = false;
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

using Signature = std::array<Frame::Hash, 8>;
Signature storyHashes(const Frame&, Rect, const Config&);
bool different(const Signature&, const Signature&, bool, bool center = true);

inline bool storyAllowed(SceneKind hud) {
    return hud == SceneKind::Unknown || hud == SceneKind::Story;
}

struct SkillWatch {
    std::array<Frame::Hash, skillAreas.size()> baseline{};
    bool seeded = false, emptyOnce = false;
    Clock::time_point next{};
    SkillBanner banner, ultimate;
    GuideLayout strip=GuideLayout::None;
    bool titleGone=false,compact=false;
    bool changed(const Frame&, Rect, Clock::time_point);

    void started(Clock::time_point now) { next = now + 180ms; }

    bool retryMissingTitle(const Blocks&,Rect);
    void remember(const Blocks&, Rect);
    void restore(Blocks&, Rect, Clock::time_point);

    void detached(Clock::time_point now) {
        banner.detached(now);
        ultimate.detached(now);
    }
};

struct ScanState {
    ScanRoute route = ScanRoute::Full;
    CommandSelection command = CommandSelection::None;
    Clock::time_point commandSettle{};
    SkillWatch skills;
    MapHud map{};
    Foreground front{};
    Clock::time_point noticeFadeUntil{},bracketUntil{};
    bool rejectMixedMenu(const Blocks&,Rect,Clock::time_point);
    bool canScanUi(const Frame&,Rect,Clock::time_point) const;
    bool holdIncomplete(const Blocks&,bool unmarked,Clock::time_point);
    void filterFadingNotice(Blocks&,Rect,Clock::time_point) const;
    bool hudChanged=false;
    GuideLayout lastStrip=GuideLayout::None;
    bool selectRoute(SceneKind, bool provisional, bool manual);
    void dirtyStory(Clock::time_point now){
        if(!storyPending){firstDirty=now;lastGrowth={};}
        storyPending=true;
        stable=now;
    }
    void acceptVerified(const Signature&,NarrationScan);
    void observeStory(const Signature&, Clock::time_point, bool force);
    std::optional<NarrationScan> storyPass(Clock::time_point, int debounce, bool diamond, bool subtitles = false) const;
    std::optional<NarrationScan> storyPass(const Frame&,Rect,const Config&,bool cinema,Clock::time_point) const;
    bool acceptStoryRead(const Blocks&,bool centered,NarrationScan,Clock::time_point);
    Clock::time_point nextStoryWake(Clock::time_point captured, const Config& layout) const;
    bool refreshGuides(const Frame&, Rect, bool enabled, Cache&, Clock::time_point);
    bool observePanel(const Frame&, Rect);
    bool observeUi(const Frame&, Rect, const Frame::Hash&, Clock::time_point, bool panelChange, bool& skipUi);
    bool scheduleRefresh(Clock::time_point, bool interrupted, bool retryNow = false);
    bool discontinuity(const Frame&, const Frame::Hash&, bool switched, UiPhase phase = UiPhase::displayed,
                       const UiSnapshot* candidate = nullptr) const;
    bool uiDue(Clock::time_point now) const;
    bool retireLine(const Frame&,Clock::time_point);
    bool expireStoryLayout(bool film, bool cinema, Clock::time_point);
    bool clearAfterScan(bool empty, Clock::time_point);
    template <class Clear> bool dismissForModal(SceneKind hud, Clock::time_point now, Clear clear) {
        if (route != ScanRoute::Dialogue || hud != SceneKind::MenuPopup) return false;
        display.commit({}, now);
        storyPending = false;
        route = ScanRoute::Full;
        initialized = false;
        automatic.changed(now);
        clear();
        return true;
    }
    bool acceptStory(const Result<void>&) const;
    bool initialized = false, storyPending = false, showingUi = false, manualStarted = false;
    StoryDisplay display;
    Blocks guides;
    GuideLayout guideStrip=GuideLayout::None;
    Clock::time_point guideCheck{}, centerStable{};
    bool centerPending=false, lowerEmpty=false;
    Clock::time_point firstDirty{}, lastGrowth{}, stable{}, retry{}, manualRefreshAt{};
    Signature story{};
    Frame::Hash screen{};
    Rect panel{};
    Frame::Hash panelInk{};
    UiSnapshot ui;
    std::optional<BannerPage> banner;
    std::optional<Frame::Hash> interiorBefore;
    bool interiorRefresh = false;
    bool holdingMenu = false;
    FlashGate flash;
    AutoScan automatic;

    void reset(bool same = true) {
        display.reset(same, Clock::now());
        auto ended = display.storyEndedAt;
        *this = {};
        display.storyEndedAt = ended;
    }
};

// While a replacement is in flight, the visible layer still owns its baselines.
struct UiAttempt {
    UiSnapshot candidate;
    bool published = false;

    UiSnapshot& current(ScanState& state) { return published ? state.ui : candidate; }

    void commit(ScanState& state) {
        if (!published) state.ui = std::move(candidate);
        published = state.showingUi = true;
    }

    bool finish(ScanState& state, const Blocks& found, Clock::time_point now) {
        if (published) state.ui.retainTranslated(found);
        else state.automatic.empty(now);
        return published;
    }
};
}
