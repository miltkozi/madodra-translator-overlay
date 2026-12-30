#include "frame_observations.h"
#include "scan_state.h"
#include "madodra_text_rules.h"

namespace md {
bool ScanState::selectRoute(SceneKind scene, bool provisional, bool manual,const Frame* live,
                            Clock::time_point now,bool filmEnded) {
    auto next=routing.select(scene,provisional,manual,route,dialogue.display,live,now);
    return transitionTo(next,routing.enteredMovieGap?RouteChange::MovieGap:RouteChange::Classified,now,filmEnded);
}

bool ScanState::transitionTo(ScanRoute next,RouteChange reason,Clock::time_point now,bool filmEnded){
    // Failed publication can invalidate analysis while an older layer remains visible.
    if(reason==RouteChange::MovieGap){
        dialogue={};
        initialized=false;
    }
    // Flash guides and an OCR retry can outlive the route that produced them.
    if(next!=ScanRoute::Dialogue && (route==ScanRoute::Dialogue || dialogue.pendingLower() ||
       dialogue.pendingCenter() || dialogue.display.inStory() || !dialogue.guides.empty()))
        dialogue.leaveDialogue(now,filmEnded);
    if(next==route)return false;
    anchors.holdingMenu=false;
    retirePopups();
    if (route == ScanRoute::Skills) anchors.skills = {};
    anchors.command = CommandSelection::None;
    anchors.commandSettle={};
    route = next;
    if(reason==RouteChange::Modal){
        routing={};
        initialized=false;
        scheduler.automatic.request(now);
    }
    return true;
}

void ScanState::filterFadingNotice(Blocks& rows,Rect view,Clock::time_point now)const{
    // The notice body can outlive both its title and the decorative rails.
    // The actual Home navigation entry is below this band.
    if(route==ScanRoute::Full && !anchors.front.toast && !anchors.front.close){
        std::erase_if(rows,[&](const Block& b){
            return b.ja==textRules::homeEntry && inside(b.box,hud::fadingHome.pixels(view));
        });
    }
    if(now>=anchors.noticeFadeUntil || (route!=ScanRoute::Full && route!=ScanRoute::Map) || anchors.front.toast || anchors.front.bounds.w || anchors.front.close)return;
    // At half opacity the rails have vanished, but OCR can still read
    // a fragment of the outgoing notice as a regular menu label.
    auto center=hud::notice.pixels(view);
    std::erase_if(rows,[&](const Block& b){
        return inside(b.box,center) && textRules::containsAny(b.ja,textRules::fadingNotice);
    });
}

bool ScanState::observeUi(const Frame& frame, Rect view, const Frame::Hash& hash, Clock::time_point now,
                          bool panelChange, bool& skipUi) {
    anchors.changes={};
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
        scheduler.automatic.request(now,true);
    }
    // A dismissed overlay may start on a provisional Full frame. Seed both
    // bands there too, so classifier settling alone cannot undo dismissal.
    const bool ink=(route==ScanRoute::Skills || (skipUi && !anchors.skills.seeded)) &&
        anchors.skills.changed(frame,view,now,anchors.showingUi?&anchors.ui.snapshot():nullptr);
    bool pageChanged = false;
    bool menu = route == ScanRoute::Full && gachaMenu(frame, view);
    if (menu) {
        std::optional<BannerPage> page;
        const auto& next=FrameAnalysis::bannerFor(frame,view,page);
        // While displayed, the snapshot owns the persistent thumb baseline
        // and confirms one-bin movement on two consecutive observations.
        pageChanged=!anchors.banner || anchors.banner->contentChanged(next) ||
                    (!(anchors.showingUi && anchors.ui.snapshot().isBanner()) && abs(anchors.banner->scrollShift(next))>2);
        anchors.banner=next;
    } else if (anchors.banner) {
        pageChanged = true;
        anchors.banner.reset();
    }
    // Confirm an interior-only cut against the pre-change image, not the
    // previous tick. A static replacement then survives the second check.
    const UiMotion movement{anchors.screen,hash};
    bool interior = false;
    const bool visibleMenu = anchors.showingUi && route==ScanRoute::Full && !anchors.ui.snapshot().isBanner();
    if (initialized && route!=ScanRoute::Dialogue && !menu && (visibleMenu || (!anchors.showingUi && !battle && !anchors.panel.w))) {
        interior=movement.confirmInterior(anchors.interiorBefore);
    } else anchors.interiorBefore.reset();
    anchors.interiorRefresh = interior && visibleMenu;
    // Always sample the labels, even on ticks with a panel or ring event.
    if(initialized && anchors.showingUi)anchors.changes=anchors.ui.observe(frame,hash,UiPhase::displayed,battle,now);
    const bool labelsChanged=anchors.changes.stale;
    if(popup.pending() && !anchors.ui.hasArrival()){
        popup.cancel();
        scheduler.automatic.cancel();
    }
    anchors.holdingMenu=visibleMenu && anchors.ui.snapshot().tracksLabels() && (!labelsChanged || anchors.changes.popupAppeared) && !anchors.hudChanged && !panelChange &&
                !anchors.ui.snapshot().newModal(frame);
    bool motion = route!=ScanRoute::Dialogue && !anchors.showingUi && !menu && (!battle || skipUi) && !anchors.panel.w &&
                  movement.moved(route==ScanRoute::Full && !skipUi && scheduler.automatic.isPending());
    const bool visual = settled || anchors.hudChanged || (initialized && (labelsChanged || interior || motion || panelChange || tab || pageChanged));
    if (route == ScanRoute::Map && anchors.panel.w && panelChange) scheduler.automatic.request(now);
    if (anchors.hudChanged && route!=ScanRoute::Dialogue) scheduler.automatic.request(now,!(corridor && anchors.panel.w));
    if (menu && pageChanged) scheduler.automatic.request(now);
    if (ink || visual) skipUi = false;
    if (ink && route == ScanRoute::Skills) scheduler.automatic.request(now,true);
    return visual;
}

