#pragma once
#include "ui_layout.h"
namespace md {
void halfRow(const UINT32*, const UINT32*, std::span<UINT32>);
void repair(Str&,bool);
bool cleanUiLine(Block&,float confidence=1,Rect view={},bool battle=false);
Blocks narration(Blocks,Rect);
bool knownUiTerm(const Str&);
void arrangeUi(const Frame&,Rect,Blocks&);
void filterForeground(const Frame&,Rect,Blocks&);
}
