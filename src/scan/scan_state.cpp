#include "frame_observations.h"
#include "scan_state.h"
#include "core/log.h"
#include "refresh_layer.h"

namespace md {
std::shared_ptr<const Frame> ScanState::refreshFrame(RefreshLayer& layer,const Frame& frame,bool storyMode,
                                              Clock::time_point now,Clock::time_point deadline)const{
    // A rejected frame still costs a capture. Throttle it before the next
    // cancellation callback, without claiming that pixels were published.
    if(!layer.beginAttempt(now) || !backgroundReady(storyMode))return {};
    if(deadline!=Clock::time_point::max() && Clock::now()+refreshBudget>=deadline)return {};
    auto view=viewport(frame.w,frame.h);
    if(transition(frame,view) && !flash.paused)return {};
    if(anchors.showingUi){
        auto plate=route==ScanRoute::Skills?anchors.skills.activePlate(frame,view,now):Rect{};
        if(!anchors.ui.canRepaint(frame,plate))return {};
    }else if(!dialogue.guidesPresent(frame,view) ||
             (storyMode && dialogue.display.inStory() && dialogue.display.replaced(frame)))return {};
    if(refreshBackground(layer,frame,now,deadline))return layer.snapshot();
    return {};
}

bool ScanState::selectRoute(SceneKind scene, bool provisional, bool manual,const Frame* live) {
    auto next = routeFor(scene, manual);
    // Uncertain CNN frames are not evidence of a story exit. Revalidate
    // through the same two-empty-read path as ordinary story changes.
    if (provisional && !manual && dialogue.display.inStory() && scene == SceneKind::MenuPopup) next = ScanRoute::Dialogue;
    if(live && !manual && route==ScanRoute::Dialogue && next==ScanRoute::Full && dialogue.display.centered){
        auto v=viewport(live->w,live->h);
        if(storyKeys(*live,v) && !foreground(*live,v).close && !dialogue.display.replaced(*live))
            next=ScanRoute::Dialogue;
    }
    if (next == route) return false;
    if(route==ScanRoute::Dialogue){dialogue.leaveDialogue();}
    anchors.holdingMenu=false;
    retirePopups();
    if (route == ScanRoute::Skills) anchors.skills = {};
    anchors.command = CommandSelection::None;
    anchors.commandSettle={};
    route = next;
    return true;
}

void ScanState::filterFadingNotice(Blocks& rows,Rect view,Clock::time_point now)const{
    // The notice body can outlive both its title and the decorative rails.
    // The actual Home navigation entry is below this band.
    if(route==ScanRoute::Full && !anchors.front.toast && !anchors.front.close){
        std::erase_if(rows,[&](const Block& b){
            return b.ja==L"光の間" && inside(b.box,hudBox(view,980,975,1650,1160));
        });
    }
    if(now>=anchors.noticeFadeUntil || (route!=ScanRoute::Full && route!=ScanRoute::Map) || anchors.front.toast || anchors.front.bounds.w || anchors.front.close)return;
    // At half opacity the rails have vanished, but OCR can still read
    // a fragment of the outgoing notice as a regular menu label.
    auto center=hudBox(view,634,869,3206,1231);
    std::erase_if(rows,[&](const Block& b){
        return inside(b.box,center) && (b.ja.contains(L"解放") || b.ja.contains(L"されました"));
    });
}

bool ScanState::observeUi(const Frame& frame, Rect view, const Frame::Hash& hash, Clock::time_point now,
                          bool panelChange, bool& skipUi) {
    const bool battle = route == ScanRoute::Skills || route == ScanRoute::Commands;
    std::optional<MapHud> scratch;
    const auto& nextMap=(route==ScanRoute::Map || route==ScanRoute::Full)?
        FrameAnalysis::mapFor(frame,view,scratch):scratch.emplace();
    auto nextFront=route==ScanRoute::Full?foreground(frame,view):Foreground{};
    // Esc resets the worker. The first capture is the dismissal baseline.
    auto strip=guideLayout(frame,view);
    const bool corridor=strip==GuideLayout::Corridor;
    anchors.hudChanged=(!skipUi || initialized) && (anchors.map.changed(nextMap) || anchors.front.changed(nextFront) ||
        ((corridor || anchors.lastStrip==GuideLayout::Corridor) && strip!=anchors.lastStrip));
    anchors.lastStrip=strip;
    if(anchors.front.toast && !nextFront.toast && anchors.front.reward==RewardPanel::None && anchors.front.bounds!=stoneBand.pixels(view))
        anchors.noticeFadeUntil=now+500ms;
    if(nextFront.toast || (route!=ScanRoute::Full && route!=ScanRoute::Map))anchors.noticeFadeUntil={};
    anchors.front=nextFront;
    anchors.map=nextMap;
    // A moving portal is not a new command. During dismissal the map
    // signature owns rearming, including a change to the corridor strip.
    if(skipUi && route==ScanRoute::Map && corridor && !anchors.hudChanged && !panelChange){
        anchors.interiorBefore.reset();
        anchors.interiorRefresh=false;
        return false;
    }
    // Keep the last unambiguous ring through animation gaps and empty OCR reads.
    bool tab = false;
    if (route == ScanRoute::Commands) {
        auto next = commandSelection(frame, view);
        if (next != CommandSelection::None) {
            bool entered = anchors.command == CommandSelection::None;
            tab = !entered && next != anchors.command;
            anchors.command = next;
            // The underline swaps before the two buttons finish resizing, and
            // entering Commands also expands the selected ring. Keep the
            // immediate scan, then sample the settled captions once.
            if((tab || entered) && !skipUi)anchors.commandSettle=now+100ms;
        }
    }
    bool settled=anchors.commandSettle!=Clock::time_point{} && now>=anchors.commandSettle;
    if(settled){
        anchors.commandSettle={};
        scheduler.automatic.changed(now,true);
    }
    // A dismissed overlay may start on a provisional Full frame. Seed both
    // bands there too, so classifier settling alone cannot undo dismissal.
    const bool ink=(route==ScanRoute::Skills || (skipUi && !anchors.skills.seeded)) &&
        anchors.skills.changed(frame,view,now,anchors.showingUi?&anchors.ui:nullptr);
    bool pageChanged = false;
    bool menu = route == ScanRoute::Full && gachaMenu(frame, view);
    if (menu) {
        std::optional<BannerPage> page;
        const auto& next=FrameAnalysis::bannerFor(frame,view,page);
        // While displayed, the snapshot owns the persistent thumb baseline
        // and confirms one-bin movement on two consecutive observations.
        pageChanged=!anchors.banner || anchors.banner->contentChanged(next) ||
                    (!(anchors.showingUi && anchors.ui.isBanner()) && abs(anchors.banner->scrollShift(next))>2);
        anchors.banner=next;
    } else if (anchors.banner) {
        pageChanged = true;
        anchors.banner.reset();
    }
    // Confirm an interior-only cut against the pre-change image, not the
    // previous tick. A static replacement then survives the second check.
    bool interior = false;
    const bool visibleMenu = anchors.showingUi && route==ScanRoute::Full && !anchors.ui.isBanner();
    if (initialized && route!=ScanRoute::Dialogue && !menu && (visibleMenu || (!anchors.showingUi && !battle && !anchors.panel.w))) {
        if (anchors.interiorBefore) {
            interior = Frame::interiorChanged(*anchors.interiorBefore, hash);
            anchors.interiorBefore.reset();
        } else if (Frame::interiorChanged(anchors.screen, hash)) {
            anchors.interiorBefore = anchors.screen;
        }
    } else anchors.interiorBefore.reset();
    anchors.interiorRefresh = interior && visibleMenu;
    // Always sample the labels, even on ticks with a panel or ring event.
    bool labelsChanged = initialized && anchors.showingUi && anchors.ui.stale(frame,hash,UiPhase::displayed,battle,now);
    if(popup.pending() && !anchors.ui.hasArrival()){
        popup.cancel();
        scheduler.automatic.pending=false;
    }
    anchors.holdingMenu=visibleMenu && anchors.ui.tracksLabels() && (!labelsChanged || anchors.ui.popupAppeared) && !anchors.hudChanged && !panelChange &&
                !anchors.ui.newModal(frame);
    bool motion = route!=ScanRoute::Dialogue && !anchors.showingUi && !menu && (!battle || skipUi) && !anchors.panel.w && Frame::changed(anchors.screen, hash, false);
    const bool visual = settled || anchors.hudChanged || (initialized && (labelsChanged || interior || motion || panelChange || tab || pageChanged));
    if (route == ScanRoute::Map && anchors.panel.w && panelChange) scheduler.automatic.changed(now);
    if (anchors.hudChanged && route!=ScanRoute::Dialogue) scheduler.automatic.changed(now,!(corridor && anchors.panel.w));
    if (menu && pageChanged) scheduler.automatic.changed(now);
    if (ink || visual) skipUi = false;
    if (ink && route == ScanRoute::Skills) scheduler.automatic.changed(now,true);
    return visual;
}

bool ScanState::discontinuity(const Frame& frame, const Frame::Hash& hash, bool switched, UiPhase phase,
                              const UiSnapshot* candidate) const {
    if (switched) return true;
    const auto& snapshot = candidate ? *candidate : anchors.ui;
    if (snapshot.changedHud(frame,phase)) return true;
    if((route==ScanRoute::Full || route==ScanRoute::Map) && anchors.hudChanged && !candidate)return true;
    if ((route == ScanRoute::Map || route == ScanRoute::Full) && snapshot.speakerChanged(frame)) return true;
    if (route==ScanRoute::Map && guideLayout(frame,viewport(frame.w,frame.h))==GuideLayout::Corridor)return snapshot.replaced;
    if (snapshot.newModal(frame)) return true;
    if (route == ScanRoute::Full || route == ScanRoute::Commands) {
        if(snapshot.replaced)return true;
        if(snapshot.collectionMoved)return guideLayout(frame,viewport(frame.w,frame.h))!=GuideLayout::Home;
        if(route==ScanRoute::Full && snapshot.tracksLabels() && !snapshot.isBanner() &&
           (candidate || anchors.holdingMenu || snapshot.popupAppeared || snapshot.canPrune()))return false;
        if (snapshot.isBanner()) return !gachaMenu(frame, viewport(frame.w, frame.h));
    }
    // Flash effects behind a battle banner are not evidence that its text
    // disappeared. Actual white/black frames are handled by FlashGate.
    return route != ScanRoute::Skills && Frame::sceneCut(anchors.screen, hash, sceneCutPercent(phase));
}

std::optional<Blocks> ScanState::retireLabels(){
    if(!anchors.showingUi)return {};
    if(route==ScanRoute::Skills && anchors.skills.titleGone)return anchors.ui.retirePlate(*anchors.skills.titleGone);
    if(route==ScanRoute::Full && !anchors.ui.isBanner())return anchors.ui.retireChanged();
    return {};
}

bool ScanState::uiDue(Clock::time_point now) const {
    if(popup.pending())return scheduler.automatic.pending && now>=popup.deadline();
    if (route == ScanRoute::Skills) return scheduler.automatic.pending && now>=anchors.skills.next;
    if (anchors.banner && scheduler.automatic.pending && now-scheduler.automatic.firstChange >= 600ms) return true;
    if (anchors.banner && anchors.banner->loading()) return false;
    // Short map replies can disappear within 400 ms of the last glyph.
    // Bound moving dual-bubble scenery only. A long single speech panel
    // can still be typing its second row well after 600 ms.
    if (anchors.banner || (route == ScanRoute::Map && anchors.panel.w))
        return scheduler.automatic.pending && (scheduler.automatic.urgent || now - scheduler.automatic.changedAt >= (anchors.banner ? 170ms : 165ms) ||
                                     (anchors.dualPanel && now - scheduler.automatic.firstChange >= 600ms));
    return scheduler.automatic.due(now);
}

// A popup and its rejection probes belong to one displayed snapshot.
void ScanState::retirePopups(){
    if(popupPending())scheduler.automatic.pending=false;
    popup.cancel();
    anchors.ui.clearPopups();
}

void ScanState::clearUi(){
    // Keep the independent manual deadline and any replacement refresh
    // already scheduled for the new scene.
    retirePopups();
    anchors.clear();
}

bool ScanState::scheduleRefresh(Clock::time_point now, bool interrupted, bool retryNow) {
    if(interrupted || !anchors.showingUi)retirePopups();
    if(anchors.showingUi && route==ScanRoute::Full && !interrupted && anchors.ui.popupAppeared){
        popup.schedule(now);
        scheduler.automatic.pending=true;
        return false;
    }
    // The old snapshot stays stale until replacement. Do not restart the
    // settle timer on every poll or a visible menu can starve its own refresh.
    const bool corridor=route==ScanRoute::Map && anchors.lastStrip==GuideLayout::Corridor;
    const bool commandChange=route==ScanRoute::Commands && (!anchors.showingUi || interrupted || anchors.ui.selectionChanged);
    bool immediate=!(corridor && anchors.panel.w) &&
        (retryNow || anchors.hudChanged || corridor || commandChange ||
         (anchors.showingUi && (anchors.ui.collectionMoved || anchors.ui.bodyArrived())));
    if (interrupted || (anchors.showingUi && anchors.ui.partyChanged)) scheduler.automatic.lastStarted = {};
    if (interrupted || immediate || !scheduler.automatic.pending || (!anchors.showingUi && !scheduler.automatic.urgent && !anchors.banner))
        scheduler.automatic.changed(now, immediate);
    return anchors.showingUi && interrupted;
}

bool ScanState::popupMiss(Clock::time_point now,const ScanTicket& request){
    scheduler.automatic.pending=popup.miss(now,anchors.ui,request);
    return scheduler.automatic.pending;
}

bool ScanState::deferPopup(const Blocks& rows,Clock::time_point now,const ScanTicket& request,const Frame* frame){
    if(request.trigger==ManualTrigger::Popup && request.retry!=popup.retrying())return true;
    // Passing OCR is provisional. Only a published translation completes
    // the replacement. OCR and translation misses share one retry budget.
    if(!popupPending() || !anchors.showingUi)return false;
    // Authorization belongs to the capture, not the OCR completion time.
    // An intervening ordinary read must leave the scheduled retry intact.
    if(request.trigger!=ManualTrigger::Popup || now<popup.deadline())return true;
    if(anchors.ui.rememberArrival(rows,frame,request.capturedThrough) || anchors.ui.remoteUpdate(rows))return false;
    // An outgoing panel has no incoming card inventory. Corroborate the
    // omission against the original glyphs before accepting a smaller UI.
    if(frame && !popup.retrying() && anchors.ui.withdrawn(rows,*frame)){
        retirePopups();
        anchors.holdingMenu=false;
        return false;
    }
    if(popupMiss(now,request) || !rows.empty())return true;
    anchors.holdingMenu=false;
    return false;
}

bool ScanState::clearAfterScan(bool empty, Clock::time_point now) {
    if (!empty) {
        anchors.skills.emptyOnce = false;
        return false;
    }
    if(route==ScanRoute::Skills)anchors.skills.absent();
    if (route == ScanRoute::Skills && anchors.showingUi && std::exchange(anchors.skills.emptyOnce, true)) {
        scheduler.automatic.pending = false;
        clearUi();
        anchors.skills.banner = {};
        anchors.skills.ultimate = {};
        return true;
    }
    scheduler.automatic.empty(now);
    if (anchors.showingUi && route != ScanRoute::Skills && !anchors.holdingMenu) {
        clearUi();
        return true;
    }
    return false;
}

bool ScanState::acceptStory(const Result<void>& result) const {
    // A cancelled WinHTTP wait can finish as either an error or a late success.
    if (flash.paused || route != ScanRoute::Dialogue) return false;
    if (!result) {
        diag::warn(L"translation",L"Story translation failed, returning to scan retry");
        throw std::runtime_error(utf(result.error().message));
    }
    return true;
}
}