bool ScanState::discontinuity(const Frame& frame, const Frame::Hash& hash, bool switched, UiPhase phase,
                              const UiObserver* candidate,const UiChangeSet& request) const {
    if (switched) return true;
    const auto& snapshot=(candidate?*candidate:anchors.ui).snapshot();
    const auto& changes=candidate?request:anchors.changes;
    if (snapshot.changedHud(frame,phase)) return true;
    if((route==ScanRoute::Full || route==ScanRoute::Map) && anchors.hudChanged && !candidate)return true;
    if ((route == ScanRoute::Map || route == ScanRoute::Full) && snapshot.speakerChanged(frame)) return true;
    if (route==ScanRoute::Map && guideLayout(frame,frame.view())==GuideLayout::Corridor)return changes.replaced;
    if (snapshot.newModal(frame)) return true;
    if (route == ScanRoute::Full || route == ScanRoute::Commands) {
        if(changes.replaced)return true;
        if(changes.collectionMoved)return guideLayout(frame,frame.view())!=GuideLayout::Home;
        if(route==ScanRoute::Full && snapshot.tracksLabels() && !snapshot.isBanner() &&
           (candidate || anchors.holdingMenu || changes.popupAppeared || (!changes.changedLabels.empty() && !snapshot.detectedRows().empty())))return false;
        if (snapshot.isBanner()) return !gachaMenu(frame, frame.view());
    }
    // Flash effects behind a battle banner are not evidence that its text
    // disappeared. Actual white/black frames are handled by FlashGate.
    return route != ScanRoute::Skills && Frame::sceneCut(anchors.screen, hash, sceneCutPercent(phase));
}

std::optional<Blocks> ScanState::retireLabels(){
    if(!anchors.showingUi)return {};
    if(route==ScanRoute::Skills && anchors.skills.titleGone)return anchors.ui.retirePlate(*anchors.skills.titleGone);
    if(route==ScanRoute::Full && !anchors.ui.snapshot().isBanner()){
        auto kept=anchors.ui.retireChanged(anchors.changes);
        anchors.changes.changedLabels.clear();
        return kept;
    }
    return {};
}

