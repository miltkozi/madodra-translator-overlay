#pragma once
#include "story_tracker.h"
#include "scan_scheduler.h"
#include "ui_anchor_observer.h"

namespace md {
class RefreshLayer;

struct FlashGate {
    bool paused = false;

    template <class Clear> bool suppress(bool white, Clear clear) {
        if (white && !paused) clear();
        paused = white;
        return paused;
    }
};

class ScanState {
    friend struct UiAttempt;
    PopupLifecycle popup;
public:
    using ManualTrigger=md::ManualTrigger;
    ScanRoute route=ScanRoute::Full;
    bool initialized=false;
    FlashGate flash;
    StoryTracker dialogue;
    UiAnchorObserver anchors;
    ScanScheduler scheduler;

    bool rejectMixedMenu(const Blocks&,Rect,Clock::time_point);
    bool canScanUi(const Frame&,Rect,Clock::time_point) const;
    void filterFadingNotice(Blocks&,Rect,Clock::time_point) const;
    bool selectRoute(SceneKind, bool provisional, bool manual);
    bool observeUi(const Frame&, Rect, const Frame::Hash&, Clock::time_point, bool panelChange, bool& skipUi);
    bool scheduleRefresh(Clock::time_point, bool interrupted, bool retryNow = false);
    bool discontinuity(const Frame&, const Frame::Hash&, bool switched, UiPhase phase = UiPhase::displayed,
                       const UiSnapshot* candidate = nullptr) const;
    bool uiDue(Clock::time_point now) const;
    void clearUi();
    bool clearAfterScan(bool empty, Clock::time_point);
    template <class Clear> bool dismissForModal(SceneKind hud, Clock::time_point now, Clear clear) {
        if (route != ScanRoute::Dialogue || hud != SceneKind::MenuPopup) return false;
        dialogue.display.commit({}, now);
        dialogue.storyPending = false;
        route = ScanRoute::Full;
        initialized = false;
        scheduler.automatic.changed(now);
        clear();
        return true;
    }
    bool acceptStory(const Result<void>&) const;
    void retirePopups();
    bool popupMiss(Clock::time_point now);
    bool deferPopup(const Blocks& rows,Clock::time_point now,const ScanTicket& request,const Frame* frame){
        if(request.trigger==ManualTrigger::Popup && request.retry!=popup.retrying())return true;
        return deferPopup(rows,now,request.trigger,frame);
    }
    bool deferPopup(const Blocks&,Clock::time_point now,ManualTrigger,const Frame* frame=nullptr);

    bool popupPending() const {return popup.pending();}
    bool popupRetried() const {return popup.retrying();}
    Clock::time_point popupAt() const {return popup.deadline();}
    ManualTrigger manualTrigger(Clock::time_point now)const{
        return scheduler.select(now,popup,anchors.showingUi,anchors.ui);
    }
    bool manualDue(Clock::time_point now)const{return manualTrigger(now)!=ManualTrigger::None;}
    ManualTrigger beginManual(Clock::time_point now){
        auto trigger=manualTrigger(now);
        if(trigger==ManualTrigger::Ordinary)scheduler.consume();
        return trigger;
    }
    ScanTicket ticket(ManualTrigger trigger,bool manual)const{
        return {trigger,trigger==ManualTrigger::Popup && popup.retrying(),manual};
    }
    std::shared_ptr<const Frame> refreshFrame(RefreshLayer& layer,const Frame& frame,bool storyMode,
                                              Clock::time_point now,Clock::time_point deadline)const;

    bool backgroundReady(bool storyMode)const{
        return storyMode ? dialogue.ready() : anchors.showingUi && !scheduler.automatic.pending;
    }
    void reset(bool same = true) {
        dialogue.display.reset(same, Clock::now());
        auto ended = dialogue.display.storyEndedAt;
        *this = {};
        dialogue.display.storyEndedAt = ended;
    }
};

static_assert(!std::is_polymorphic_v<ScanState>);

// While a replacement is in flight, the visible layer still owns its baselines.
struct UiAttempt {
    const ScanTicket ticket;
    explicit UiAttempt(ScanTicket request={}) : ticket(request) {}
    UiSnapshot candidate;
    bool published = false;

    UiSnapshot& current(ScanState& state) { return published ? state.anchors.ui : candidate; }

    bool canPublish(const ScanState& state,const Blocks& found,const Blocks& translated)const{
        return !state.popupPending() || state.anchors.ui.coversArrival(found,&translated);
    }

    void commit(ScanState& state){commit(state,ticket.manual);}
    void commit(ScanState& state,bool manual) {
        if(manual)state.scheduler.consume();
        state.popup.cancel();
        if (!published) state.anchors.ui = std::move(candidate);
        published = state.anchors.showingUi = true;
    }

    bool finish(ScanState& state, const Blocks& found, Clock::time_point now) {
        if (published) state.anchors.ui.retainTranslated(found);
        else if(state.popupPending()){
            // A replacement can finish with only the old cached guides,
            // or without a render callback when every request failed.
            state.popupMiss(now);
            return true; // keep the previous presentation
        }else state.scheduler.automatic.empty(now);
        return published;
    }
};
}
