#pragma once
#include "scene_router.h"
#include "cache.h"
#include "ocr_text.h"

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
    using Text = std::vector<std::pair<BlockKind, Str>>;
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
    bool followMotion(const Frame&);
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

    void publish(const Blocks& rows,bool film,bool cinema,Clock::time_point now){
        commit(identity(rows),now);
        centered=isCentered(rows);
        setLayer(rows,film,cinema);
    }
    static bool isCentered(const Blocks& rows){
        return std::ranges::any_of(rows,[](const Block& b){return b.kind==BlockKind::Dialogue && b.narration;});
    }

    void setLayer(const Blocks& shown, bool film, bool cinema) {
        layer = shown;
        if(film){
            auto body=std::ranges::find(shown,BlockKind::Dialogue,&Block::kind);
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
using Signature = std::array<Frame::Hash, 8>;
Signature storyHashes(const Frame&, Rect, const LayoutConfig&);
bool different(const Signature&, const Signature&, bool, bool center = true);

inline bool storyAllowed(SceneKind hud) {
    return hud == SceneKind::Unknown || hud == SceneKind::Story;
}

class StoryTracker {
    Clock::time_point bracketUntil{}, retryAfter{}, bodyRetryAt{}, guideCheck{};
    GuideLayout guideStrip=GuideLayout::None;
    bool storyPending=false, centerPending=false, lowerEmpty=false;
    uint64_t centerGeneration{};
    Clock::time_point firstDirty{}, lastGrowth{}, stable{}, centerStable{};
    Signature story{};
public:
    void clearGuides(){
        guideCheck={};
        guideStrip=GuideLayout::None;
        guides.clear();
    }
    void leaveDialogue(Clock::time_point now,bool filmEnded=false){
        if(filmEnded && display.showingFilm)display.filmExitUntil=now+3s;
        cancelPending();
        clearGuides();
        display.commit({},now);
    }
    bool ready()const{return display.inStory() && !storyPending;}
    bool guidesPresent(const Frame& f,Rect view)const{
        return guides.empty() || guideLayout(f,view)==guideStrip;
    }
    void cancelPending(){
        storyPending=centerPending=lowerEmpty=false;
        retryAfter=bracketUntil=bodyRetryAt={};
        firstDirty=lastGrowth=stable=centerStable={};
    }
    StoryDisplay display;
    Blocks guides;
    bool pendingLower()const{return storyPending;}
    bool pendingCenter()const{return centerPending;}
    bool emptyLower()const{return lowerEmpty;}
    uint64_t centerVersion()const{return centerGeneration;}
    Clock::time_point stableSince()const{return stable;}
    const Signature& signature()const{return story;}
    // A stale joint read can still confirm the lower band was empty.
    // The independently observed center keeps its own deadline.
    void staleCenter(){storyPending=false;lowerEmpty=true;}
    void consumePass(NarrationScan pass){
        storyPending=false;
        if(pass==NarrationScan::Confirmed)centerPending=false;
    }
    bool holdIncomplete(const Blocks&,bool unmarked,Clock::time_point);
    void dirtyStory(Clock::time_point now){
        if(!storyPending){firstDirty=now;lastGrowth={};}
        storyPending=true;
        stable=now;
    }
    void retryTranslation(bool centered,Clock::time_point now);
    void acceptVerified(const Signature&,NarrationScan);
    struct Observation { bool invalidated, emptyBar; };
    Observation observeFrame(const Frame&,Rect,const LayoutConfig&,Clock::time_point,bool force,
                             bool watchCenter,bool provisional,bool subtitleBar);
    Observation observeSignature(const Signature&,const LayoutConfig&,Clock::time_point,bool force,
                                 bool watchCenter,bool provisional,bool subtitleBar);
    bool confirmRead(const Blocks&,bool centered,NarrationScan,const Frame&,Rect,const LayoutConfig&,bool cinema,Clock::time_point);
    bool observeStory(const Signature&, Clock::time_point, bool force, bool watchCenter=true);
    std::optional<NarrationScan> storyPass(Clock::time_point, int debounce, bool diamond, bool subtitles = false) const;
    std::optional<NarrationScan> storyPass(const Frame&,Rect,const ScanPolicy&,bool cinema,Clock::time_point) const;
    bool acceptStoryRead(const Blocks&,bool centered,NarrationScan,Clock::time_point);
    Clock::time_point nextStoryWake(Clock::time_point captured, const ScanPolicy& layout) const;
    bool refreshGuides(const Frame&, Rect, bool enabled, Cache&, Clock::time_point,const TranslationKeys& keys={});
    bool retireLine(const Frame&,Clock::time_point);
    bool expireStoryLayout(bool film, bool cinema, Clock::time_point);
};
}
