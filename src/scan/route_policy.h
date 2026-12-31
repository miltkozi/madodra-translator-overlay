#pragma once
#include "story_tracker.h"

namespace md {
// A gap keeps the route, never the old subtitle or permission to issue OCR.
struct RoutePolicy {
    Clock::time_point movieUntil{};
    bool movieGap=false, enteredMovieGap=false, subtitleBar=false;

    ScanRoute select(SceneKind scene,bool provisional,bool manual,ScanRoute previous,
                     const StoryDisplay& display,const Frame* live,Clock::time_point now,
                     bool activeDialogueJob=false){
        auto next=routeFor(scene,manual);
        const bool previousGap=movieGap;
        movieGap=enteredMovieGap=subtitleBar=false;
        if(!manual && live){
            const auto v=live->view();
            auto profile=inputProfile(*live);
            subtitleBar=profile.movie && scene==SceneKind::Story &&
                ((profile.touch && mobileSubtitlePill(*live,v,profile.keyboard).w) ||
                 letterboxMovie(*live,v,profile.hybridMask));
            if(subtitleBar)movieUntil=now+1350ms;
            else if(now<movieUntil && (provisional || scene==SceneKind::Transition || scene==SceneKind::Story) &&
                    guideLayout(*live,v)==GuideLayout::None && !live->hasAdvanceDiamond(v,live->cinema(v,profile.keyboard)) &&
                    !touchStory(*live,v,profile.keyboard)){
                movieGap=true;
                enteredMovieGap=!previousGap;
                return ScanRoute::Dialogue;
            }else movieUntil={};
        }else movieUntil={};

        // Revalidate uncertain exits with the ordinary two-empty-read rule.
        if(!manual && provisional && scene==SceneKind::MenuPopup && (display.inStory() || activeDialogueJob))
            return ScanRoute::Dialogue;
        if(!manual && live && (provisional || inputProfile(*live).keyboard) && previous==ScanRoute::Dialogue && next==ScanRoute::Full && display.centered){
            const auto v=live->view();
            if(storyKeys(*live,v) && !foreground(*live,v).close && !display.replaced(*live))
                return ScanRoute::Dialogue;
        }
        return next;
    }
};
}
