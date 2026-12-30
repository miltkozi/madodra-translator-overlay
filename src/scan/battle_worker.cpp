#include "worker.h"

namespace md {
std::optional<Str> BattleHud::beginBatch(Server& server,Clock::time_point time)const{
    const auto failure=server.failure();
    if(!server.isConfiguredReady() || (failure.blocked(time) && !failure.waitingForInput()))return {};
    // Per-plate cooldowns and translated labels must not change the batch.
    // A second plate on the same screen cannot release the first one's gate.
    Blocks visible;
    for(auto plate:{&title,&ultimate,&action})
        if(plate->confirmed && !plate->label.ja.empty())visible.push_back(plate->label);
    auto batch=server.beginBatch(visible);
    if(server.failure().blocked(time))return {};
    return batch;
}
bool AppController::BattlePipeline::observeFrame(const Frame& frame){
    if(scan.combat.active && !scan.isBattle()){
        scan.combat={};
        scan.clear();
    }
    if(scan.isAutoUi() && scan.isBattle() && !scan.task.skipUi && (scan.combat.active || battleStrip(guideLayout(frame,scan.frameContext.view)))){
        if(!scan.combat.active){
            scan.clear();
            scan.combat.active=true;
        }
        scan.s.initialized=true;
        scan.s.anchors.screen=scan.frameContext.screen;
        return true;
    }
    return false;
}

void AppController::BattlePipeline::process(const Frame& frame){
    auto lookup=[&](const Str& text){
        auto label=scan.cache.get(scan.server.cacheKeys().ui+text);
        return label.empty()?glossaryLabel(text):label;
    };
    auto present=[&](const Frame& source,Blocks rows){
        if(scan.stop())return;
        if(!scan.combat.different(rows)){
            scan.refreshVisible(&source,Clock::now());
            return;
        }
        if(rows.empty()){
            scan.clear();
            scan.combat.shown.clear();
            return;
        }
        RefreshLayer staged;
        auto layer=scan.render(source,rows,scan.cfgNow.bgRefresh>0?&staged:nullptr,rows);
        if(!scan.publishLayer(std::move(layer),staged,true))return;
        scan.refreshLayer=std::move(staged);
        scan.s.anchors.showingUi=true;
        scan.combat.shown=std::move(rows);
    };
    // Remove occluded buttons before starting even a cropped inference.
    // Reacquire after OCR: the capture DIB is borrowed until the next grab.
    auto sample=[&](const Frame& source,Clock::time_point time){
        present(source,scan.combat.observe(source,scan.frameContext.view,time,{},lookup));
        bool scanned=false;
        auto read=[&](const Frame& src,Rect r){
            scanned=true;
            return scan.engine.battleCrop(src,r);
        };
        auto rows=scan.combat.observe(source,scan.frameContext.view,time,read,lookup);
        if(!scan.engine.notice.empty())scan.app.reportOcr(scan.engine,scan.seen);
        if(scan.stop())return false;
        if(!scanned){
            present(source,std::move(rows));
            return true;
        }
        auto fresh=scan.analysis.capture(scan.region);
        if(!fresh)return false;
        auto next=SceneRouter::anchors(*fresh,scan.frameContext.view);
        if(!scan.combat.validateScene(next,[&]{scan.clear();}))return false;
        present(*fresh,scan.combat.observe(*fresh,scan.frameContext.view,Clock::now(),{},lookup));
        return true;
    };
    if(!sample(frame,scan.frameContext.now) || scan.stop())return;
    // Confirm uncached text twice. While a provider works, keep servicing
    // the other independent bands on the worker's normal capture clock.
    for(auto plate:{&scan.combat.title,&scan.combat.ultimate,&scan.combat.action}){
        if(!plate->confirmed || !plate->label.ko.empty() || plate->label.ja.empty() ||
           Clock::now()<plate->next)continue;
        Blocks request{plate->label};
        auto batch=scan.combat.beginBatch(scan.server,Clock::now());
        if(!batch)return;
        auto last=Clock::now();
        bool invalid=false;
        auto stopped=[&]{return scan.stop() || invalid || !plate->confirmed || plate->label.ja!=request.front().ja;};
        auto validate=[&]{
            auto fresh=scan.analysis.capture(scan.region);
            last=Clock::now();
            if(!fresh)return false;
            auto next=SceneRouter::anchors(*fresh,scan.frameContext.view);
            return scan.combat.validateScene(next,[&]{scan.clear();}) && sample(*fresh,last);
        };
        auto observe=[&]{if(ms(last)>=scan.pollMs())invalid=!validate();};
        PendingWrites staged;
        auto result=translateUi(request,scan.cache,[&](const Str& text,const Cancel& cancel){
            return scan.server.translate(text,{},cancel,true,*batch);
        },stopped,{},1,true,scan.server.cacheKeys(),{&scan.translations,observe},&staged);
        if(!stopped()){
            if(result)scan.commitBattle(*plate,request.front(),staged,validate);
            else plate->next=Clock::now()+1s;
        }
        return;
    }
}

}
