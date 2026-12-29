#pragma once
#include "ocr.h"
#include "translation.h"
#include "glossary.h"
#include "render.h"
#include "hud_geometry.h"

namespace md {
class ReplayFrames;
struct TestSuite {
    std::vector<Str> filters;
    bool selected(std::wstring_view name) const;
    bool requested(std::wstring_view name) const;
    int pass=0,fail=0,skipped=0;
    void recordSkip(const Str& reason){
        ++skipped;
        output(L"SKIP  "+reason);
    }
    bool hasFixture(const Path& path){
        if(fs::exists(path))return true;
        recordSkip(L"Missing fixture / "+path.wstring());
        return false;
    }
    bool failed(bool strict)const{return fail || (strict && skipped);}
    Path dir = root / L"qa", scratch = dir / std::to_wstring(GetCurrentProcessId());
    Config cfg, copy;
    Path cfgPath = scratch / L"config.json";

    void test(bool good, const Str& label) {
        if (good)
            ++pass;
        else
            ++fail;
        output((good ? L"PASS  " : L"FAIL  ") + label);
    }

    void routing();
    void workerRegressions();
    void battleRefresh();
    void clipRegressions();
    void sceneModel();
    void storage();
    void diagnostics();
    void workerModelSwitch();
    void requests();
    void controller();
    void downloader();
    void timing();
    void snapshots();
    void overlay();
    void ocr();
    void video(Ocr&);
    void video4();
    void video5();
    bool video6(Ocr&); // true if the per-tier soak checks were invoked
    void video7(Ocr&);
    void video7(Ocr&,const Str&,ReplayFrames&);
    void v7Units();
    void video8();
    void video8Units();
    void soak8();
    void refactor();
    void video8Frames();
    void video8Popup(Ocr&,const Str&,const Str&,const Frame&,const Blocks&);
    void soak(Ocr&,const Str&,ReplayFrames&);
    void video5Frames(Ocr&);
    void replay5(Ocr&);
    void replayStory6(Ocr&,const Str&,ReplayFrames&);
    void auditV4();
    void finalFrames(Ocr&);
    void video4Frames(Ocr&);
    void bubbleReplay(Ocr&);
    void winrtOcr();
    void ocrFixtures();
};

bool coveredGlyphs(const Frame& source,const Frame& layer,Rect area);
int tests(std::span<const Str>);
}
