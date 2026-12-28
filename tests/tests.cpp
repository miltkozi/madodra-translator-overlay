#include "tests.h"

namespace md {
int tests() {
    TestSuite suite;
    fs::create_directories(suite.scratch);
    suite.cfg.save(suite.cfgPath);
    suite.copy.load(suite.cfgPath);
    suite.sceneModel();
    suite.routing();
    suite.workerRegressions();
    suite.battleRefresh();
    suite.clipRegressions();
    suite.timing();
    suite.video4();
    suite.video5();
    suite.auditV4();
    suite.controller();
    suite.storage();
    suite.requests();
    suite.v7Units();
    suite.video8();
    suite.snapshots();
    suite.overlay();
    suite.ocr();
    suite.winrtOcr();
    output(std::to_wstring(suite.pass)+L" passed, "+std::to_wstring(suite.fail)+L" failed, "+
           std::to_wstring(suite.skipped)+L" skipped");
    return suite.failed(GetEnvironmentVariableW(L"MADODRA_STRICT_TESTS",nullptr,0)>0)?1:0;
}
}
