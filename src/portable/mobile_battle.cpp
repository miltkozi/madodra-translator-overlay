#include "mobile_internal.h"

namespace md::mobile_detail {
void BattleState::detect(const Frame& frame,Rect uiView,bool automatic,SceneKind& detected,
                         bool& provisional,Rect& battleView){
    const auto storyView=frame.view();
    // Full-screen controls can cover a letterboxed battle. Check the
    // outer UI before accepting combat anchors from either viewport.
    auto front=foreground(frame,uiView,false);
    if(front.bounds.w || front.close || touchMenu(frame,uiView) || pairedModal(frame,uiView)){
        detected=SceneKind::MenuPopup;provisional=false;
    }else if(automatic && BattleViews(uiView,frame.w).wide && battlePresence(frame,uiView)){
        battleView=uiView;
        detected=battleSurface(frame,uiView)==BattleSurface::Ordinary?
            SceneKind::BattleCommand:SceneKind::BattleAction;
        provisional=false;
    }else if(uiView.h>storyView.h && detected!=SceneKind::BattleCommand && detected!=SceneKind::BattleAction){
        auto full=SceneRouter::anchors(frame,uiView);
        if(full==SceneKind::BattleCommand || full==SceneKind::BattleAction){
            detected=full;
            provisional=false;
            battleView=uiView;
        }
    }
}

std::optional<BattleJob> BattleState::observe(const Observation& o,const std::function<bool(Rect)>& eligible){
    auto& decision=o.decision;
    view=o.frame.view();
    hud.active=true;
    hud.observeFrame(o.frame,view,o.now);
    if(o.job){
        auto& work=*o.job->get<BattleJob>();
        if(!hud.followCrop(work.crop)){
            decision.cancelledTicket=o.job->id;
            cancel(work);
        }
    }
    auto rows=hud.buildBlocks();
    decision.hudChanged=hud.different(rows);
    if(decision.hudChanged){
        hud.shown=rows;
        decision.hudBlocks=std::move(rows);
    }
    if(!o.available || (o.job && !decision.cancelledTicket))return {};
    auto crops=hud.planCrops(1,true,eligible);
    if(crops.empty())return {};
    decision.battleCrop=crops.front();
    BattleJob work;
    work.crop=crops.front();
    work.originalCrop=work.crop.region;
    return work;
}

static Str battleLabel(Cache& cache,const Str& ja){
    auto ko=cache.get(TranslationKeys{}.ui+ja);
    return ko.empty()?glossaryLabel(ja):ko;
}

void BattleState::submitOcr(BattleJob& work,Job& j,const Frame& source,Detections boxes,
                            Translation tx,MobileBatch& batch){
    Blocks hits;
    for(auto& box:boxes){
        auto r=box.box;
        if(box.confidence<.52f || !inside(r,work.originalCrop))continue;
        repair(box.text,true);
        hits.push_back({BlockKind::Ui,r,std::move(box.text),{},{r}});
    }
    removeRuby(hits,RubyMode::EraseOnly,{},&source);
    normalizeGlossary(hits);
    if(hud.plate(work.crop.band)){
        work.plate=hud.readPlate(source,work.crop,std::move(hits),
            [&](const Str& ja){return battleLabel(tx.cache,ja);});
        if(work.plate->needsTranslation() && !work.plate->misses){
            j.rows={work.plate->label};
            work.labels.prepare(j.rows,tx,batch);
        }
    }else j.rows=std::move(hits);
}

void BattleState::stage(BattleJob& work,bool partial,Time now,MobileBatch& out){
    // A battle completion updates only the band it owns. The next
    // observation publishes the full, revalidated HUD atomically.
    if(partial && work.retryDelay){
        work.retryAt=*work.retryDelay?now+std::chrono::milliseconds(*work.retryDelay):Clock::time_point::max();
        out.nextDueMs=*work.retryDelay?*work.retryDelay:-1;
    }else if(partial)work.attempted=true; // Older clients only send the status.
    out.replace=false;
}

void BattleState::commit(BattleJob& work,Job& j,const Frame& source,Cache& cache){
    const auto& crop=work.crop;
    if(!hud.valid(crop))throw StaleCapture("Stale battle crop");
    auto next=hud;
    if(work.plate){
        auto p=*work.plate;
        if(!j.rows.empty())p.label.ko=j.rows.front().ko;
        const bool retry=p.needsTranslation() && !p.misses;
        next.commitPlate(crop,std::move(p));
        if(retry)next.retry(crop,work.attempted,work.retryAt);
    }else{
        // Tracking can run before or after stageOcr. Apply the net
        // displacement once, only after the last frame was validated.
        auto moveBox=[&](Rect& r){
            r.x+=crop.region.x-work.originalCrop.x;
            r.y+=crop.region.y-work.originalCrop.y;
        };
        auto rows=j.rows;
        for(auto& row:rows){
            moveBox(row.box);
            for(auto& line:row.lines)moveBox(line);
            for(auto& ruby:row.ruby)moveBox(ruby);
        }
        next.acceptOcr(source,crop,std::move(rows),[&](const Str& ja){return battleLabel(cache,ja);},work.originalCrop);
    }
    static_assert(std::is_nothrow_move_assignable_v<BattleHud>);
    hud=std::move(next);
}
}
