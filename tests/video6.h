#pragma once
#include "tests.h"
#include "test_frames.h"
#include "scan_state.h"
#include "ui_ocr.h"

namespace md {
Fixture load6(const Path&,const Str&);
bool hasLimit(const Blocks&);
bool contains6(const Blocks&,std::wstring_view);
void primeMenu(ScanState&,const Frame&,const Blocks&);
bool menuTick(ScanState&,const Frame&);
void auditProjectionBounds(TestSuite&);
void auditPlates(TestSuite&,const Path&);
void auditNoticeEdges(TestSuite&,const Path&);
void auditRuby(TestSuite&,const Frame&,Blocks,const Str&);
void auditSmallViews(TestSuite&,const Path&);
void auditText(TestSuite&);
void replayMenu(TestSuite&,TimedOcr&,const Str&,bool,ReplayFrames&);
}