bool ScanState::uiDue(Clock::time_point now) const {
    if(anchors.showingUi && anchors.ui.waitingForSpeech())return false;
    if(popup.pending())return scheduler.automatic.isPending() && now>=popup.deadline();
    if (route == ScanRoute::Skills) return scheduler.automatic.isPending() && now>=anchors.skills.next;
    if (anchors.banner && scheduler.automatic.reachedCap(now)) return true;
    if (anchors.banner && anchors.banner->loading()) return false;
    // Short map replies can disappear within 400 ms of the last glyph.
    // Bound moving dual-bubble scenery only. A long single speech panel
    // can still be typing its second row well after 600 ms.
    if (anchors.banner || (route == ScanRoute::Map && anchors.panel.w))
        return scheduler.automatic.isPending() && (scheduler.automatic.isUrgent() || scheduler.automatic.quietFor(now,anchors.banner ? 170ms : 165ms) ||
                                     (anchors.dualPanel && scheduler.automatic.reachedCap(now)));
    return scheduler.automatic.due(now);
}

// A popup and its rejection probes belong to one displayed snapshot.
void ScanState::retirePopups(){
    if(popupPending())scheduler.automatic.cancel();
    popup.cancel();
    anchors.ui.clearPopups();
    anchors.changes.popupAppeared=anchors.changes.hasArrival=false;
}

void ScanState::clearUi(){
    // Keep the independent manual deadline and any replacement refresh
    // already scheduled for the new scene.
    retirePopups();
    anchors.clear();
}

bool ScanState::scheduleRefresh(Clock::time_point now, bool interrupted, bool retryNow) {
    if(interrupted || !anchors.showingUi)retirePopups();
    if(anchors.showingUi && route==ScanRoute::Full && !interrupted && anchors.changes.popupAppeared){
        popup.schedule(now);
        scheduler.automatic.schedulePopupPending();
        return false;
    }
    // The old snapshot stays stale until replacement. Do not restart the
    // settle timer on every poll or a visible menu can starve its own refresh.
    const bool corridor=route==ScanRoute::Map && anchors.lastStrip==GuideLayout::Corridor;
    const bool commandChange=route==ScanRoute::Commands && (!anchors.showingUi || interrupted || anchors.changes.selectionChanged);
    bool immediate=!(corridor && anchors.panel.w) &&
        (retryNow || anchors.hudChanged || corridor || commandChange ||
         (anchors.showingUi && (anchors.changes.collectionMoved || anchors.changes.bodyArrived || anchors.changes.speechReady)));
    if (interrupted || (anchors.showingUi && anchors.changes.partyChanged)) scheduler.automatic.resetCooldown();
    if (interrupted || immediate || !scheduler.automatic.isPending() || (!anchors.showingUi && !scheduler.automatic.isUrgent() && !anchors.banner))
        scheduler.automatic.request(now, immediate);
    return anchors.showingUi && interrupted;
}

bool ScanState::popupMiss(Clock::time_point now,const ScanTicket& request){
    anchors.changes.popupAppeared=false;
    anchors.changes.hasArrival=popup.miss(now,anchors.ui,request);
    if(anchors.changes.hasArrival)scheduler.automatic.schedulePopupPending();
    else scheduler.automatic.cancel();
    return scheduler.automatic.isPending();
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
    if(frame && !popup.retrying() && anchors.ui.snapshot().withdrawn(rows,*frame)){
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
        scheduler.automatic.cancel();
        clearUi();
        anchors.skills.banner = {};
        anchors.skills.ultimate = {};
        return true;
    }
    scheduler.automatic.scheduleEmptyFollowUp(now);
    if (anchors.showingUi && route != ScanRoute::Skills && !anchors.holdingMenu) {
        clearUi();
        return true;
    }
    return false;
}


}
