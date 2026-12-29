#include "tests.h"
#include "test_frames.h"
#include "text_raster.h"
#include <iomanip>

namespace md {
namespace {
struct SuiteEntry {
    std::wstring_view name;
    void (TestSuite::*run)();
};
constexpr SuiteEntry suites[]{
    {L"diagnostics",&TestSuite::diagnostics},
    {L"sceneModel",&TestSuite::sceneModel},
    {L"routing",&TestSuite::routing},
    {L"workerRegressions",&TestSuite::workerRegressions},
    {L"battleRefresh",&TestSuite::battleRefresh},
    {L"clipRegressions",&TestSuite::clipRegressions},
    {L"timing",&TestSuite::timing},
    {L"video4",&TestSuite::video4},
    {L"video5",&TestSuite::video5},
    {L"auditV4",&TestSuite::auditV4},
    {L"controller",&TestSuite::controller},
    {L"downloader",&TestSuite::downloader},
    {L"storage",&TestSuite::storage},
    {L"requests",&TestSuite::requests},
    {L"v7Units",&TestSuite::v7Units},
    {L"video8",&TestSuite::video8},
    {L"soak8",&TestSuite::soak8},
    {L"snapshots",&TestSuite::snapshots},
    {L"overlay",&TestSuite::overlay},
    {L"refactor",&TestSuite::refactor},
    {L"ocr",&TestSuite::ocr},
    {L"winrtOcr",&TestSuite::winrtOcr},
};
constexpr std::wstring_view parts[]{
    L"ocr.video6",L"ocr.video7",L"ocr.soak",L"video8.player",L"video8.acquire",L"video8.mouse",L"video8.bench"
};

bool addFilters(TestSuite& suite,std::wstring_view tokens){
    for(;;){
        auto sep=tokens.find(L',');
        auto name=tokens.substr(0,sep);
        // Focused test groups implemented in tests_model.cpp.
        if(name==L"model"){
            suite.filters.emplace_back(L"storage");
            name=L"requests";
        }
        if(std::ranges::find(suites,name,&SuiteEntry::name)==std::end(suites) &&
           std::ranges::find(parts,name)==std::end(parts))return false;
        suite.filters.emplace_back(name);
        if(sep==tokens.npos)return true;
        tokens.remove_prefix(sep+1);
    }
}
}

bool TestSuite::selected(std::wstring_view name) const {
    return filters.empty() || std::ranges::find(filters,name)!=filters.end();
}
bool TestSuite::requested(std::wstring_view name) const {
    return selected(name) || std::ranges::any_of(filters,[&](const Str& filter){
        return filter.starts_with(name) && filter.size()>name.size() && filter[name.size()]==L'.';
    });
}

int tests(std::span<const Str> args) {
    ScopedWicReadback readback(GetEnvironmentVariableW(L"MADODRA_TEST_WIC_READBACK",nullptr,0)>0);
    if(args.size()==1 && args.front()==L"--list"){
        for(auto& suite:suites)output(Str(suite.name));
        for(auto part:parts)output(Str(part));
        output(L"model (storage,requests)");
        return 0;
    }
    // Use the checkout as the fixture root for a normal Ninja build.
    // A standalone executable in an isolated tree retains its own root.
    if(root.filename()==L"build" && fs::is_regular_file(root.parent_path()/L"tests/tests.cpp"))
        root=root.parent_path();
    TestSuite suite;
    bool controls=args.size()==1 && args.front()==L"--coverage-control";
    if(!controls)for(size_t i=0;i<args.size();i+=2){
        if(args[i]!=L"--filter" || i+1==args.size() || !addFilters(suite,args[i+1])){
            output(L"Invalid suite selection. Use --self-test --list or --self-test --filter <name>[,<name>...]");
            return 1;
        }
    }
    if(!args.empty())output(L"PARTIAL  Selected checks only. Full verification requires bare --self-test.");
    fs::create_directories(suite.scratch);
    suite.cfg.save(suite.cfgPath);
    suite.copy.load(suite.cfgPath);
    std::wostringstream timing;
    timing<<L"SUITE                 seconds  passed  failed  skipped"<<std::fixed<<std::setprecision(3);
    auto run=[&](std::wstring_view name,auto fn){
        int pass=suite.pass,fail=suite.fail,skip=suite.skipped;
        auto start=Clock::now();
        fn();
        timing<<L"\n"<<std::left<<std::setw(21)<<name<<std::right<<std::setw(8)<<ms(start)/1000
              <<std::setw(8)<<suite.pass-pass<<std::setw(8)<<suite.fail-fail<<std::setw(9)<<suite.skipped-skip;
    };
    if(controls){
        // Run the original negative-control entry points directly, so the
        // top-level OCR runtime guard cannot hide missing legacy fixtures.
        run(L"coverage-control",[&]{
            Ocr engine;
            suite.bubbleReplay(engine);
            suite.clipRegressions();
            suite.finalFrames(engine);
            suite.video8Frames();
        });
    }else for(const auto& entry:suites)if(suite.requested(entry.name)){
        run(entry.name,[&]{(suite.*entry.run)();});
    }
    clearFixtures();
    reportScaleParity();
    output(timing.str());
    output(std::to_wstring(suite.pass)+L" passed, "+std::to_wstring(suite.fail)+L" failed, "+
           std::to_wstring(suite.skipped)+L" skipped");
    return suite.failed(GetEnvironmentVariableW(L"MADODRA_STRICT_TESTS",nullptr,0)>0)?1:0;
}
}
