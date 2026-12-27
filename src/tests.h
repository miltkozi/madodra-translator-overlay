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
    void requests();
    void controller();
    void timing();
    void snapshots();
    void overlay();
    void ocr();
    void video(Ocr&);
    void video4();
    void auditV4();
    void finalFrames(Ocr&);
    void video4Frames(Ocr&);
    void bubbleReplay(Ocr&);
    void winrtOcr();
};

int tests();
}
