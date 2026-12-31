#pragma once
#include "ocr.h"
#include "config.h"
#include "glossary.h"
#include "render.h"
#include "hud_geometry.h"
#include <map>

namespace md {
class ReplayFrames;
inline bool strictTests(){
    // The required buffer length includes the terminator. Any nonempty
    // value, including "0", enables strict mode (docs/development.md).
    return GetEnvironmentVariableW(L"MADODRA_STRICT_TESTS",nullptr,0)>1;
}
std::vector<Path> waveFrames(std::wstring_view name,int seconds,int count);
struct Sweeps8;
// Test-only instrumentation. Every call still goes directly to the real
// engine, including repeated scans that exercise its reuse counters.
struct TimedOcr final : Ocr {
    void prepare(const Str&,const Path& directory=root/L"ocr_gpu",const Str& model=L"auto");
    Result<Blocks> scan(const Frame&,Rect,const Config&,bool,bool skills=false,NarrationScan mode=NarrationScan::Auto);
    static void report();
};
inline Str replayGpu(){
    wchar_t backend[128]{};
    auto length=GetEnvironmentVariableW(L"MADODRA_TEST_OCR",backend,128);
    return length && length<128?backend:L"auto";
}
struct TestSuite {
private:
    // The foreground suite owns these until tests() returns, before COM
    // teardown. Independent CPU jobs have their own empty TestSuite.
    std::map<std::pair<Str,Str>,TimedOcr> engines;
public:
    TimedOcr& preparedOcr(const Str& backend,const Str& model=L"auto");
    std::vector<Str> filters;
    bool selected(std::wstring_view name) const;
    bool requested(std::wstring_view name) const;
    // One writer per suite. Slots reserved for deferred scale checks are
    // filled on the owning thread after both OCR tiers have supplied rows.
    std::vector<Str> testLines;
    std::function<void(const std::function<void()>&)> afterBench;
    void logLine(Str line){testLines.push_back(std::move(line));}
    size_t reserveChecks(size_t count){
        size_t index=testLines.size();
        testLines.resize(index+count);
        return index;
    }
    int pass=0,fail=0,skipped=0;
    void recordSkip(const Str& reason){
        ++skipped;
        logLine(L"SKIP  "+reason);
    }
    bool hasFixture(const Path& path){
        if(fs::exists(path))return true;
        recordSkip(L"Missing fixture / "+path.wstring());
        return false;
    }
    bool replayInputs(std::initializer_list<Path> required);
    Str reviewedTerms();
    bool failed(bool strict)const{return fail || (strict && skipped);}
    Path dir = root / L"qa", scratch = dir / std::to_wstring(GetCurrentProcessId());
    Config cfg, copy;
    Path cfgPath = scratch / L"config.json";

    void testAt(size_t index,bool good,const Str& label){
        require(testLines.at(index).empty(),"Duplicate assertion slot");
        if (good)
            ++pass;
        else
            ++fail;
        testLines[index]=(good ? L"PASS  " : L"FAIL  ") + label;
    }
    void test(bool good,const Str& label){
        testAt(reserveChecks(1),good,label);
    }

    void routing();
    void workerRegressions();
    void battleRefresh();
    void battleReferenceExclusivity();
    void storyShort();
    void windowsReplay();
    void clipRegressions();
    void sceneModel();
    void storage();
    void external();
    void diagnostics();
    void workerModelSwitch();
    void requests();
    void controller();
    void downloader();
    void updater();
    void obs();
    void timing();
    void snapshots();
    void overlay();
    void rubyGuards();
    void ocr();
    void video(TimedOcr&);
    void video4();
    void video5();
    bool video6(TimedOcr&); // true if the per-tier soak checks were invoked
    void video7();
    void video7(TimedOcr&,const Str&,ReplayFrames&);
    void v7Units();
    void video8();
    void video8Units();
    void soak8();
    void pvp9();
    void refactor();
    void video8Frames();
    void video8Popup(Sweeps8&,TimedOcr&,const Str&,const Str&,const Frame&,const Blocks&);
    void soak(TimedOcr&,const Str&,ReplayFrames&);
    void video5Frames(TimedOcr&);
    void replay5(TimedOcr&);
    void replayStory6(TimedOcr&,const Str&,ReplayFrames&);
    void auditV4();
    void finalFrames(TimedOcr&);
    void video4Frames(TimedOcr&);
    void bubbleReplay(TimedOcr&);
    void winrtOcr();
    void ocrFixtures();
};

bool coveredGlyphs(const Frame& source,const Frame& layer,Rect area);
int tests(std::span<const Str>);
}
