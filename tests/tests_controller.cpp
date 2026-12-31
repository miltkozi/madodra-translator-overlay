#include "scan_state.h"
#include "scan_samples.h"
#include "settings_window.h"
#include "overlay_window.h"
#include "tray_pill.h"
#include "tests.h"
#include "app_controller.h"
#include "ui_ocr.h"
#include "test_frames.h"
#include "worker.h"
#include "setup_downloader.h"
#include "window_painter.h"

namespace md {
namespace {
struct TooltipFixture {
    OwnedFrame blank{960,540},card;
    Blocks guides{{BlockKind::Ui,{800,514,72,20},L"次へ",L"다음"}};
    Block title{BlockKind::Ui,{41,78,94,24},L"所持数",{}};
    Block body{BlockKind::Ui,{41,115,94,24},L"説明文",{}};
    Block other{BlockKind::Ui,{802,82,96,22},L"装備中",{}};
    Clock::time_point start=Clock::time_point{}+10s;

    void draw(Rect area){
        for(int y=area.y;y<area.bottom();++y)for(int x=area.x;x<area.right();++x)
            if((x/7+y/6)%3==0)card.data[y*card.w+x]=0xfff4f4f4u;
    }

    TooltipFixture(ScanState& state,bool second=false){
        std::ranges::fill(blank.data,0xff333333u);
        card=blank;
        // Independent first and last tiles of the top row.
        draw({26,62,137,90});
        if(second)draw({791,62,137,90});
        state.initialized=state.anchors.showingUi=true;
        state.anchors.screen=blank.hash(blank.rect(),false);
        state.anchors.ui.begin(blank,state.anchors.screen,guides);
        state.anchors.ui.published(guides);
    }
};

enum class TooltipCase { Covered, Uncovered, Distant, Spanning, Adjacent, Dense, DenseAdjacent };
bool tooltipPublication(TooltipCase scenario){
    ScanState state;
    const bool covered=scenario!=TooltipCase::Uncovered;
    const bool dense=scenario==TooltipCase::Dense || scenario==TooltipCase::DenseAdjacent;
    const bool adjacent=scenario==TooltipCase::Adjacent || scenario==TooltipCase::DenseAdjacent;
    const bool second=scenario==TooltipCase::Distant || adjacent;
    const bool spanning=scenario==TooltipCase::Spanning || dense || adjacent;
    TooltipFixture fixture(state,scenario==TooltipCase::Distant);
    if(spanning){
        fixture.card=fixture.blank;
        fixture.title.box=dense?Rect{26,62,250,81}:Rect{85,78,160,37};
        fixture.draw(fixture.title.box);
        const auto left=popupDetail(fixture.card,{19,54,153,110});
        const auto right=popupDetail(fixture.card,{172,54,153,110});
        if(left.first!=(dense?124:32) || right.first!=(dense?78:28))return false;
        // Dense ink alone raises the left tile's mean by more than the
        // 38-level threshold while every uncovered sample stays unchanged.
        if(dense && left.second-popupDetail(fixture.blank,{19,54,153,110}).second!=41)return false;
        if(second){
            // A distinct untranslated row changes the very same right tile.
            fixture.other.box=dense?Rect{279,111,42,39}:Rect{251,117,68,39};
            fixture.draw(fixture.other.box);
            fixture.body.box={41,115,56,24};
        }
    }
    auto& ui=state.anchors.ui;
    const auto& card=fixture.card;
    auto hash=card.hash(card.rect(),false);
    auto rows=fixture.guides;
    if(covered){
        rows.push_back(fixture.title);
        rows.back().ko=L"보유 수";
    }
    UiAttempt scan(state.ticket(ManualTrigger::Ordinary,false));
    scan.candidate.begin(card,hash,rows,&ui);
    for(int pass=0;pass<2;++pass){
        if(!scan.canPublish(state,rows,rows) || scan.candidate.observe(card,hash,UiPhase::autoRequest).stale)return false;
        auto observed=ui.observe(card,hash,UiPhase::displayed);
        if(observed.popupAppeared!=(pass==1))return false;
    }
    if(!ui.hasArrival() || ui.arrivalGeneration()<=scan.ticket.capturedThrough || !scan.canPublish(state,rows,rows))return false;
    if(spanning && ui.arrivalGeneration()!=scan.ticket.capturedThrough+2)return false;
    scan.commit(state,rows,rows,card.rect(),fixture.start);
    if(!scan.finish(state,rows,fixture.start))return false;
    if(covered && !second){
        for(int i=0;i<3;++i)
            if(ui.observe(card,hash,UiPhase::displayed,false,fixture.start+i*100ms).popupAppeared)return false;
        return !ui.hasArrival() && !ui.hasRejectedCard() && !state.popupPending() && !state.uiDue(fixture.start+1s) &&
               state.manualTrigger(fixture.start+1s)==ManualTrigger::Ordinary;
    }
    auto missing=second?fixture.other:fixture.title;
    if(!ui.hasArrival() || !ui.coversArrival({missing}) || !state.uiDue(fixture.start+115ms))return false;
    if(covered && ui.coversArrival({fixture.body}))return false;
    auto ticket=state.ticket(ManualTrigger::Popup,false);
    return state.deferPopup(rows,fixture.start+115ms,ticket,&card) && state.popupRetried() &&
           !state.uiDue(fixture.start+284ms) && state.uiDue(fixture.start+285ms);
}
}

static_assert(!std::is_copy_assignable_v<ui::Paint> && !std::is_copy_assignable_v<ui::MemoryDC> &&
              !std::is_copy_assignable_v<ui::Selection> && !std::is_copy_assignable_v<ui::GdiObject> &&
              !std::is_copy_assignable_v<ui::SavedDC>);
struct WorkerTestAccess {
    using JobState=translation_detail::JobState;
    static void soloGuide(TestSuite& suite){
        const auto path=suite.dir/L"cutscene_solo_skip_2026-12-31.jpg";
        if(!suite.hasFixture(path))return;
        auto shown=OwnedFrame::load(path),hidden=shown.clone();
        auto view=shown.view();
        auto footer=hudBox(view,3340,2040,3840,2160);
        for(int y=footer.y;y<footer.bottom();++y)
            std::fill_n(hidden.data.data()+size_t(y)*hidden.w+footer.x,footer.w,0xff505050u);
        auto slot=hudBox(view,3575,2050,3810,2146);
        auto body=hudBox(view,1500,1680,2340,1770);
        Blocks rows{{BlockKind::Dialogue,body,L"同じ台詞",L"같은 대사",{body}}};
        AppController app;
        app.cfg.cache=(suite.scratch/L"solo-guide.json").wstring();
        AppController::Worker worker(app,app.cfg,true);
        worker.seen=app.generation;
        worker.region=shown.rect();
        worker.s.route=ScanRoute::Dialogue;
        worker.cfgNow.bgRefresh=0;
        auto& context=worker.frameContext;
        context.view=view;
        context.now=Clock::now();
        context.layout=storyLayout(worker.cfgNow,shown,view);
        auto& story=worker.s.dialogue;
        AppController::StoryPipeline pipeline{worker};
        auto painted=[&](Rect box){
            if(!app.reply || !app.reply->layer)return false;
            const auto& layer=*app.reply->layer;
            for(int y=box.y;y<box.bottom();++y)for(int x=box.x;x<box.right();++x)
                if(layer.data[size_t(y)*layer.w+x]>>24)return true;
            return false;
        };
        auto prime=[&]{
            story.display.publish(rows,false,false,context.now);
            story.display.rememberInk(shown,view);
            require(pipeline.publishStory(shown,rows) && painted(body) && painted(slot),"Visible solo guide and dialogue");
            app.reply.reset();
        };
        prime();
        suite.test(!pipeline.observePending(hidden,context.now+40ms) && story.guides.empty() &&
                   story.display.inStory() && painted(body) && !painted(slot),
                   L"Translation poll retires only the vanished solo guide");
        prime();
        suite.test(pipeline.publishStory(hidden,rows) && story.guides.empty() && painted(body) && !painted(slot),
                   L"Fast translation reply cannot republish a stale solo guide before the first poll");
        worker.cfgNow.bgRefresh=context.layout.bgRefresh=1;
        prime();
        const auto paintAt=Clock::now()+1s;
        require(worker.refreshLayer.due(paintAt),"Expected a scheduled background refresh");
        worker.refreshVisible(&hidden,paintAt);
        suite.test(story.guides.empty() && painted(body) && !painted(slot),
                   L"Paint-only recapture retires solo guide without waiting for translation");
        prime();
        auto held=worker.refreshLayer.snapshot();
        worker.refreshVisible(&hidden,Clock::now());
        suite.test(held && story.guides.empty() && painted(body) && !painted(slot) && held!=app.reply->layer,
                   L"Fresh capture retires the solo guide while the previous surface is leased");
        prime();
        story.display.setLayer(rows,true,false);
        suite.test(worker.classifyFrame(shown) && story.display.layer.empty() &&
                   story.guides.size()==1 && painted(slot) && !painted(body),
                   L"Film exit clears dialogue and immediately republishes the unchanged solo guide");
        prime();
        for(int x:{hud::key::battle,hud::key::speed,hud::key::pause}){
            const auto cap=hudBox(view,2*x,2060,2*(x+hud::key::width),2120);
            for(int y=cap.y;y<cap.bottom();++y)
                std::fill_n(hidden.data.data()+size_t(y)*hidden.w+cap.x,cap.w,0xffeeeeeeu);
        }
        suite.test(SceneRouter::anchors(hidden,view)==SceneKind::BattleAction &&
                   pipeline.observePending(hidden,Clock::now()) && story.guides.empty() &&
                   !story.display.inStory() && app.reply && !app.reply->layer,
                   L"Leaving the solo guide for combat cannot repaint dialogue over battle");
    }

    static void naturalExitDuringSwitch(TestSuite& suite){
        for(bool retry:{false,true}){
            AppController app;
            app.cfg.installed=InstalledServer{SetupBackend::Plamo3Fast,SetupModel::Eight};
            app.state.config=app.cfg;
            AppController::Worker worker(app,app.cfg,true);
            worker.probe=false;
            worker.task=app.state;
            worker.seen=app.generation;
            app.activeServer=SetupBackend::Plamo3Fast;
            app.online=true;
            worker.server.recordLaunch(app.cfg,[&]{
                // The user changes providers inside the worker's liveness
                // sample, before the natural exit can be published.
                app.cfg.provider=TranslateProvider::OpenAiCompat;
                app.cfg.externalEndpoint=L"http://127.0.0.1:18083";
                app.cfg.externalModel=L"after-exit";
                app.update({},false,false);
                if(retry)app.toggleServer();
                return JobState::stopped;
            });
            worker.serviceServer();
            bool retired=!app.hasManagedJob() && !app.busy() && !app.online && !worker.server.managedLaunchRecorded();
            worker.seen=app.generation;
            worker.task=app.state;
            worker.serviceServer();
            suite.test(retired && !app.busy() && app.online && !app.hasManagedJob() &&
                       worker.server.cacheKeys().ui.contains(L"after-exit"),
                       retry?L"Provider switch retires stop queued during natural exit":
                             L"Provider switch retires unknown job despite stale health generation");
        }
    }
    static void changingProviderWhileStopping(TestSuite& suite){
        AppController app;
        app.cfg.installed=InstalledServer{SetupBackend::Plamo3Fast,SetupModel::Two};
        app.state.config=app.cfg;
        AppController::Worker worker(app,app.cfg,true);
        worker.probe=false;
        worker.server.recordLaunch(app.cfg,[]{return JobState::running;});
        app.activeServer=SetupBackend::Plamo3Fast;
        int attempts=0;
        worker.stopLocal=[&]{
            if(++attempts<=5)throw std::runtime_error("busy");
            worker.server.shutdown();
        };
        app.cfg.provider=TranslateProvider::OpenAiCompat;
        app.cfg.externalEndpoint=L"http://127.0.0.1:18083";
        app.cfg.externalModel=L"changed";
        auto update=[&]{
            app.update({},false,false);
            worker.seen=app.generation;
            worker.task=app.state;
        };
        update();
        bool blocked=true;
        for(int i=0;i<5;++i){
            worker.nextHealth=Clock::now();
            worker.serviceServer();
            blocked&=worker.local.phase==LocalStartup::Phase::stopping && !app.online && !app.busy() &&
                     app.managedIssue==ManagedIssue::stopFailed && worker.server.managedLaunchRecorded() &&
                     worker.translationGeneration!=app.state.translationGeneration;
        }
        app.cfg.externalModel=L"latest";
        update();
        blocked&=app.managedIssue==ManagedIssue::stopFailed;
        app.toggleServer();
        blocked&=app.busy();
        worker.serviceServer();
        suite.test(blocked && attempts==6 && !worker.local.active() && !app.hasManagedJob() && app.online &&
                   worker.translationGeneration==app.state.translationGeneration &&
                   worker.server.cacheKeys().ui.contains(L"latest"),
                   L"Changing providers preserves stop retries until confirmed, then uses latest settings");
    }

