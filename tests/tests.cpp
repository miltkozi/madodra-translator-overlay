#include "tests.h"
#include "test_frames.h"
#include "text_raster.h"
#include <iomanip>
#include <bcrypt.h>
#include "updater.h"

namespace md {
namespace {
struct SuiteEntry {
    std::wstring_view name;
    void (TestSuite::*run)();
    bool independent=false;
};
constexpr SuiteEntry suites[]{
    {L"external",&TestSuite::external},
    {L"diagnostics",&TestSuite::diagnostics},
    {L"sceneModel",&TestSuite::sceneModel},
    {L"routing",&TestSuite::routing,true},
    {L"workerRegressions",&TestSuite::workerRegressions,true},
    {L"battleRefresh",&TestSuite::battleRefresh,true},
    {L"battleReferenceExclusivity",&TestSuite::battleReferenceExclusivity,true},
    {L"storyShort",&TestSuite::storyShort},
    {L"windowsReplay",&TestSuite::windowsReplay},
    {L"clipRegressions",&TestSuite::clipRegressions,true},
    {L"timing",&TestSuite::timing,true},
    {L"video4",&TestSuite::video4,true},
    {L"video5",&TestSuite::video5,true},
    {L"auditV4",&TestSuite::auditV4,true},
    {L"controller",&TestSuite::controller},
    {L"downloader",&TestSuite::downloader},
    {L"updater",&TestSuite::updater},
    {L"obs",&TestSuite::obs},
    {L"storage",&TestSuite::storage},
    {L"requests",&TestSuite::requests},
    {L"v7Units",&TestSuite::v7Units,true},
    {L"video8",&TestSuite::video8},
    {L"soak8",&TestSuite::soak8},
    {L"pvp9",&TestSuite::pvp9},
    {L"snapshots",&TestSuite::snapshots},
    {L"overlay",&TestSuite::overlay},
    {L"refactor",&TestSuite::refactor,true},
    {L"ocr",&TestSuite::ocr},
    {L"winrtOcr",&TestSuite::winrtOcr},
};
constexpr std::wstring_view parts[]{
    L"updater.audit",L"ocr.video6",L"ocr.video7",L"ocr.soak",L"video8.player",L"video8.acquire",L"video8.mouse",L"video8.bench"
};

bool addFilters(TestSuite& suite,std::wstring_view tokens){
    for(;;){
        auto sep=tokens.find(L',');
        auto name=tokens.substr(0,sep);
        // Focused test groups implemented in tests_model.cpp.
        if(name==L"battle"){
            suite.filters.emplace_back(L"battleRefresh");
            suite.filters.emplace_back(L"battleReferenceExclusivity");
            name=L"windowsReplay";
        }
        if(name==L"clips")name=L"clipRegressions";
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

// The tracked source and the reviewed release digest must agree even
// when there is no local installation or packaged desktop glossary.
static bool matchesTerms(const Path& file,const Str& terms,bool required){
    if(!fs::exists(file))return !required;
    return fs::is_regular_file(file) && readFile(file)==terms;
}
Str TestSuite::reviewedTerms(){
    auto source=root/L"android/app/src/main/assets"/glossaryRelative;
    std::ifstream input(source,std::ios::binary);
    require(input.good(),"Missing tracked glossary");
    std::string bytes{std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
    require(!bytes.empty() && bytes.size()<=MAXDWORD,"Invalid tracked glossary");
    std::array<uint8_t,32> hash{};
    check_hresult(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(bytes.data()),
                             DWORD(bytes.size()),hash.data(),DWORD(hash.size())));
    Str hex;
    for(auto byte:hash)hex+=std::format(L"{:02x}",byte);
    auto expected=parseSha256Sums(readFile(root/L"scripts/release-inputs.sha256"),L"fast/glossaries/madoka_exedra.txt");
    auto terms=decodeUtf8(bytes);
    test(hex==expected && matchesTerms(root/glossaryRelative,terms,false),L"Tracked glossary matches release SHA-256 and packaged copy if present");
    if(strictTests() || fs::exists(glossary))
        test(matchesTerms(glossary,terms,true),L"Installed runtime glossary matches tracked source");
    auto absent=scratch/L"absent-runtime"/glossaryRelative;
    test(matchesTerms(absent,terms,false) && !matchesTerms(absent,terms,true),
         L"Only non-strict runs permit an absent local runtime glossary");
    return terms;
}

// An entirely fixture-free checkout can still run the synthetic tests.
// A partial installation, including an empty directory, is a failed check.
bool TestSuite::replayInputs(std::initializer_list<Path> required){
    if(!strictTests() && std::ranges::none_of(
        std::array{dir/L"vid_204116",dir/L"vid_021037",dir/L"vid_story6",dir/L"v5-replay",dir/L"v4-final",
                   dir/L"final-signoff",root/L"refs/jp",root/L"refs/video",root/L"build/qa/v8-soak",root/L"build/qa/wave34"},
        [](const Path& path){return fs::exists(path);})){
        recordSkip(L"Replay fixtures not installed / "+required.begin()->filename().wstring());
        return false;
    }
    bool available=true;
    for(const auto& path:required)if(!fs::exists(path) || fs::is_empty(path)){
        test(false,L"Missing or empty replay input / "+path.lexically_relative(root).wstring());
        available=false;
    }
    return available;
}

int tests(std::span<const Str> args) {
    ScopedWicReadback readback(GetEnvironmentVariableW(L"MADODRA_TEST_WIC_READBACK",nullptr,0)>0);
    if(args.size()==1 && args.front()==L"--list"){
        for(auto& suite:suites)output(Str(suite.name));
        for(auto part:parts)output(Str(part));
        output(L"model (storage,requests)");
        output(L"battle (battleRefresh,battleReferenceExclusivity,windowsReplay)");
        output(L"clips (clipRegressions)");
        return 0;
    }
    // Use the checkout as the fixture root for a normal Ninja build.
    // A standalone executable in an isolated tree retains its own root.
    if(root.filename()==L"build" && fs::is_regular_file(root.parent_path()/L"tests/tests.cpp"))
        root=root.parent_path();
    if(strictTests()){
        wchar_t value[6]{};
        auto length=GetEnvironmentVariableW(L"MADODRA_STRICT_TESTS",value,DWORD(std::size(value)));
        std::wstring_view setting=length<std::size(value)?std::wstring_view(value):std::wstring_view{};
        output(L"MADODRA_STRICT_TESTS="+Str(setting==L"1" || setting==L"true" || setting==L"0"?setting:L"enabled"));
    }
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
    struct ResultRow {
        std::vector<Str> testLines;
        double seconds{};
        int pass{},fail{},skipped{};
    };
    std::array<ResultRow,std::size(suites)> rows;
    auto run=[&](size_t index,TestSuite& local,auto fn){
        int pass=local.pass,fail=local.fail,skip=local.skipped;
        auto start=Clock::now();
        try{fn();}
        catch(...){
            rows[index].testLines=std::move(local.testLines);
            throw std::runtime_error(utf(Str(controls?L"coverage-control":suites[index].name)+L" / "+errorText()));
        }
        rows[index]={std::move(local.testLines),ms(start)/1000,local.pass-pass,local.fail-fail,local.skipped-skip};
        local.testLines.clear();
    };
    auto runSelected=[&]{
        if(controls){
            // Run the original negative-control entry points directly, so the
            // top-level OCR runtime guard cannot hide missing legacy fixtures.
            run(0,suite,[&]{
                TimedOcr engine;
                suite.bubbleReplay(engine);
                suite.clipRegressions();
                suite.finalFrames(engine);
                suite.video8Frames();
            });
            return;
        }
        // Prefer the long serial soak. With a narrower filter, use OCR
        // or the part of video8 following the final exclusive benchmark.
        auto partner=suite.requested(L"soak8")?L"soak8":suite.requested(L"ocr")?L"ocr":
                     (suite.selected(L"video8") || suite.selected(L"video8.acquire"))?L"video8":L"";
        std::vector<size_t> jobs;
        for(size_t i=0;i<rows.size();++i)
            if(*partner && suites[i].independent && suite.requested(suites[i].name))jobs.push_back(i);
        auto cpu=[&](size_t j){
            auto i=jobs[j];
            TestSuite child;
            child.filters=suite.filters;
            child.scratch/=suites[i].name;
            child.cfgPath=child.scratch/L"config.json";
            fs::create_directories(child.scratch);
            child.cfg.save(child.cfgPath);
            child.copy.load(child.cfgPath);
            run(i,child,[&]{(child.*suites[i].run)();});
        };
        for(size_t i=0;i<rows.size();++i){
            const auto& entry=suites[i];
            if(!suite.requested(entry.name) || (*partner && entry.independent))continue;
            auto main=[&]{run(i,suite,[&]{(suite.*entry.run)();});};
            if(entry.name!=partner || jobs.empty())main();
            else if(entry.name==L"video8"){
                // No work may run before both measured cadence loops finish.
                bool launched=false;
                suite.afterBench=[&](const auto& sweep){launched=true;overlapSuites(jobs.size(),cpu,sweep);};
                main();
                suite.afterBench={};
                if(!launched)overlapSuites(jobs.size(),cpu,[]{});
            }else overlapSuites(jobs.size(),cpu,main);
        }
        for(auto i:jobs){
            suite.pass+=rows[i].pass;
            suite.fail+=rows[i].fail;
            suite.skipped+=rows[i].skipped;
        }
    };
    try{runSelected();}
    catch(...){
        // Workers have joined. Keep suite order and omit only reserved
        // slots whose deferred checks never completed.
        for(const auto& row:rows)
            for(const auto& line:row.testLines)if(!line.empty())output(line);
        throw;
    }
    for(size_t i=0;i<rows.size();++i){
        if(controls?i!=0:!suite.requested(suites[i].name))continue;
        const auto& result=rows[i];
        for(auto& line:result.testLines){
            require(!line.empty(),"Unfilled assertion slot");
            output(line);
        }
        auto name=controls?std::wstring_view(L"coverage-control"):suites[i].name;
        timing<<L"\n"<<std::left<<std::setw(21)<<name<<std::right<<std::setw(8)<<result.seconds
              <<std::setw(8)<<result.pass<<std::setw(8)<<result.fail<<std::setw(9)<<result.skipped;
    }
    clearFixtures();
    reportScaleParity();
    TimedOcr::report();
    output(timing.str());
    output(std::to_wstring(suite.pass)+L" passed, "+std::to_wstring(suite.fail)+L" failed, "+
           std::to_wstring(suite.skipped)+L" skipped");
    return suite.failed(strictTests())?1:0;
}
}
