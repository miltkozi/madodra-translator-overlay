#include "scan_state.h"
#include "frame_observations.h"
#include "core/log.h"
#include "refresh_layer.h"

namespace md {
Result<Frame> FrameAnalysis::capture(Rect region){
    invalidate();
    auto frame=Frame::capture(region);
    if(frame)attach(*frame);
    return frame;
}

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
    if(refreshBackground(layer,frame,now,deadline,PaintAdmission::Validated))return layer.snapshot();
    return {};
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
