#include "frame_observations.h"
#include "app_controller.h"
#include "video8.h"

namespace md {
// Drive the worker's capture deadline, classification, snapshot and shared
// presentation path with recorded 4K frames. Frame loading is outside the
// timed loop. The source copy stands in for capture, not publication.
void benchmarkRefresh(TestSuite& suite,Ocr& engine,const Str& tier){
    auto folder=suite.dir/L"v6-C07";
    std::vector<Fixture> sequence;
    for(int id:{46,51,57,62,67,72}){
        auto file=folder/(std::to_wstring(id)+L".png");
        if(!fs::exists(file)){suite.recordSkip(L"4K benchmark missing "+file.wstring());return;}
        sequence.push_back(replayFixture(file));
    }
    const auto& first=*sequence.front();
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
    Frame buffer(first.w,first.h);
    FrameAnalysis analysis;
    std::vector<double> gaps,updates;
    std::mutex lock;
    std::condition_variable wake;
    std::unique_lock guard(lock);
    constexpr int polls=120;
    auto last=Clock::now();
    int deadlineMisses=0;
    for(int i=0;i<polls;++i){
        auto began=Clock::now();
        if(i)gaps.push_back(ms(last));
        last=began;
        auto deadline=captureDeadline(began,opt.pollMs(true));
        const auto& input=*sequence[size_t(i)%sequence.size()];
        std::ranges::copy(input.data,buffer.data.begin());
        auto captured=analysis.borrow(buffer);
        auto now=Clock::now();
        router.classify(captured,v);
        auto hash=screen8(captured);
        auto changed=s.anchors.observePanel(captured,captured.speechPanel(v));
        s.observeUi(captured,v,hash,now,changed,skip);
        s.anchors.screen=hash;
        auto before=Clock::now();
        if(auto frame=s.refreshFrame(layer,captured,false,now,deadline)){
            Reply reply{1,v,std::move(frame),false,true};
            copies+=reply.layer->data.data()!=storage;
            updates.push_back(ms(before));
        }
        deadlineMisses+=Clock::now()>deadline;
        wake.wait_until(guard,deadline,[]{return false;});
    }
    auto stats=[](std::vector<double>& vals){
        if(vals.empty())return Str(L"no samples");
        std::ranges::sort(vals);
        double total=0;
        for(auto value:vals)total+=value;
        return std::to_wstring(total/double(vals.size()))+L"/"+
               std::to_wstring(vals[vals.size()*95/100])+L"/"+std::to_wstring(vals.back());
    };
    output(L"BENCH  4K "+tier+L" 120 polls, avg/p95/max ms cadence "+stats(gaps)+
           L" refresh "+stats(updates)+L" publications "+std::to_wstring(updates.size())+
           L" deadline misses "+std::to_wstring(deadlineMisses)+L" frame copies "+std::to_wstring(copies));
    suite.test(v.w==3840 && v.h==2160 && copies==0 && updates.size()>=15 && gaps[gaps.size()/2]<45.,
               L"V8 P1-2 sustained animated 4K cadence and shared publication "+tier);
}
}