    static void stopRecovery(TestSuite& suite){
        AppController app;
        app.cfg.installed=InstalledServer{SetupBackend::Plamo3Fast,SetupModel::Two};
        app.cfg.autoUi=true;
        app.state.config=app.cfg;
        AppController::Worker worker(app,app.cfg,true);
        worker.task=app.state;
        worker.probe=false;
        worker.seen=app.generation;
        auto state=JobState::running;
        worker.server.recordLaunch(app.cfg,[&]{return state;});
        worker.server.matchesListener=[]{return false;};
        worker.serviceServer();
        suite.test(worker.jobUnconfirmed && !app.online && app.managedIssue==ManagedIssue::unmatched &&
                   !attempt([&]{return worker.server.cacheKeys();}),L"Launcher alone cannot claim another listener's model");
        state=JobState::unknown;
        worker.serviceServer();
        app.toggleServer();
        suite.test(app.managedIssue==ManagedIssue::unknown && !app.activeServer.load() && app.busy() &&
                   app.pending.forSnapshot(worker.seen)==ServerIntent::Action::stop,L"Unknown job remains stoppable");
        int stops=0;
        worker.stopLocal=[&]{
            if(++stops==1)throw std::runtime_error("busy");
            if(stops==3)worker.server.shutdown();
        };
        worker.serviceServer();
        bool retained=app.managedIssue==ManagedIssue::stopFailed && !app.busy() &&
                      worker.local.phase==LocalStartup::Phase::stopping && !worker.connectionProbe.running();
        worker.nextHealth=Clock::now();
        worker.serviceServer();
        retained&=app.managedIssue==ManagedIssue::stopFailed && worker.jobUnconfirmed && stops==2;
        app.toggleServer();
        worker.serviceServer();
        suite.test(retained && !app.hasManagedJob() && !app.busy() && !worker.local.active() && stops==3,
                   L"Stop retries exceptions and incomplete exits independently of health until confirmed");
        auto now=Clock::now();
        worker.retryLabelsAt=now+2s;
        worker.pollLabelRetry(now);
        bool analyzing=worker.s.scheduler.retry<=now && !worker.s.scheduler.automatic.isPending();
        worker.pollLabelRetry(now+2s);
        suite.test(analyzing && worker.s.scheduler.automatic.isPending(),L"Label retry allows scene analysis before its deadline");
        worker.s.scheduler.automatic.cancel();
        worker.failedAutoUi=true;
        worker.onlineAgain();
        bool scheduled=worker.s.scheduler.automatic.isUrgent() && worker.s.scheduler.automatic.isPending();
        worker.s.scheduler.automatic.cancel();
        worker.onlineAgain();
        worker.failedAutoUi=true;worker.task.skipUi=true;worker.onlineAgain();
        worker.failedAutoUi=true;worker.task.skipUi=false;worker.task.manual=true;worker.onlineAgain();
        suite.test(scheduled && !worker.s.scheduler.automatic.isPending(),
                   L"Online recovery schedules one failed automatic UI and preserves dismissal and manual requests");
    }
    static void managedExit(TestSuite& suite){
        Server server(Config{});
        server.job.attach(CreateJobObjectW(nullptr,nullptr));
        // The unsignalled handle models an outstanding launcher even when
        // the job query already reports zero children.
        server.launcher.attach(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        require(server.job && server.launcher,"Job test fixture");
        server.runtimeLease=std::make_shared<setup::RuntimeLease>();
        Config installed;
        installed.installed=InstalledServer{SetupBackend::Plamo3Fast,SetupModel::Two};
        server.recordLaunch(installed,[&]{return server.queryJob(server.launcher.get(),nullptr);});
        suite.test(!server.ownsJob() && !server.activeBackend() && !server.refreshManagedChild() &&
                   server.managedLaunchRecorded() && !attempt([&]{return server.cacheKeys();}) &&
                   !attempt([]{setup::RuntimeLease conflict;}),
                   L"Failed job query retains the runtime lease without lending the managed identity");
        server.recordLaunch(installed,[&]{return server.queryJob(server.job.get(),server.launcher.get());});
        suite.test(!server.refreshManagedChild() && !server.ownsJob() && server.leaseRequired(),
                   L"An unsignalled launcher alone cannot confirm a managed service");
        auto stopped=attempt([&]{server.stopManaged(0ms);});
        suite.test(!stopped && server.job && server.launcher && !server.ownsJob() && server.leaseRequired() &&
                   !attempt([]{setup::RuntimeLease conflict;}),L"Stop timeout retains job handles and runtime lease");
        winrt::check_bool(SetEvent(server.launcher.get()));
        suite.test(!server.refreshManagedChild() && !server.job && !server.launcher &&
                   attempt([]{setup::RuntimeLease available;}),L"Only verified job and launcher exit releases the lease");
    }

    static void partialPopupCommit(TestSuite& suite,bool vanished){
        AppController app;
        app.cfg.cache=(suite.scratch/(vanished?L"vanished-tooltip.json":L"live-tooltip.json")).wstring();
        AppController::Worker worker(app,app.cfg,true);
        worker.seen=app.generation;
        auto& state=worker.s;
        TooltipFixture fixture(state);
        auto& ui=state.anchors.ui;
        auto hash=fixture.card.hash(fixture.card.rect(),false);
        for(int i=0;i<2;++i)state.anchors.changes=ui.observe(fixture.card,hash,UiPhase::displayed);
        state.scheduleRefresh(fixture.start,false);
        UiAttempt scan(state.ticket(ManualTrigger::Popup,false));
        Blocks rows=fixture.guides;
        rows.push_back(fixture.title);
        rows.push_back(fixture.body);
        require(state.uiDue(fixture.start+115ms) &&
                !state.deferPopup(rows,fixture.start+115ms,scan.ticket,&fixture.card),"Expected two-row popup");
        scan.candidate.begin(fixture.card,hash,rows,&ui);
        PendingWrites writes;
        bool withheld=false;
        auto result=translateUi(rows,worker.cache,[&](const Str& text,const Cancel&){
            if(text==fixture.body.ja)throw std::runtime_error("missing body");
            return Str(L"보유 수");
        },[]{return false;},[&](const Blocks& visible){
            withheld=!scan.canPublish(state,rows,visible);
        },1,true,{},{&worker.translations,{}},&writes);
        // No poll occurred between the reply and the skipped replacement.
        int captures=0;
        bool accepted=worker.commitUi(writes,[&]{
            ++captures;
            const auto& live=vanished?fixture.blank:fixture.card;
            return !scan.current(state).observe(live,live.hash(live.rect(),false),UiPhase::autoRequest).stale;
        });
        suite.test(!result && withheld && writes.size()==1 && captures==1 && accepted!=vanished &&
                   worker.cache.get(L"ui|所持数")== (vanished?L"":L"보유 수") && worker.cache.get(L"ui|説明文").empty(),
                   vanished?L"Vanished popup cannot cache a successful title when its sibling fails":
                            L"Freshly verified popup keeps the successful title for its retry");
    }

    static void generationCommit(TestSuite& suite){
        AppController app;
        app.cfg.cache=(suite.scratch/L"generation-commit.json").wstring();
        app.update({},false,false);
        AppController::Worker worker(app,app.cfg,true);
        worker.seen=app.generation;
        worker.history={{L"前",L"이전"}};
        const auto prior=worker.history;
        History proposed{{L"新",L"새"}};
        Blocks body{{BlockKind::Dialogue,{},L"新",L"새"}};
        PendingWrites story{{L"story|新",L"새"}},uiWrites;
        Blocks rows{{BlockKind::Ui,{},L"項目",{}},{BlockKind::Ui,{},L"失敗",{}}};
        auto partial=translateUi(rows,worker.cache,[](const Str& text,const Cancel&){
            if(text==L"失敗")throw std::runtime_error("missing");
            return Str(L"항목");
        },[]{return false;},{},1,true,{},{&worker.translations,{}},&uiWrites);
        suite.test(!partial && uiWrites.size()==1 && worker.cache.get(L"ui|項目").empty() && !worker.stop(),
                   L"Successful desktop UI siblings stay staged through the final cancellation check");
        // Simulate a same-window update after validation, before either commit.
        app.update({},false,true);
        suite.test(!worker.commitUi(uiWrites,[]{return true;}) && !worker.commitStory(story,body,{},std::move(proposed)) &&
                   worker.cache.get(L"ui|項目").empty() && worker.cache.get(L"story|新").empty() && worker.history==prior,
                   L"Same-window generation change rejects staged UI, story cache and history together");
        worker.seen=app.generation;
        suite.test(worker.commitUi(uiWrites,[]{return true;}) && worker.commitStory(story,body,{},std::move(proposed)) &&
                   worker.cache.get(L"ui|項目")==L"항목" && worker.cache.get(L"story|新")==L"새" &&
                   worker.history.size()==1 && worker.history.front().first==L"新",
                   L"Current generation accepts verified history and successful partial UI writes");
    }

    static void battleCommit(TestSuite& suite){
        AppController app;
        app.cfg.cache=(suite.scratch/L"battle-commit.json").wstring();
        AppController::Worker worker(app,app.cfg,true);
        worker.seen=app.generation;
        auto& plate=worker.combat.title;
        const Block source{BlockKind::Ui,{150,30,60,18},L"星の光",{}};
        auto confirm=[&]{plate.label=source;plate.confirmed=true;};
        confirm();
        Blocks rows{source};
        PendingWrites staged;
        auto result=translateUi(rows,worker.cache,[](const Str&,const Cancel&){return Str(L"별빛");},
                                []{return false;},{},1,true,{},{&worker.translations,{}},&staged);
        suite.test(plate.needsTranslation() && !worker.commitBattle(plate,source,{},[]{return true;}) &&
                   plate.needsTranslation(),L"An empty battle reply keeps the confirmed plate eligible");
        bool sampled=false;
        auto vanished=worker.commitBattle(plate,rows.front(),staged,[&]{
            sampled=true;
            plate={};
            return true;
        });
        suite.test(result && sampled && !vanished && staged.size()==1 && worker.cache.get(L"ui|星の光").empty(),
                   L"Immediate battle reply forces final observation and rejects a vanished plate");
        confirm();
        bool cleared=false;
        auto departed=worker.commitBattle(plate,rows.front(),staged,[&]{
            return worker.combat.validateScene(SceneKind::MenuPopup,[&]{cleared=true;});
        });
        suite.test(!departed && cleared && worker.cache.get(L"ui|星の光").empty(),
                   L"Final battle scene change clears the layer without caching the reply");
        confirm();
        auto obsolete=worker.commitBattle(plate,rows.front(),staged,[&]{app.update({},false,false);return true;});
        suite.test(!obsolete && plate.label.ko.empty() && worker.cache.get(L"ui|星の光").empty(),
                   L"Generation change during battle observation cannot commit the reply");
        worker.seen=app.generation;
        suite.test(worker.commitBattle(plate,rows.front(),staged,[]{return true;}) &&
                   !plate.needsTranslation() && plate.label.ko==L"별빛" && worker.cache.get(L"ui|星の光")==L"별빛",
                   L"Verified battle reply updates the plate and cache together");
    }

    static void apartmentRetry(TestSuite& suite){
        int attempts=0,requests=0;
        std::thread::id lane;
        TranslationExecutor pool;
        pool.initializeApartment=[&](std::optional<Apartment>& apartment){
            if(++attempts==1){
                lane=std::this_thread::get_id();
                throw winrt::hresult_error(E_FAIL);
            }
            require(lane==std::this_thread::get_id(),"Expected the same lane");
            apartment.emplace();
        };
        auto run=[&]{
            bool success=false;
            pool.run(1,1,TranslationExecutor::Policy::Story,[&](size_t,const Cancel&){
                ++requests;
                return Str(L"ok");
            },[]{return false;},{},[&](size_t,TranslationExecutor::Reply& reply){
                success=!reply.failure && reply.text==L"ok";
            });
            return success;
        };
        suite.test(!run() && run() && run() && attempts==2 && requests==2,
                   L"Single COM lane retries a transient initialization failure and reuses the successful apartment");
    }

    static void modelKeys(TestSuite& suite){
        Config config;
        config.installed=InstalledServer{SetupBackend::Plamo3Fast,SetupModel::Eight,false,true};
        Server server(config);
        const auto path=suite.scratch/L"managed-model.json";
        Cache cache(path);
        cache.set(L"ui|注文",L"기존");
        cache.set(L"story|注文",L"기존");
        suite.test(server.cacheKeys().ui==L"ui|" && server.cacheKeys().story==L"story|",
                   L"An installed model alone cannot identify an independent local server");
        bool running=true;
        auto launch=[&]{
            server.recordLaunch(config,[&]{return running?JobState::running:JobState::stopped;});
            auto installed=*config.installed;
            require(!attempt([&]{return server.cacheKeys();}),"Managed keys leaked before health");
            require(server.confirmModel({modelFilename(installed.model),
                    installed.draft?modelFilename(SetupModel::Small):Str{}}),"Managed health fixture");
        };
        launch();
        auto eight=server.cacheKeys();
        cache.set(eight.ui+L"注文",L"주문");
        cache.set(eight.story+L"注文",L"주문");
        config.installed=InstalledServer{SetupBackend::Plamo3Fast,SetupModel::Two};
        suite.test(server.cacheKeys().ui==eight.ui && server.cacheKeys().story==eight.story &&
                   eight.ui.starts_with(L"local|plamo3|") && eight.story.ends_with(L"|v1|story|"),
                   L"Saving a different model preserves the active launch namespace");
        launch();
        auto two=server.cacheKeys();
        suite.test(cache.get(two.ui+L"注文").empty() && cache.get(two.story+L"注文").empty(),
                   L"Managed model change cannot read another model or legacy rows");
        config.installed->model=SetupModel::Small;
        launch();
        const auto smallKeys=server.cacheKeys();
        config.installed->model=SetupModel::Eight;
        launch();
        auto noDraft=server.cacheKeys();
        config.installed->backend=SetupBackend::LlamaCppVulkan;
        launch();
        suite.test(two.ui!=smallKeys.ui && two.ui!=noDraft.ui && smallKeys.ui!=noDraft.ui &&
                   eight.ui!=noDraft.ui && noDraft.story!=server.cacheKeys().story,
                   L"Managed 8B, 2B and 0.8B namespaces distinguish draft mode and backend");
        const auto managed=server.cacheKeys();
        PendingWrites staged={{managed.ui+L"序章",L"서장"},{managed.story+L"始まり",L"시작"}};
        running=false;
        commitStoryWrites(cache,staged,{{BlockKind::Dialogue,{},L"始まり",L"시작"}},managed);
        suite.test(!attempt([&]{return server.cacheKeys();}) && !server.refreshManagedChild() &&
                   server.cacheKeys().ui==L"ui|" && cache.get(managed.ui+L"序章").empty() &&
                   cache.get(managed.story+L"始まり")==L"시작",
                   L"Child exit during validation drops the expired managed title and keeps its verified body");
        cache.set(server.cacheKeys().ui+L"交代",L"독립");
        suite.test(cache.get(managed.ui+L"交代").empty() && cache.get(L"ui|交代")==L"독립" &&
                   server.cacheKeys().story==L"story|",L"Replacement server loses managed keys before the next probe");
        server.shutdown();
        cache.shutdown();
        Cache saved(path);
        suite.test(saved.get(server.cacheKeys().ui+L"注文")==L"기존" && saved.get(L"story|注文")==L"기존" &&
                   saved.get(eight.story+L"注文")==L"주문",L"Unmanaged local cache keys survive a managed launch");
    }

    static void speedGeneration(TestSuite& suite){
        AppController app;
        const auto original=app.state.translationGeneration;
        app.update({},false,true);
        app.setSpeed(original,37);
        bool retained=app.speed==37;
        app.cfg.provider=TranslateProvider::RemotePlamo;
        app.update({},false,false);
        app.setSpeed(original,93);
        bool rejected=app.speed==0;
        app.setSpeed(app.state.translationGeneration,26);
        suite.test(retained && rejected && app.speed==26,
                   L"Speed survives focus changes and rejects late readings from the previous provider");
    }

    static void healthState(TestSuite& suite,TranslateProvider provider){
        AppController app;
        app.cfg.provider=provider;
        app.cfg.externalEndpoint=L"http://127.0.0.1:18083";
        app.cfg.cache=(suite.scratch/L"health-worker.json").wstring();
        app.state.config=app.cfg;
        AppController::Worker worker(app,app.cfg,true);
        worker.probe=false;
        worker.task=app.state;
        worker.task.manual=true;
        worker.seen=app.generation;
        worker.s.initialized=worker.s.anchors.showingUi=true;
        app.online=true;
        auto fail=[&]{
            worker.connectionProbe.dispatch(provider,1,0,{},Clock::time_point::max(),[](Cancel,Clock::time_point){
                throw TranslationFailure(FailureKind::Input,"health");
            });
            auto deadline=Clock::now()+2s;
            while(!worker.connectionProbe.ready() && Clock::now()<deadline)Sleep(1);
            require(worker.connectionProbe.ready(),"Worker probe timed out");
        };
        fail();
        worker.serviceServer();
        suite.test(!app.online && !app.reply && worker.s.initialized && worker.s.anchors.showingUi &&
                   worker.nextHealth>Clock::now() && !worker.server.failure().blocked(Clock::now()),
                   L"Probe loss preserves manual display and schedules an independent retry");
        if(provider==TranslateProvider::RemotePlamo){
            fail();
            ++worker.remoteSuccess;
            worker.serviceServer();
            suite.test(app.online && worker.remoteOnline && !worker.connectionProbe.running() &&
                       !worker.server.failure().blocked(Clock::now()),L"Successful translation supersedes older failed poll");
        }
    }
    static void probes(TestSuite& suite){
        {
            AppController app;
            app.cfg.cache=(suite.scratch/L"job-recheck.json").wstring();
            app.cfg.ocrBackend=L"winrt";
            app.cfg.installed=InstalledServer{SetupBackend::Plamo3Fast,SetupModel::Two};
            app.state.config=app.cfg;
            AppController::Worker worker(app,app.cfg,true);
            worker.probe=false;
            auto state=JobState::unknown;
            worker.server.recordLaunch(app.cfg,[&]{return state;});
            CaptureCadence cadence;
            worker.iteration(cadence);
            bool deferred=worker.jobUnconfirmed && worker.engine.requested.empty() &&
                          !attempt([&]{return worker.server.cacheKeys();});
            state=JobState::running;
            worker.nextHealth=Clock::now()+5s;
            worker.serviceServer();
            deferred&=worker.jobUnconfirmed && !attempt([&]{return worker.server.cacheKeys();});
            auto reply=[&](SetupModel reported){
                worker.connectionProbe.connect=[reported](const Config&,Cancel,Clock::time_point){
                    return HealthModel{modelFilename(reported),{}};
                };
                worker.nextHealth=Clock::now();
                worker.serviceServer();
                auto deadline=Clock::now()+2s;
                while(!worker.connectionProbe.ready() && Clock::now()<deadline)Sleep(1);
                require(worker.connectionProbe.ready(),"Managed model probe timeout");
                worker.serviceServer();
            };
            reply(SetupModel::Eight);
            suite.test(deferred && !app.online && worker.jobUnconfirmed && !attempt([&]{return worker.server.cacheKeys();}),
                       L"Unknown to running blocks scanning until matching model health");
            reply(SetupModel::Two);
            suite.test(!worker.jobUnconfirmed && app.online && worker.server.cacheKeys().ui.starts_with(L"local|plamo3|"),
                       L"Matching model health resumes managed scans");
        }
        healthState(suite,TranslateProvider::Local);
        healthState(suite,TranslateProvider::RemotePlamo);
        using enum LocalStartup::Step;
        const auto start=Clock::now();
        LocalStartup startup;
        startup.phase=LocalStartup::Phase::preflight;
        suite.test(startup.result(true,false,start)==finish && startup.result(false,false,start)==launch,
                   L"Preflight launches only when no healthy server is running");
        startup.launched(start);
        suite.test(startup.result(false,true,start+59s)==retry && startup.result(true,true,start+59s)==finish &&
                   startup.result(false,true,start+60s)==failed && startup.result(true,false,start+1s)==failed,
                   L"Incremental startup requires an owned job and enforces the 60 second deadline");

        winrt::handle entered(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        winrt::handle release(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        winrt::handle wake(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        AppController app;
        app.cfg.cache=(suite.scratch/L"probe-only.json").wstring();
        AppController::Worker worker(app,app.cfg,true);
        worker.probe=false;
        worker.seen=app.generation;
        auto& probe=worker.connectionProbe;
        auto before=Clock::now();
        Clock::time_point limit{};
        probe.dispatch(TranslateProvider::Local,1,0,[&]{SetEvent(wake.get());},Clock::time_point::max(),
            [&](Cancel,Clock::time_point deadline){
                limit=deadline;
                SetEvent(entered.get());
                WaitForSingleObject(release.get(),3000);
            });
        bool started=WaitForSingleObject(entered.get(),2000)==WAIT_OBJECT_0;
        worker.serviceServer();
        worker.serviceServer();
        bool pending=probe.running() && !probe.ready() && !worker.stop() && !app.online;
        SetEvent(release.get());
        bool woke=WaitForSingleObject(wake.get(),2000)==WAIT_OBJECT_0;
        auto oldLaunch=probe.take(1,1);
        suite.test(started && pending && woke && !oldLaunch && !probe.running() &&
                   limit>=before+2s && limit<=Clock::now()+2s,
                   L"Blocked local health leaves scanning available, wakes once and rejects an obsolete launch");
        ResetEvent(wake.get());
        probe.start(app.cfg,1,1,[&]{SetEvent(wake.get());},Clock::now());
        suite.test(WaitForSingleObject(wake.get(),2000)==WAIT_OBJECT_0 && !probe.take(2,1) && !probe.running(),
                   L"Local probe cannot publish across a translation generation");
        app.toggleServer();
        app.cfg.installed=InstalledServer{SetupBackend::Plamo3Fast,SetupModel::Two};
        app.update({},false,true);
        bool retained=app.busy() && app.state.translationGeneration==worker.translationGeneration;
        app.cfg.provider=TranslateProvider::RemotePlamo;
        app.update({},false,false);
        app.cfg.provider=TranslateProvider::Local;
        app.update({},false,false);
        suite.test(retained && !app.busy() && app.state.translationGeneration!=worker.translationGeneration,
                   L"Focus and installation edits preserve launch intent, switching away and back revokes it");
    }

    static void stalePublication(TestSuite& suite,TranslateProvider provider){
        AppController app;
        app.cfg.provider=provider;
        app.cfg.externalEndpoint=L"http://127.0.0.1:18083";
        app.cfg.cache=(suite.scratch/L"stale-probe.json").wstring();
        app.state.config=app.cfg;
        bool changed=false;
        winrt::handle completing(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        AppController::Worker worker(app,app.cfg,true);
        worker.probe=false;
        worker.task=app.state;
        worker.seen=app.generation;
        auto& probe=worker.connectionProbe;
        probe.dispatch(provider,1,0,[&]{
            SetEvent(completing.get());
            // take() consumes ready before joining this callback. Change the
            // live provider in that exact interval, leaving the worker snapshot intact.
            auto deadline=Clock::now()+3s;
            while(probe.ready() && Clock::now()<deadline)Sleep(1);
            if(probe.ready())return;
            app.cfg.provider=TranslateProvider::OpenAiCompat;
            app.update({},false,false);
            changed=true;
        },Clock::time_point::max(),[](Cancel,Clock::time_point){});
        require(WaitForSingleObject(completing.get(),2000)==WAIT_OBJECT_0,"No probe completion");
        worker.serviceServer();
        suite.test(!probe.running() && changed && !app.online && !worker.remoteOnline && !app.activeServer.load(),
                   provider==TranslateProvider::Local?L"Local join rejects a stale online result":
                                                      L"Remote join rejects a stale online result");
    }

    static void startupFlow(TestSuite& suite){
        AppController app;
        app.cfg.cache=(suite.scratch/L"startup-flow.json").wstring();
        app.cfg.installed=InstalledServer{SetupBackend::Plamo3Fast,SetupModel::Eight,false,true};
        app.state.config=app.cfg;
        bool running=false;
        int launches=0;
        std::atomic_int checks=0;
        winrt::handle entered(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        winrt::handle release(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        AppController::Worker worker(app,app.cfg,true);
        worker.probe=false;
        worker.task=app.state;
        worker.seen=app.generation;
        auto& probe=worker.connectionProbe;
        // Substitute only the OS process and HTTP call. Intent selection,
        // probe dispatch, waits, retries and status publication all run normally.
        worker.launchLocal=[&](const Config& config,Cancel cancelled){
            require(!cancelled(),"Unexpected cancellation");
            if(++launches==1)throw std::runtime_error("simulated launch failure");
            running=true;
            worker.server.recordLaunch(config,[&]{return running?JobState::running:JobState::stopped;});
        };
        probe.connect=[&](const Config&,Cancel,Clock::time_point){
            int check=++checks;
            if(check==3){
                SetEvent(entered.get());
                WaitForSingleObject(release.get(),3000);
            }
            if(check<=3)throw std::runtime_error("not ready");
            return HealthModel{modelFilename(SetupModel::Eight),modelFilename(SetupModel::Small)};
        };
        auto awaitProbe=[&]{
            std::unique_lock guard(app.lock);
            require(app.wake.wait_for(guard,3s,[&]{return probe.ready();}),"Startup probe timeout");
        };
        auto preflight=[&]{
            app.toggleServer();
            worker.serviceServer();
            awaitProbe();
            worker.serviceServer();
        };
        preflight();
        suite.test(launches==1 && checks==1 && !app.busy() && !app.online && !worker.local.active() &&
                   !app.activeServer.load() && app.message.contains(L"simulated launch failure"),
                   L"Failed launch after unhealthy preflight reports failure and completes the intent");
        preflight();
        require(WaitForSingleObject(entered.get(),2000)==WAIT_OBJECT_0,"Startup did not probe the child");
        CaptureCadence cadence;
        auto before=Clock::now();
        std::jthread focus([&]{
            Sleep(80);
            app.update({},false,true);
        });
        worker.iteration(cadence);
        bool slept=Clock::now()-before>=50ms;
        focus.join();
        bool retained=app.busy() && !app.online && worker.local.active() &&
                      worker.seen!=app.generation && checks==3 && launches==2;
        SetEvent(release.get());
        awaitProbe();
        before=Clock::now();
        worker.iteration(cadence);
        suite.test(slept && retained && Clock::now()-before>=75ms && worker.seen==app.generation &&
                   app.busy() && !probe.running() && checks==3,
                   L"Startup sleeps through pending intent, tolerates focus change and waits before retry");
        worker.serviceServer();
        awaitProbe();
        worker.serviceServer();
        suite.test(!app.busy() && app.online && app.activeServer.load()==SetupBackend::Plamo3Fast &&
                   !worker.local.active() && launches==2 && checks==4 && worker.server.cacheKeys().ui!=L"ui|",
                   L"Successful retry publishes the owned server once");
        worker.nextHealth=Clock::now();
        worker.serviceServer();
        awaitProbe();
        worker.history.emplace_back(L"文脈",L"맥락");
        worker.s.initialized=true;
        int samples=0;
        worker.server.childState=[&]{return ++samples==1?JobState::running:JobState::stopped;};
        worker.serviceServer();
        bool consistent=samples==1 && app.activeServer.load() && !worker.history.empty() && worker.s.initialized;
        worker.serviceServer();
        bool retired=!app.activeServer.load() && !app.online && !worker.server.launchedKeys;
        suite.test(consistent && samples==2 && retired && worker.history.empty() && !worker.s.initialized,
                   L"One ownership snapshot retires backend, scan state and dialogue history together");
        awaitProbe();
        worker.serviceServer();
        suite.test(retired && app.online && !app.activeServer.load() && checks==6 &&
                   worker.server.cacheKeys().ui==L"ui|",L"Child exit forces immediate unowned health and key refresh");
        worker.finishServices();
    }

    static void terminalClear(TestSuite& suite){
        AppController app;
        auto file=suite.scratch/L"terminal-clear.json";
        saveFile(file,LR"([["ui|old","previous"]])");
        app.cfg.cache=file.wstring();
        AppController::Worker worker(app,app.cfg,false);
        app.acceptingClears=true;
        app.startup=AppController::Startup::ready;
        app.clearCache();
        worker.finishServices();
        // The controller's outer catch has not yet marked startup failed.
        app.clearCache();
        suite.test(!app.closing && !app.clearRequested && !app.acceptingClears && readFile(file)==L"[]",
                   L"Terminal worker drains admitted clears and closes admission before the controller catch");
    }

    static void providerInitialization(TestSuite& suite){
        AppController app;
        app.cfg.cache=(suite.scratch/L"init-worker.json").wstring();
        app.cfg.provider=TranslateProvider::OpenAiCompat;
        app.cfg.externalEndpoint=L"https://example.com";
        app.cfg.externalModel=L"offline-test";
        app.state.config=app.cfg;
        AppController::Worker worker(app,app.cfg,true);
        worker.probe=false;
        worker.task=app.state;
        worker.seen=app.generation;
        worker.serviceServer();
        suite.test(!app.online && app.message.contains(L"API 키") && worker.server.failure().suspended(),
                   L"Stored missing credential produces a visible settings warning");
        app.cfg.externalEndpoint=L"http://127.0.0.1:18083";
        app.update({},false,false);
        worker.task=app.state;
        worker.seen=app.generation;
        worker.serviceServer();
        suite.test(app.online && worker.server.isConfiguredReady(),L"Corrected settings clear provider suspension");
        worker.server.disconnect();
        worker.server.gate.failed(TranslationFailure(FailureKind::Transient,"WinHTTP"),Clock::now()-3s);
        worker.serviceServer();
        suite.test(app.online && worker.server.isConfiguredReady() &&
                   worker.server.failure().kind==FailureKind::None,L"Transient initialization retries after backoff");
    }
    static void pendingSkip(TestSuite& suite){
        // Keep captured PC Skip controls and reproduce the opening
        // player's shallower gutters and visible picture seams.
        const auto source=root/L"refs/jp/스크린샷 2026-12-26 220357.png";
        if(!suite.hasFixture(source))return;
        auto opening=OwnedFrame::load(source);
        auto v=opening.view();
        for(int y=0;y<v.h;++y){
            const int row=y*1080/v.h;
            if(row>=1020 && row<1064)continue;
            auto first=opening.data.begin()+size_t(v.y+y)*opening.w+v.x;
            if(row<140 || row>=940)std::fill_n(first,v.w,0xff000000u);
            else if(row<180 || row>890)std::fill_n(first,v.w,0xff707070u);
        }
        AppController app;
        app.cfg.cinematic=false;
        app.cfg.story=false;
        app.cfg.cache=(suite.scratch/L"pending-skip.json").wstring();
        AppController::Worker worker(app,app.cfg,true);
        worker.cfgNow=app.cfg;
        worker.frameContext.view=v;
        AppController::StoryPipeline story{worker};
        auto next=storyLayout(app.cfg,opening,v);
        auto cancel=[&](const Config& prior){
            worker.frameContext.layout=prior;
            return story.storyLayoutChanged(opening);
        };
        auto displaced=app.cfg;displaced.subtitles=true;
        suite.test(guideLayout(opening,v)==GuideLayout::SkipOnly && !opening.movie(v) && next.subtitles &&
             cancel(app.cfg) && cancel(displaced) && !cancel(next),
             std::format(L"Cinematic off / solo Skip={}, movie={}, letterbox={}, subtitles={}",
                     guideLayout(opening,v)==GuideLayout::SkipOnly,opening.movie(v),letterboxMovie(opening,v),next.subtitles));
    }

    static void verifyBeforeActivation(TestSuite& suite){
        AppController app;
        auto file=suite.scratch/L"validation-cache.json";
        auto backup=file;backup+=L".corrupt";
        saveFile(file,L"[");
        app.cfg.cache=file.wstring();
        app.cfg.ocrBackend=L"gpu#9999";
        app.cfg.ocrModel=L"v5";
        app.cfg.provider=TranslateProvider::OpenAiCompat;
        app.cfg.externalEndpoint=L"http://127.0.0.1:18083";
        app.cfg.externalModel=L"activation-test";
        app.startThread(nullptr,false,false,true);
        auto verified=attempt([&]{app.waitForStartup();});
        auto native=winrt::Windows::Media::Ocr::OcrEngine::TryCreateFromLanguage(
            winrt::Windows::Globalization::Language(L"ja"));
        suite.test(bool(verified)==bool(native),L"Update accepts missing GPU exactly when Japanese WinRT is available");
        if(!verified){
            app.shutdown();
            app.cfg.ocrBackend=replayGpu();
            app.startThread(nullptr,false,false,true);
            app.waitForStartup();
        }
        app.clearCache();
        app.toggleServer();
        Sleep(100);
        suite.test(!app.busy() && !app.online && !app.clearRequested && !fs::exists(backup) && readFile(file)==L"[",
                   L"Verification holds real worker, cache repair and commands before activation");
        app.activate();
        auto deadline=Clock::now()+4s;
        while(!app.online && Clock::now()<deadline)Sleep(10);
        app.shutdown();
        suite.test(app.online && fs::exists(backup) && readFile(backup)==L"[",
                   L"Activation opens writable cache and starts service loop");
    }

    static void serviceFailures(TestSuite& suite){
        AppController app;
        app.cfg.cache=(suite.scratch/L"service-worker.json").wstring();
        app.cfg.ocrBackend=L"winrt";
        app.cfg.provider=TranslateProvider::OpenAiCompat;
        app.cfg.externalEndpoint=L"http://127.0.0.1:18083";
        app.cfg.externalModel=L"offline-test";
        const Config valid=app.cfg;
        app.startThread(nullptr,false);
        app.waitForStartup();
        auto wait=[](auto done){
            auto limit=Clock::now()+5s;
            while(!done() && Clock::now()<limit)Sleep(5);
            return done();
        };
        require(wait([&]{return app.online.load();}),"Passive worker ready");
        auto invalidate=[&]{
            app.cfg.provider=TranslateProvider::Local;
            app.cfg.host=L"invalid";
            app.update({},false,false);
        };
        invalidate();
        bool retry=wait([&]{
            std::lock_guard guard(app.lock);
            return app.message.contains(L"다시 시도");
        });
        app.cfg=valid;
        app.update({},false,false);
        suite.test(retry && wait([&]{return app.online.load();}),L"Service exception retries with corrected settings");
        invalidate();
        bool failed=wait([&]{return app.startup==AppController::Startup::failed;});
        app.shutdown();
        Str message,tier,status;
        auto reply=app.take(message,tier,status);
        suite.test(failed && !app.online && !app.busy() && !app.activeServer.load() && reply && reply->dismiss &&
                   message.contains(L"중지") && status.empty(),L"Repeated service failures retire ready and busy state");
    }
};

void TestSuite::workerRegressions() {
    {
        Blocks proposed{{BlockKind::Dialogue,{0,0,8,8},L"台詞",L"대사"}};
        Rect box{31,52,91,32},ruby{32,40,12,9};
        Blocks verified{{BlockKind::Dialogue,box,L"台詞",L"",{box}}};
        verified.front().ruby={ruby};
        auto other=verified;
        other.front().ja=L"変更";
        test(!adoptVerifiedStory(proposed,std::move(other)) && adoptVerifiedStory(proposed,std::move(verified)) &&
             proposed.front().ko==L"대사" && proposed.front().box==box && proposed.front().lines==std::vector{box} &&
             proposed.front().ruby==std::vector{ruby},L"Story revalidation keeps translation with latest ink and ruby");
    }
    {
        setup::RuntimeLease publishing;
        test(!attempt([]{setup::RuntimeLease starting;}),L"Runtime publication excludes a concurrent launch");
    }
    for(bool recover:{false,true}){
        Cache cache;
        Blocks rows{{BlockKind::Ui,{},L"成功",{}},{BlockKind::Ui,{},L"失敗",{}},{BlockKind::Ui,{},L"失敗",{}}};
        int ok=0,failed=0;
        std::vector<size_t> paints;
        auto result=translateUi(rows,cache,[&](const Str& text,const Cancel&){
            if(text==L"成功"){++ok;return Str(L"성공");}
            if(++failed==1 || !recover)throw std::runtime_error("offline");
            return Str(L"복구");
        },[]{return false;},[&](const Blocks& readyRows){paints.push_back(readyRows.size());},
        1,true,{},{nullptr,{},true});
        test(bool(result)==recover && ok==1 && failed==2 && !paints.empty() && paints.front()==1 &&
             paints.back()==(recover?3u:1u) && cache.get(L"ui|成功")==L"성공" && rows[1].ko==rows[2].ko,
             L"Local partial retry deduplicates only missing labels and preserves successful paint");
    }
    using enum SceneKind;
    const auto now = Clock::time_point{} + 10s;
    {
        Config config;
        config.provider=TranslateProvider::RemotePlamo;
        config.externalEndpoint=L"http://127.0.0.1:18083";
        auto time=now;
        Server server(config,[&]{return time;});
        DesktopBattleHud hud;
        hud.title.confirmed=hud.action.confirmed=true;
        hud.title.label.ja=L"攻撃";
        hud.action.label.ja=L"防御";
        auto batch=hud.beginBatch(server,time).value();
        server.reportProtocolFailure(batch,hud.title.label.ja);
        hud.title.next=time+3s;
        time+=2s;
        auto second=hud.beginBatch(server,time).value();
        server.reportProtocolFailure(second,hud.action.label.ja);
        bool suppressed=batch==second && server.failure().waitingForInput();
        for(int i=0;i<6;++i){
            time+=2s;
            (i%2?hud.title:hud.action).next=time+1s;
            suppressed&=!hud.beginBatch(server,time);
        }
        test(suppressed,L"Stable A+B battle plates cannot release one another's suppression across cooldowns");
        hud.action.label.ja=L"回復";
        test(hud.beginBatch(server,time).has_value() && !server.failure().blocked(time),
             L"Changed battle text releases the combined input gate");
        for(auto kind:{FailureKind::Auth,FailureKind::Quota}){
            server.configure(config);
            server.reportFailure(TranslationFailure(kind,"suspended"));
            test(!hud.beginBatch(server,time) && server.failure().suspended(),
                 L"Changed battle input cannot release provider suspension");
        }
    }
    {
        OwnedFrame shot(2,1);
        shot.data={0x00123456u,0x80765432u};
        releaseDisplaySurface();
        test(!compositeDisplayOver(shot) && shot.data[0]==0xff123456u && shot.data[1]==0xff765432u,
             L"Missing overlay preserves screenshot RGB with opaque alpha");
        test(gpuDeviceLost(L"DXGI_ERROR_DEVICE_RESET") && gpuDeviceLost(L"DEVICE_HUNG") &&
             gpuDeviceLost(L"DEVICE_REMOVED") && gpuDeviceLost(L"0x887a0005") &&
             gpuDeviceLost(L"887A0007") && !gpuDeviceLost(L"ordinary inference failure"),
             L"Full and battle OCR share device reset and removal classification");
        test(!providerSpeed(NAN) && !providerSpeed(INFINITY) && !providerSpeed(-0.1) &&
             !providerSpeed(double(INT_MAX)+1) && providerSpeed(12.9)==12 && providerSpeed(0.)==0 &&
             !providerSpeed(JsonObject::Parse(LR"({"timings":"oops"})")) &&
             !providerSpeed(JsonObject::Parse(LR"({"timings":{"predicted_per_second":"NaN"}})")),
             L"Malformed and out-of-range optional provider speeds are ignored");
    }
    for (bool provisional : {false, true}) {
        OwnedFrame frame(1280, 720);
        const auto view = frame.rect();
        const auto lower = skillAreas[1].pixels(view);
        auto fillBand = [&](Rect r, uint32_t color) {
            for (int y = r.y; y < r.bottom(); ++y)
                std::fill_n(frame.data.begin() + y * frame.w + r.x, r.w, color);
        };
        fillBand(skillAreas[0].pixels(view), 0xffffffff);
        fillBand(lower, 0xffffffff);
        SceneRouter router;
        ScanState state;
        state.anchors.showingUi = true;
        state.reset();
        bool skip = true;
        auto tick = [&](Clock::time_point t) {
            auto kind = provisional ? router.combine(Unknown, Prediction{BattleAction, .98f})
                                    : router.combine(BattleAction, {});
            state.selectRoute(kind, router.provisional(), false);
            auto hash = frame.hash(view, false);
            state.observeUi(frame, view, hash, t, false, skip);
            state.anchors.screen = hash;
            state.initialized = true;
        };
        tick(now);
        const bool seeded = skip && state.anchors.skills.seeded && router.provisional() == provisional &&
                            state.anchors.skills.baseline[0] == frame.hash(skillAreas[0].pixels(view), true) &&
                            state.anchors.skills.baseline[1] == frame.hash(lower, true);
        tick(now + 100ms);
        tick(now + 500ms);
        const bool held = skip && state.route == ScanRoute::Skills;
        fillBand({lower.x + 20, lower.y + 14, 125, 25}, 0xff141414);
        tick(now + 600ms);
        test(seeded && held && !skip && state.scheduler.automatic.isPending(),
             provisional ? L"Dismissed skills survive provisional Full and classifier settling"
                         : L"Dismissed skills seed both bright bands until a real change");
        if (provisional) {
            state.reset();
            router.reset();
            skip = true;
            fillBand(skillAreas[0].pixels(view), 0xff121212);
            fillBand(lower, 0xff121212);
            tick(now + 700ms);
            const bool heldDark = skip && state.anchors.skills.seeded && state.anchors.skills.baseline[1] == Frame::Hash{};
            fillBand({lower.x + 20, lower.y + 14, 125, 25}, 0xffffffff);
            tick(now + 800ms);
            test(heldDark && !skip && state.scheduler.automatic.isPending(),
                 L"Zero ink is a valid baseline for a new skill during classifier settling");
        }
    }
    {
        ScanState state;
        state.route = ScanRoute::Dialogue;
        state.dialogue.display.commit({{BlockKind::Dialogue, L"またね"}}, now);
        state.dialogue.display.layer = {{BlockKind::Dialogue, {500, 800, 200, 64}, L"またね", L"또 봐"}};
        OwnedFrame modal(1920, 1080);
        std::fill(modal.data.begin(), modal.data.end(), 0xff181824);
        for (int y : {426, 623}) std::fill_n(modal.data.begin() + y * modal.w + 175, 1575, 0xffdddddd);
        test(!foreground(modal,modal.rect()).toast,L"Parallel rules without text are not a notice");
        for(int x=600;x<1320;x+=12)for(int y=484;y<572;++y)
            std::fill_n(modal.data.begin()+y*modal.w+x,4,0xffeeeeee);
        state.dialogue.observeStory({},now,true);
        bool waiting = true, cleared = false;
        auto result = attempt([&] {
            auto hud = SceneRouter::anchors(modal, modal.rect());
            if (state.dismissForModal(hud, now, [&] { cleared = waiting && state.dialogue.display.layer.empty(); }))
                throw std::runtime_error("Request cancelled");
        });
        waiting = false;
        auto handled = attempt([&] { return state.acceptStory(result); });
        test(!result && cleared && handled && !*handled && !state.acceptStory(Result<void>{}) &&
                 !state.dialogue.pendingLower() && !state.dialogue.pendingCenter() && !state.dialogue.display.inStory() &&
                 !state.dialogue.display.canAutoScan(now + 899ms) &&
                 state.dialogue.display.canAutoScan(now + 900ms),
             L"In-flight modal clears immediately and rejects both cancellation errors and late subtitles");
        state.route = ScanRoute::Dialogue;
        test(!attempt([&] { return state.acceptStory(result); }), L"Ordinary story errors still surface");
        test(foreground(modal,modal.rect()).toast,L"Text between the two rules identifies an unlock notice");
        for(int i=-24;i<=24;++i)for(int d:{-1,1})
            std::fill_n(modal.data.begin()+(51+i)*modal.w+1835+i*d-2,5,0xfff2e0a8);
        auto front=foreground(modal,modal.rect());
        test(front.close && !front.toast && !front.bounds.w,
             L"Active close button keeps a ruled menu out of the unlock notice crop");
        for(int y:{370,640})
            std::fill_n(modal.data.begin()+y*modal.w,45*modal.w,0xff565656);
        test(foreground(modal,modal.rect()).toast,
             L"A dark unlock mask can cover a menu whose close button is still visible");
    }
    {
        ScanState state;
        state.route = ScanRoute::Skills;
        state.anchors.showingUi = true;
        state.anchors.skills.remember({{BlockKind::Ui, {550, 114, 200, 30}, L"ペネトランスサジッタ", L"기술"}}, {0, 0, 1280, 720});
        bool held = !state.clearAfterScan(true, now) && state.anchors.showingUi && state.scheduler.automatic.isPending();
        state.scheduler.automatic.cancel();
        bool recovered = !state.clearAfterScan(false, now + 180ms) && state.anchors.showingUi;
        bool retry = !state.clearAfterScan(true, now + 360ms) && state.anchors.showingUi;
        state.scheduler.automatic.request(now + 460ms);
        test(held && recovered && retry && state.clearAfterScan(true, now + 540ms) && !state.anchors.showingUi &&
                 !state.anchors.skills.banner.displayed && !state.scheduler.automatic.isPending(),
             L"Skills clear on two consecutive empty refreshes, never on one miss");
    }
}

void TestSuite::timing() {
    {
        const auto t = Clock::time_point{} + 10s;
        ScanState state;
        Signature sig{};
        state.dialogue.observeStory(sig, t, true);
        state.dialogue.observeStory(sig, t + 33ms, false);
        test(state.dialogue.nextStoryWake(t + 25ms, cfg) == t + 35ms &&
             state.dialogue.nextStoryWake(t + 35ms, cfg) == t + 210ms &&
             !state.dialogue.storyPass(t + 34ms, 210, true) && state.dialogue.storyPass(t + 35ms, 210, true) &&
             !state.dialogue.storyPass(t + 209ms, 210, false) && state.dialogue.storyPass(t + 210ms, 210, false),
             L"Diamond probe and ordinary typewriter wake independently");
        auto film = cfg.layout(true, true);
        test(state.dialogue.nextStoryWake(t + 50ms, film) == t + 60ms &&
             !state.dialogue.storyPass(t + 59ms, 210, true, film.subtitles) &&
             state.dialogue.storyPass(t + 60ms, 210, false, film.subtitles) == NarrationScan::Skip,
             L"Movie pills settle at 60 ms even with a spurious diamond");
        sig[1][10]=12;
        sig[1][11]=24;
        sig[1][12]=18;
        state.dialogue.observeStory(sig, t + 33ms, false);
        test(state.dialogue.stableSince() == t + 33ms && !state.dialogue.storyPass(t + 210ms, 210, false),
             L"Three faint first-glyph samples cannot inherit blank time");
        test(!state.dialogue.storyPass(t + 67ms, 210, true) && !state.dialogue.storyPass(t + 92ms, 210, false, true) &&
             !state.dialogue.storyPass(t + 242ms, 210, false) && state.dialogue.storyPass(t + 243ms, 210, false),
             L"Another glyph restarts all lower timers");
        auto resumed=sig;
        std::fill_n(resumed[1].begin()+20,5,uint8_t{16});
        test(!Frame::changed(sig[1],resumed[1],true) && different(sig,resumed,false,false),
             L"Faint glyphs after a mid-line pause rearm the typewriter");
        state.dialogue.display.emptyOnce = true;
        test(state.dialogue.nextStoryWake(t + 58ms, film) == t + 103ms &&
             !state.dialogue.storyPass(t + 102ms, 210, true) && !state.dialogue.storyPass(t + 102ms, 210, false, true) &&
             state.dialogue.storyPass(t + 103ms, 210, false, true), L"Empty confirmation retains its 70 ms guard");
        state.dialogue.display.emptyOnce = false;
        state.dialogue.staleCenter();
        test(state.dialogue.nextStoryWake(t + 60ms, cfg) == t + 210ms &&
             !state.dialogue.storyPass(t + 209ms, 210, false) &&
             state.dialogue.storyPass(t + 210ms, 210, false) == NarrationScan::Confirmed,
             L"Center narration retains the full 210 ms settle");
    }
    {
        const auto t = Clock::time_point{} + 10s;
        ScanState state;
        state.scheduler.automatic.request(t);
        test(!state.uiDue(t + 114ms) && state.uiDue(t + 115ms), L"Steady full UI settles at 115 ms");
        state.route = ScanRoute::Map;
        state.anchors.panel = {1,1,120,60};
        test(!state.uiDue(t + 164ms) && state.uiDue(t + 165ms), L"Map speech waits for 165 ms of stable text");
        state.route = ScanRoute::Full;
        state.anchors.panel = {};
        state.anchors.banner.emplace();
        test(!state.uiDue(t + 169ms) && state.uiDue(t + 170ms), L"Banner still waits 170 ms");
        state.anchors.banner.reset();
        state.scheduler.automatic.scheduleEmptyFollowUp(t);
        test(!state.uiDue(t + 169ms) && state.uiDue(t + 170ms), L"Empty UI retry retains its original settle");
    }
    {
        test(!numberedEpisode(L"り旅Episode") && !numberedEpisode(L"り旅Episod") &&
             !numberedEpisode(L"Episode   ") &&
             !numberedEpisode(L"EpisodeIntro") && numberedEpisode(L"もう何も恐くないEpisode11") &&
             numberedEpisode(L"ぶらり旅 Episode 2") && numberedEpisode(L"Episode　１２"),
             L"Episode headings require a complete number");
        Str quoted=L"（願い事は、何か考えておきなさい）";
        repairDialogue(quoted);
        test(quoted==L"（願い事は、何か考えておきなさい）", L"Paired dialogue punctuation survives cleanup");
        Config defaults;
        test(defaults.story && defaults.episode && defaults.autoUi && !RecognitionConfig{}.autoUi,
             L"Desktop enables all three quick controls by default while shared auto UI stays off");
        defaults.autoUi = false;
        defaults.save(scratch / L"default.json");
        defaults = Config{};
        defaults.load(scratch / L"default.json");
        test(!defaults.autoUi, L"Explicitly disabled auto UI survives save and reload");
        saveFile(scratch / L"default.json", L"{}");
        defaults.load(scratch / L"default.json");
        test(defaults.story && defaults.episode && defaults.autoUi, L"Missing quick control keys restore desktop defaults");
        test(cfg.pollMs(true) == 25 && copy.pollMs(true) == 25 && defaults.pollMs(true) == 25 &&
             defaults.pollMs(false) == 100, L"Foreground poll defaults to 25 ms through save and reload");
        saveFile(scratch / L"default.json", LR"({"poll_ms":100})");
        defaults.load(scratch / L"default.json");
        test(defaults.pollMs(true) == 25 && defaults.pollMs(false) == 100, L"Legacy 100 ms poll upgrades in foreground");
        saveFile(scratch / L"default.json", LR"({"poll_ms":40})");
        defaults.load(scratch / L"default.json");
        test(defaults.pollMs(true) == 40, L"Explicit custom poll survives reload");
        test(cfg.debounce == 210 && copy.debounce == 210 && defaults.debounce == 210 &&
                 !storyReady(150ms, 210, false) && !storyReady(209ms, 210, false) && storyReady(210ms, 210, false) &&
                 !storyReady(34ms, 210, true) && storyReady(35ms, 210, true),
             L"Story wrap pause / 210 ms debounce / 35 ms advance marker");
        saveFile(scratch / L"default.json", LR"({"debounce_ms":325})");
        defaults.load(scratch / L"default.json");
        test(defaults.debounce == 325, L"Custom story debounce survives reload");
        OwnedFrame white(1280, 720);
        std::fill(white.data.begin(), white.data.end(), 0xfff2f2f2);
        std::fill(white.data.begin() + 650 * white.w, white.data.end(), 0xff141414);
        auto area = white.rect();
        FlashGate gate;
        int clears = 0, scans = 0;
        auto tick = [&] {
            if (!gate.suppress(white.whiteout(area), [&] { ++clears; })) ++scans;
        };
        tick();
        tick();
        test(gate.paused && clears == 1 && scans == 0 && !white.hasAdvanceDiamond(area, false) &&
                 !white.hasAdvanceDiamond(area, true),
             L"White flash ignores footer, clears once and suspends scanning");
        Ocr idle;
        auto suppressed = idle.scan(white, area, cfg, true);
        test(suppressed && suppressed->empty(), L"No UI OCR on full-screen flash");
        for (int y = 0; y < white.h; ++y) std::fill_n(white.data.begin() + y * white.w, 100, 0xff101010);
        bool mostlyWhite = white.whiteout(area);
        for (int y = 0; y < white.h; ++y) std::fill_n(white.data.begin() + y * white.w, 120, 0xff101010);
        tick();
        test(mostlyWhite && !gate.paused && scans == 1 && clears == 1, L"92 percent whiteout threshold and resume");
        SkillBanner banner;
        auto now = Clock::now();
        Block complete{BlockKind::Ui, {550, 114, 180, 29}, L"ペネトランスサジッタ", L"페네트란스 사지타"};
        auto check = [&](Str part, int y = 114, std::chrono::milliseconds elapsed = 0ms) {
            banner.remember({complete}, area);
            banner.detached(now);
            Blocks detected = {{BlockKind::Ui, {550, y, 51, 29}, part, {}}};
            return banner.restore(detected, area, now + elapsed) && detected[0].ja == complete.ja &&
                   detected[0].ko == complete.ko && detected[0].box == complete.box;
        };
        test(check(L"ペネ") && check(L"トランス") && !check(L"ペネ", 350) && !check(L"別の技") &&
                 !check(L"ペネ", 114, 1501ms),
             L"Keep complete skill banner only for aligned short-lived fragments");
        complete.ja = L"全体被ダメージダウン";
        test(check(L"全体被ダメージダウ") && !check(L"体被ダメージダウン"),
             L"Strict banner prefix vs 75 percent interior cutoff");
        Blocks lastSkill{{BlockKind::Ui, {812, 598, 353, 33}, L"サークル・オブ・ファイア", L"서클 오브 파이어"}};
        banner.remember(lastSkill, area, true);
        Blocks partialSkill{{BlockKind::Ui, {812, 598, 188, 33}, L"サークル・オブ", {}}};
        test(banner.restore(partialSkill, area, now, true) && partialSkill.front().ja == lastSkill.front().ja,
             L"router preserve lower-right ultimate prefix");
        Blocks corrections = {{BlockKind::Ui, {}, L"クェスト\nキォク\n与ぇる", {}},
                              {BlockKind::Dialogue, {}, L"キォクを与ぇる", {}},
                              {BlockKind::Speaker, {}, L"鹿目詢子", {}},
                              {BlockKind::Ui, {}, L"メインクェスト", {}}};
        normalizeGlossary(corrections);
        test(corrections[0].ja == L"クエスト\nキオク\n与える" && corrections[1].ja == L"キォクを与ぇる" &&
                 corrections[2].ja == L"鹿目詢子" && corrections[3].ja == L"メインクエスト",
             L"UI-only small kana and 鹿目詢子");
        if (hasFixture(glossary)) {
            GlossaryMatcher namesFromDisk(readFile(glossary));
            test(namesFromDisk.normalize(L"鹿目詢了", true) == L"鹿目詢子",
                 L"Junko correction from installed glossary");
        }
    }
    {
        auto verifyDiamond = [&](const Path& file, const Frame& image, bool expected, bool cinema) {
            auto view = viewport(image.w, image.h);
            bool seen = image.hasAdvanceDiamond(view, cinema);
            bool ok = expected ? (seen && image.cinema(view) == cinema && !image.whiteout(view))
                               : (!seen && !image.hasAdvanceDiamond(view, !cinema));
            test(ok, (expected ? L"Advance marker present / " : L"No false advance marker / ") +
                         file.filename().wstring());
        };
        for (auto file :
             {L"스크린샷 2026-12-26 220500.png", L"live-cutscene-aq.jpg", L"live-cutscene-aq2.jpg",
              L"live-cutscene-wakatta.jpg", L"스크린샷 2026-12-26 221050.png", L"live-pictura-rankup.jpg"}) {
            auto path = root / L"refs/jp" / file;
            if (hasFixture(path)) {
                auto name = std::wstring_view(file);
                verifyDiamond(path, *fixtureFrame(path), name.contains(L"220500") || name.contains(L"cutscene"),
                              name.contains(L"cutscene"));
            }
        }
        wchar_t frames[32768]{};
        auto n = GetEnvironmentVariableW(L"MADODRA_VIDEO_QA", frames, DWORD(std::size(frames)));
        if (n && n < std::size(frames)) {
            for (auto part : {L"video_a", L"video_b", L"video_c"}) {
                auto directory = Path(frames) / part / L"frames_4k";
                std::vector<Path> files;
                for (auto& entry : fs::directory_iterator(directory))
                    if (entry.path().extension() == L".png") files.push_back(entry.path());
                ReplayFrames sequence(files);
                for (const auto& file : files) {
                    auto id = file.stem().wstring();
                    verifyDiamond(file, *sequence.next(), id == L"a1526" || id == L"b311" || id == L"b348" || id == L"b391",
                                  id == L"a1526");
                }
            }
        }else recordSkip(L"MADODRA_VIDEO_QA missing or too long");
    }
}

void TestSuite::controller() {
    if(auto path=dir/L"batch_skip_orig_2026-12-31.jpg";hasFixture(path)){
        auto frame=OwnedFrame::load(path);
        require(frame.w==2000 && frame.h==1125,"Expected the 2000x1125 Batch Skip fixture");
        auto v=frame.view();
        auto front=foreground(frame,v);
        test(front.close && !front.toast && !front.bounds.w && front.reward==RewardPanel::None,
             L"Batch Skip keeps the full menu visible");
        AreaScaler scaler(frame);
        for(int width:{400,432,448,464,480,544}){
            auto scaled=scaler.scale(width);
            auto view=scaled.rect();
            auto menu=foreground(scaled,view);
            test(!menu.toast && !menu.bounds.w && menu.reward==RewardPanel::None,
                 L"Batch Skip retains the full scaled menu / "+std::to_wstring(width));
            // Supply stable OCR detections so the test exercises grouping
            // even when a small font falls below the recognizer's threshold.
            Blocks captions{
                {BlockKind::Ui,hudBox(view,80,44,706,146),L"まとめてスキップ",{}},
                {BlockKind::Ui,hudBox(view,2080,1850,2700,1950),L"まとめてスキップ",{}},
                {BlockKind::Ui,hudBox(view,2060,640,2310,724),L"実行回数",{}},
                {BlockKind::Ui,hudBox(view,2060,760,2220,844),L"消費",{}}
            };
            arrangeUi(scaled,view,captions);
            auto fitted=[&](const Str& label){
                auto it=std::ranges::find(captions,label,&Block::ja);
                return it!=captions.end() && it->clipped && it->singleLine;
            };
            test(fitted(L"実行回数") && fitted(L"消費"),
                 L"Batch Skip clips each scaled caption to one line / "+std::to_wstring(width));
        }
        auto rows=preparedOcr(replayGpu()).scan(frame,v,cfg,true).value();
        auto count=[&](const Str& name){return std::ranges::count(rows,name,&Block::ja);};
        test(count(L"まとめてスキップ")==2 && count(L"キャンセル")==1 && count(L"ヘルプ")==1 && count(L"閉じる")==1 &&
             count(L"各コンテンツのスキップや報酬受取をまとめて実行できます。")==1 &&
             count(L"※対象コンテンツは、過去の実行記録を元に表示されます")==1,
             L"Batch Skip recovers the title, instructions, buttons and key guides");
        test(count(L"イベントクエスト")==1 && count(L"バトル13")==1 && count(L"魔力解放強化")==3 &&
             count(L"実行回数")==4 && count(L"消費")==4 &&
             std::ranges::any_of(rows,[](const Block& b){return b.ja.starts_with(L"強化クエスト");}),
             L"Batch Skip retains independent count and cost captions on all four rows");
        bool separate=true;
        for(const auto& a:rows)for(const auto& b:rows){
            if(&a==&b)continue;
            if(a.box.x<b.box.right() && b.box.x<a.box.right() &&
               a.box.y<b.box.bottom() && b.box.y<a.box.bottom())separate=false;
        }
        test(separate,L"Batch Skip caption boxes do not overlap");
        for(auto& b:rows)if(b.ko.empty())b.ko=L"미리보기";
        OwnedFrame layer(frame.w,frame.h);
        auto alphaIs=[&](Rect area,uint32_t alpha){
            for(int y=area.y;y<area.bottom();++y)for(int x=area.x;x<area.right();++x)
                if((layer.data[size_t(y)*layer.w+x]>>24)!=alpha)return false;
            return true;
        };
        test(draw(layer,frame,rows,cfg) && alphaIs({1077,335,6,580},0) && alphaIs({778,545,40,320},0) &&
             alphaIs({1090,591,112,6},0) && coveredGlyphs(frame,layer,{47,32,300,41}) &&
             alphaIs({596,185,808,31},255),
             L"Batch Skip erases title and note while preserving rules and element icons");
    }
    WorkerTestAccess::partialPopupCommit(*this,true);
    WorkerTestAccess::partialPopupCommit(*this,false);
    test(tooltipPublication(TooltipCase::Covered),L"Translated tooltip confirmed during publication needs no popup or manual suppression");
    test(tooltipPublication(TooltipCase::Uncovered),L"Uncovered tooltip confirmed during publication retains its first read and retry");
    test(tooltipPublication(TooltipCase::Distant),L"Only the uncovered tile survives simultaneous late tooltip arrivals");
    test(tooltipPublication(TooltipCase::Spanning),L"Translated 160 px tooltip across two tiles leaves no phantom arrival or manual suppression");
    test(tooltipPublication(TooltipCase::Adjacent),L"Separate ink beside a spanning tooltip keeps the right tile and its retry");
    test(tooltipPublication(TooltipCase::Dense),L"Dense 250 px translated tooltip leaves unchanged background clear of phantom arrivals");
    test(tooltipPublication(TooltipCase::DenseAdjacent),L"Separate ink beside a dense translated tooltip still gets its own retry");
    WorkerTestAccess::soloGuide(*this);
    WorkerTestAccess::generationCommit(*this);
    WorkerTestAccess::battleCommit(*this);
    WorkerTestAccess::apartmentRetry(*this);
    WorkerTestAccess::modelKeys(*this);
    WorkerTestAccess::pendingSkip(*this);
    WorkerTestAccess::verifyBeforeActivation(*this);
    WorkerTestAccess::naturalExitDuringSwitch(*this);
    WorkerTestAccess::changingProviderWhileStopping(*this);
    WorkerTestAccess::stopRecovery(*this);
    WorkerTestAccess::managedExit(*this);
    WorkerTestAccess::speedGeneration(*this);
    WorkerTestAccess::probes(*this);
    WorkerTestAccess::stalePublication(*this,TranslateProvider::Local);
    WorkerTestAccess::stalePublication(*this,TranslateProvider::RemotePlamo);
    WorkerTestAccess::startupFlow(*this);
    WorkerTestAccess::terminalClear(*this);
    WorkerTestAccess::providerInitialization(*this);
    WorkerTestAccess::serviceFailures(*this);
    {
        GlossaryMatcher matcher(
            L"美樹さやか => 미키 사야카\n暁美ほむら => 아케미 호무라\n鹿目まどか => 카나메 마도카\n"
            L"キュゥべえ => 큐베\nキュウベえ => 큐베\nキュゥベえ => 큐베\n夏目あかり => a\n夏目あおり => b");
        test(matcher.normalize(L"美樹寸やか\n美樹マやか\n暁美ほむち", true) ==
                     L"美樹さやか\n美樹さやか\n暁美ほむら" &&
                 matcher.normalize(L"夏目あまり", true) == L"夏目あまり",
             L"Unique glossary names / ambiguous match rejected");
        Str source = L"美樹寸やかと暁美ほむち、鹿目まど.、キュゥベえ、キュウベえ";
        Str expected = L"美樹さやかと暁美ほむら、鹿目まどか、キュゥべえ、キュゥべえ";
        test(matcher.normalize(source, false) == expected &&
                 matcher.normalize(L"美樹さんが本を読み、階層を上がる。", false) ==
                     L"美樹さんが本を読み、階層を上がる。" &&
                 matcher.normalize(L"キュウベえ", true) == L"キュゥべえ",
             L"Glossary kana aliases / safe in prose");
        Blocks real = {{BlockKind::Speaker, {}, L"美樹寸やか", {}}, {BlockKind::Ui, {}, source, {}}};
        if (hasFixture(glossary)) {
            normalizeGlossary(real);
            auto start = Clock::now();
            for (int i = 0; i < 1000; ++i) {
                real[1].ja = source;
                normalizeGlossary(real);
            }
            test(real[0].ja == L"美樹さやか" && real[1].ja == expected,
                 L"Installed glossary / microseconds per pair " + std::to_wstring(ms(start)));
        }
        OcrFailures errors;
        auto now = Clock::now();
        test(!errors.failed(now, false) && errors.retry > now && !errors.failed(now + 200ms, false) &&
                 errors.failed(now + 600ms, false) && OcrFailures{}.failed(now, true),
             L"Transient OCR backoff / bounded retry / device loss");
        AutoScan timer;
        timer.scheduleEmptyFollowUp(now);
        bool pending = timer.isPending();
        timer.cancel();
        timer.scheduleEmptyFollowUp(now + 1s);
        test(pending && !timer.isPending(), L"Empty auto scan has one bounded follow-up");
        auto game = reinterpret_cast<HWND>(UINT_PTR(1)), pill = reinterpret_cast<HWND>(UINT_PTR(2));
        auto other = reinterpret_cast<HWND>(UINT_PTR(3));
        test(ownsEscape(game, game, pill, nullptr) && ownsEscape(pill, game, pill, nullptr) &&
                 !ownsEscape(other, game, pill, nullptr) && !ownsEscape(nullptr, game, pill, nullptr),
             L"Keep visible never grants Esc to settings or another foreground app");
        OwnedFrame frame(1600, 900), layer(1600, 900);
        std::fill(frame.data.begin(), frame.data.end(), 0xff181824);
        Rect r{350, 850, 1200, 44};
        Blocks guide = {{BlockKind::Ui, r, L"110 会話ログ R 0 AUTO T 早送り Y O スキップ", {}}};
        splitGuides(frame, frame.rect(), guide);
        test(guide.size() == 3 && guide[0].ja == L"会話ログ" && guide[1].ja == L"早送り" &&
                 guide[2].ja == L"スキップ" && guide[0].box.x > r.x && guide[1].box.x > guide[0].box.right(),
             L"Split key-guide badges from captions");
        Rect textBox{580, 790, 440, 58};
        auto drawn = draw(layer, frame, {{BlockKind::Dialogue, textBox, L"会話", L"대화", {textBox}}}, cfg);
        test(drawn && std::none_of(layer.data.begin() + frame.w * (frame.h * 938 / 1000), layer.data.end(),
                                   [](auto p) { return p != 0; }),
             L"Story glyphs and backdrop stop above the footer");
        test(floorLabel(L"第3階層", {730, 835, 140, 45}, frame.rect()) && !floorLabel(L"次の階層", r, frame.rect()) &&
                 !floorLabel(L"第3階層", {50, 835, 140, 45}, frame.rect()),
             L"Floor marker restricted to centered numeric footer");
    }
    {

        StoryDisplay display;
        auto now = Clock::now();
        Blocks line = {{BlockKind::Speaker, {2, 4, 40, 20}, L"milt", {}}, {BlockKind::Dialogue, {5, 40, 72, 32}, L"わかった", {}}};
        display.commit(StoryDisplay::identity(line), now);
        line[1].box.x += 5;
        line[1].ko = L"알겠어";
        test(display.inspect(StoryDisplay::identity(line)) == StoryDisplay::Action::keep &&
                 !display.canAutoScan(now + 3s),
             L"Identical subtitle ignores background movement without clearing or retranslating");
        line[1].ja += L"！";
        test(display.inspect(StoryDisplay::identity(line)) == StoryDisplay::Action::replace && display.inStory() &&
                 display.inspect({}) == StoryDisplay::Action::clear,
             L"New story atomically replaces previous layer, only empty OCR clears");
        display.commit({}, now);
        display.reset(true, now + 100ms);
        test(!display.canAutoScan(now + 899ms) && display.canAutoScan(now + 900ms),
             L"Story exit suppresses auto UI for 900 ms");
        display.reset(false, now);
        test(display.canAutoScan(now), L"New HWND clears previous story cooldown");
        display.commit(StoryDisplay::identity(line), now);
        display.layer = line;
        bool first = display.confirmEmpty(true);
        line[1].box.y += 80;
        test(first && !display.confirmEmpty(true) && display.moved(line),
             L"Confirm an empty story and refresh moved subtitles");
    }
    {
        bool armed = false;
        int activeKeys = 0;
        auto conflict = [&](int id, int) {
            if (id == enter) return false;
            ++activeKeys;
            return true;
        };
        auto release = [&] { --activeKeys; };
        bool rolledBack = !armKeys(true, armed, conflict, release) && !armed && activeKeys == 0;
        bool shown = armKeys(false, armed, conflict, release) && armed && activeKeys == 1;
        release();
        armed = false;
        test(rolledBack && shown && !activeKeys, L"Editor conflict rollback / visible scan Esc ownership");
        int tries = 0;
        bool recovered = retryPresent([&] { return ++tries == 3; });
        tries = 0;
        test(recovered && !retryPresent([&] {
                 ++tries;
                 return false;
             }) &&
                 tries == 3,
             L"Bounded layered-window retries");
    }
}

void TestSuite::snapshots() {
    Frame::Hash dark{}, changed{};
    std::fill_n(changed.begin(), 67, uint8_t{160});
    test(Frame::changed(dark, changed, false), L"67-cell menu transition");
    {
        // Existing strokes and the entire original OCR rectangle remain identical.
        for (bool light : {false, true}) {
            OwnedFrame start(960, 540);
            std::fill(start.data.begin(), start.data.end(), light ? 0xffe7e0d5u : 0xff19191au);
            Rect box{210, 110, 72, 24};
            auto type = [&](OwnedFrame& dest, int x, int y) {
                for (int j = 0; j < 24; ++j)
                    for (int i = 0; i < 96; ++i)
                        if ((i / 4 + j / 4) % 3 == 0)
                            dest.data[(y + j) * dest.w + x + i] = light ? 0xff333333u : 0xffeeeeeeu;
            };
            type(start, box.x - 24, box.y);
            UiObserver snap;
            snap.begin(start, start.hash(start.rect(), false), {{BlockKind::Ui, box, L"記憶の", {}}});
            auto right = start, below = start;
            type(right, box.right() + 2, box.y);
            type(below, box.x, box.bottom() + 10);
            test(!snap.observeGrowth(start) && !snap.observeGrowth(right) && !snap.observeGrowth(start) && !snap.observeGrowth(right) &&
                     snap.observe(right, right.hash(right.rect(), false), UiPhase::autoRequest).stale && !snap.observeGrowth(start) &&
                     !snap.observeGrowth(below) && snap.observe(below, below.hash(below.rect(), false), UiPhase::displayed).stale,
                 light ? L"Light speech panel grows right and below" : L"Dark result panel grows right and below");
        }
    }
    {
        OwnedFrame scene(960, 480);
        std::fill(scene.data.begin(), scene.data.end(), 0xff202020);
        Rect r{710, 405, 180, 32};
        for (int y = r.y; y < r.bottom(); ++y)
            for (int x = r.x; x < r.right(); ++x)
                if ((x / 5 + y / 6) % 3 == 0) scene.data[y * scene.w + x] = 0xffeeeeee;
        Blocks items = {{BlockKind::Ui, r, L"倍速", L"배속"}};
        UiObserver snapshot;
        auto original = scene.hash(scene.rect(), false);
        snapshot.begin(scene, original, items);
        OwnedFrame animated = scene;
        // 15% of the image moves, including the top of the usual dialogue ROI.
        for (int y = 164; y < 404; ++y) std::fill_n(animated.data.begin() + y * scene.w + 320, 288, 0xffaaaaaa);
        auto moving = animated.hash(animated.rect(), false);
        AutoScan timer;
        auto start = Clock::now();
        timer.request(start);
        for (int i = 1; i <= 3; ++i)
            if (Frame::changed(original, moving, false)) timer.request(start + 100ms * i);
        test(timer.due(start + 400ms) && !snapshot.observe(animated, moving, UiPhase::manualRequest).stale &&
                 !snapshot.observe(animated, moving, UiPhase::autoRequest).stale &&
                 !snapshot.observe(animated, moving, UiPhase::displayed).stale,
             L"15% center animation preserves Alt+A timer, requests and visible HUD");
        for (int y = r.y; y < r.bottom(); ++y)
            std::fill_n(animated.data.begin() + y * scene.w + r.x, r.w, 0xff202020);
        auto closed = animated.hash(animated.rect(), false);
        timer.cancel();
        if (snapshot.observe(animated, closed, UiPhase::displayed).stale) timer.request(start + 400ms);
        test(timer.due(start + 800ms) && snapshot.observe(animated, closed, UiPhase::autoRequest).stale &&
                 snapshot.observe(animated, closed, UiPhase::manualRequest).stale,
             L"Popup closes / rescan armed / stale manual translation rejected");
        for (int j = 0; j < 4; ++j) items.push_back({BlockKind::Ui, {50 + 100 * j, 40, 72, 20}, L"味方", {}});
        snapshot.begin(scene, original, items);
        test(snapshot.observe(animated, closed, UiPhase::displayed).stale,
             L"One changed label out of five invalidates the HUD");
        Rect firstLine{120, 140, 360, 24}, shortLine{120, 168, 72, 24};
        snapshot.begin(scene, original, {{BlockKind::Ui, {120, 140, 360, 52}, L"長い一行目\n短い", {}, {firstLine, shortLine}}});
        auto typed = scene;
        for (int y = 168; y < 192; ++y)
            for (int x = 192; x < 284; ++x)
                if ((x / 4 + y / 4) % 3 == 0) typed.data[y * scene.w + x] = 0xffeeeeee;
        test(!snapshot.observeGrowth(typed) && snapshot.observeGrowth(typed),
             L"Short second baseline grows inside original grouped box");
        std::fill(animated.data.begin(), animated.data.end(), 0xffeeeeee);
        auto cut = animated.hash(animated.rect(), false);
        test(snapshot.observe(animated, cut, UiPhase::manualRequest).stale &&
                 snapshot.observe(animated, cut, UiPhase::autoRequest).stale &&
                 snapshot.observe(animated, cut, UiPhase::displayed).stale,
             L"Full scene cut dismisses manual and automatic scans");
    }
    {
        auto shot = [](Str id) { return root / L"refs/jp" / (L"스크린샷 2026-12-26 " + id + L".png"); };
        if (hasFixture(shot(L"221050")) && hasFixture(shot(L"221052")) && hasFixture(shot(L"221056"))) {
            auto aFrame = fixtureFrame(shot(L"221050")), bFrame = fixtureFrame(shot(L"221052")),
                 cFrame = fixtureFrame(shot(L"221056"));
            const auto& first = *aFrame, &second = *bFrame, &third = *cFrame;
            auto a = first.hash(first.rect(), false), b = second.hash(second.rect(), false),
                 d = third.hash(third.rect(), false);
            // The camera-motion expectations use Windows OCR's label bounds.
            auto& engine=preparedOcr(L"winrt");
            UiObserver snapshot;
            auto commands = engine.scan(first, first.rect(), cfg, true);
            auto hud = engine.scan(second, second.rect(), cfg, true);
            require(commands && !commands->empty() && hud && !hud->empty(), "Missing 4K battle labels");
            snapshot.begin(first, a, *commands);
            test(!snapshot.observe(second, b, UiPhase::manualRequest).stale && snapshot.observe(second, b, UiPhase::displayed).stale,
                 L"221050 to 221052: changed turn commands dismiss only after manual request");
            snapshot.begin(second, b, *hud);
            test(!Frame::changed(b, d, false) && !snapshot.observe(third, d, UiPhase::autoRequest).stale &&
                     !snapshot.observe(third, d, UiPhase::manualRequest).stale &&
                     !snapshot.observe(third, d, UiPhase::displayed).stale,
                 L"221052 to 221056: camera motion preserves detected battle labels");
        }
    }
}

void TestSuite::overlay() {
    auto hd = viewport(1280, 720);
    auto name = cfg.regions[0].pixels(hd);
    test(hitRegion(cfg, hd, name.x + name.w / 2, name.y + name.h / 2) == 0, L"720p speaker drag with choices off");
    Config overlap = cfg;
    overlap.choices = true;
    int sx = name.x + name.w / 2, sy = name.y + name.h / 2;
    test(hitRegion(overlap, hd, sx, sy) == 0 && hitRegion(overlap, hd, sx, sy, 0, true) == 2 &&
             hitRegion(overlap, hd, sx, sy, 2, true) == 0 && hitRegion(overlap, hd, name.x, name.y, 2) == 0,
         L"720p choices on / speaker priority / cycle / resize");
    overlap.cinematic = false;
    test(!overlap.layout(true, true).subtitles && overlap.layout(true).regions[0].y == cfg.regions[0].y,
         L"Disable both cinematic adjustments");
    auto edited = cfg;
    auto draft = edited.layout(true);
    draft.regions[0].x += .01;
    storeRegions(edited, draft, true);
    test(edited.regions[0].y == cfg.regions[0].y && edited.regions[1].y == cfg.regions[1].y,
         L"Cinematic edit preserves unchanged axes");
    AutoScan gate;
    auto t = Clock::now();
    gate.request(t);
    bool stable = !gate.due(t + 114ms) && gate.due(t + 115ms);
    gate.start(t,AutoScan::Start::PreservePending);
    test(stable && !gate.due(t + 899ms) && gate.due(t + 900ms), L"Auto UI stability / cooldown");
    Status info;
    SettingsWindow settings(cfg, info);
    {
        SettingsWindow hidden(cfg, info);
        hidden.createHidden(GetModuleHandleW(nullptr));
        DWORD affinity = 0;
        test(showSettingsMessage() != 0 && !IsWindowVisible(hidden.window) &&
                 GetWindowDisplayAffinity(hidden.window, &affinity) && affinity == WDA_EXCLUDEFROMCAPTURE,
             L"Shortcut settings path protected before show");
    }
    info.ocrTier = ocrChoice(cfg.ocrBackend).previewTier;
    for (unsigned dpi : {96, 120, 144}) settings.preview(dir / (L"settings-" + std::to_wstring(dpi) + L".png"), dpi);
    for (auto& device : ocrChoices())
        if (device.index >= 0 && device.previewTier == L"v6M") {
            Config large = cfg;
            large.ocrBackend = device.value;
            Status status;
            status.ocrTier = device.previewTier;
            SettingsWindow largeSettings(large, status);
            for (unsigned dpi : {96, 120, 144})
                largeSettings.preview(dir / (L"settings-v6M-" + std::to_wstring(dpi) + L".png"), dpi);
            break;
        }
    test(OwnedFrame::load(dir / L"settings-144.png").w == 1236, L"Settings layout at 100/125/150 percent DPI");
}
}
