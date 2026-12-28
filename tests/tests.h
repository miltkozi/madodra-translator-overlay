#pragma once
#include "app_controller.h"
#include "ui_ocr.h"
#include <fstream>

namespace md {
struct TestSuite {
    int pass = 0, fail = 0;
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
    void workerModelSwitch();
    void requests();
    void controller();
    void timing();
    void snapshots();
    void overlay();
    void ocr();
    void video(Ocr&);
    void video4();
    void video5();
    void video6(Ocr&);
    void video7(Ocr&);
    void video7(Ocr&,const Str&);
    void v7Units();
    void soak(Ocr&,const Str&);
    void video5Frames(Ocr&);
    void replay5(Ocr&);
    void replayStory6(Ocr&,const Str&);
    void auditV4();
    void finalFrames(Ocr&);
    void video4Frames(Ocr&);
    void bubbleReplay(Ocr&);
    void winrtOcr();
};

Frame scaled6(const Frame&,int);
bool coveredGlyphs(const Frame& source,const Frame& layer,Rect area);
int tests();
}
