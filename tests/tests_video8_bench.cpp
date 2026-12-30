#include "frame_observations.h"
#include "app_controller.h"
#include "video8.h"
#include "portable/mobile_engine.h"

namespace md {
// Exhaust an analysis interval with a virtual clock. This invariant must
// hold even on a machine whose timer never happens to wake at +99 ms.
static bool captureDeadlines(int mode){
    auto start=Clock::time_point{}+1s;
    auto period=mode==2?33ms:66ms;
    CaptureCadence cadence;
    for(int offset=0;offset<=100;++offset){
        auto now=start+offset*1ms;
        auto pass=cadence.begin(now,100,mode);
        auto analysis=start+(offset==100?200ms:100ms);
        bool due=offset==0 || offset==100;
        if(pass.analyze!=due || cadence.analysisAt!=analysis ||
           pass.deadline!=std::min(now+period,analysis) ||
           pass.canCapture(now)!=(due || now+2*refreshBudget<pass.deadline) ||
           pass.canCapture(now,paintReserve(3840,2160))!=(due || now+4*refreshBudget<pass.deadline) ||
           cadence.wake(now,mode,true,now)!=pass.deadline)return false;
    }
    return true;
}
// Drive the worker's capture deadline, classification, snapshot and shared
// presentation path with recorded 4K frames. Frame loading is outside the
// timed loop. The source copy stands in for capture, not publication.
void benchmarkRefresh(TestSuite& suite,TimedOcr& engine,const Str& tier){
    auto folder=suite.dir/L"v6-C07";
    std::vector<Fixture> sequence;
    for(int id:{46,51,57,62,67,72}){
        auto file=folder/(std::to_wstring(id)+L".png");
        if(!fs::exists(file)){suite.recordSkip(L"4K benchmark missing "+file.wstring());return;}
        sequence.push_back(replayFixture(file));
    }
    const auto& first=*sequence.front();
    {
        std::vector<OwnedFrame> menu;
        for(const auto& fixture:sequence)menu.push_back(scaled6(*fixture,1280));
        auto view=[](const OwnedFrame& image){
            return FrameView{{reinterpret_cast<const uint8_t*>(image.data.data()),image.data.size()*4},
                             1280,720,1280*4,4,PixelFormat::BGRA8888};
        };
        MobileEngine mobile({DisplayMode::AutoRoute});
        const auto epoch=Clock::now();
        bool settled=false;
        for(size_t i=0;i<=menu.size();++i){
            auto tick=mobile.ingestFrame(view(menu[i%menu.size()]),epoch+int(i)*200ms);
            if(tick.ticket){settled=tick.ui && i>=2 && i<=4;break;}
        }
        suite.test(settled,L"720p Exchange animation allows automatic UI OCR "+tier);
        int settledPairs=0;
        for(const auto& a:menu)for(const auto& b:menu){
            MobileEngine pair({DisplayMode::AutoRoute});
            auto firstTick=pair.ingestFrame(view(a),epoch);
            auto secondTick=pair.ingestFrame(view(b),epoch+200ms);
            auto due=pair.ingestFrame(view(a),epoch+400ms);
            settledPairs+=firstTick.ui && secondTick.ui && !secondTick.ticket && due.ui && due.needsOcr();
        }
        suite.test(settledPairs==36,L"720p Exchange ordered pairs settled in 400 ms "+
                   std::to_wstring(settledPairs)+L"/36 "+tier);
    }
    auto v=first.rect();
    Config opt;
    opt.bgRefresh=2;
    auto rows=engine.scan(first,v,opt,true).value();
    for(auto& row:rows)if(row.ko.empty())row.ko=L"테스트";
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    s.route=ScanRoute::Full;
    s.anchors.screen=screen8(first);
    bool skip=false;
    auto start=Clock::now();
    s.observeUi(first,v,s.anchors.screen,start,false,skip);
    s.anchors.ui.begin(first,s.anchors.screen,rows);
    s.initialized=s.anchors.showingUi=true;
    SceneRouter router;
    router.open(root/L"ocr_gpu");
    RefreshLayer layer;
    require(!rows.empty() && drawCached(layer,first,rows,opt),"Benchmark render failed");
    const auto* storage=layer.snapshot()->data.data();
    size_t copies=0;
    OwnedFrame buffer(first.w,first.h);
    FrameAnalysis analysis;
    std::vector<double> gaps,updates;
    std::mutex lock;
    std::condition_variable wake;
    std::unique_lock guard(lock);
    constexpr int polls=120;
    suite.test(captureDeadlines(1) && captureDeadlines(2),L"V8 deterministic refresh and analysis deadlines "+tier);
    auto last=Clock::now();
    const auto beganRun=last;
    int deadlineMisses=0,analyses=0;
    CaptureCadence cadence;
    for(int i=0;i<polls;++i){
        auto began=Clock::now();
        if(i)gaps.push_back(ms(last));
        last=began;
        auto pass=cadence.begin(began,opt.pollMs(i<polls/2),opt.bgRefresh);
        if(!pass.canCapture(began,paintReserve(v.w,v.h))){
            wake.wait_until(guard,pass.deadline,[]{return false;});
            continue;
        }
        const auto& input=*sequence[size_t(i)%sequence.size()];
        std::ranges::copy(input.data,buffer.data.begin());
        auto captured=analysis.borrow(buffer);
        auto now=Clock::now();
        if(pass.analyze){
            ++analyses;
            router.classify(captured,v);
            auto hash=screen8(captured);
            auto changed=s.anchors.observePanel(captured,captured.speechPanel(v));
            s.observeUi(captured,v,hash,now,changed,skip);
            s.anchors.screen=hash;
        }
        auto before=Clock::now();
        const auto deadline=liveRefreshDeadline(pass.deadline,before,captured.w,captured.h);
        if(auto frame=s.refreshFrame(layer,captured,false,began,deadline)){
            Reply reply{1,v,std::move(frame),false,true};
            copies+=reply.layer->data.data()!=storage;
            updates.push_back(ms(before));
        }
        auto finished=Clock::now();
        if(finished>pass.deadline){
            ++deadlineMisses;
            suite.logLine(std::format(L"4K late poll {} analyze={} capture+analysis={:.2f} refresh={:.2f} available={:.2f}",
                i,pass.analyze,std::chrono::duration<double,std::milli>(before-began).count(),
                std::chrono::duration<double,std::milli>(finished-before).count(),
                std::chrono::duration<double,std::milli>(pass.deadline-began).count()));
        }
        wake.wait_until(guard,cadence.wake(began,opt.bgRefresh,layer.ready(),layer.attemptedAt()),[]{return false;});
    }
    const double hz=1000.*double(updates.size())/ms(beganRun);
    auto stats=[](std::vector<double>& vals){
        if(vals.empty())return Str(L"no samples");
        std::ranges::sort(vals);
        double total=0;
        for(auto value:vals)total+=value;
        return std::to_wstring(total/double(vals.size()))+L"/"+
               std::to_wstring(vals[vals.size()*95/100])+L"/"+std::to_wstring(vals.back());
    };
    suite.logLine(L"BENCH  4K "+tier+L" 120 polls, avg/p95/max ms cadence "+stats(gaps)+
           L" refresh "+stats(updates)+L" publications "+std::to_wstring(updates.size())+
           L" Hz "+std::to_wstring(hz)+L" analyses "+std::to_wstring(analyses)+L" deadline misses "+std::to_wstring(deadlineMisses)+L" frame copies "+std::to_wstring(copies));
    suite.test(hz>=15. && hz<=1000./33.,L"V8 measured 4K publication frequency "+tier);
    suite.test(v.w==3840 && v.h==2160 && analyses>0 && analyses<polls && copies==0 && !deadlineMisses && gaps[gaps.size()/2]<45.,
               L"V8 P1-2 sustained animated 4K cadence and shared publication "+tier);
}
}
