#pragma once
#include "ui_layout.h"
namespace md {
void halfRow(const UINT32*, const UINT32*, std::span<UINT32>);
void repair(Str&,bool);
void repairSpeaker(Str&);
void repairDialogue(Str&);
void repairLabel(Str&);
void applyHudCaptions(const Frame&,Rect,Blocks&,bool skills);
void finishUi(const Frame&,Rect,Blocks&,bool skills);
bool cleanUiLine(Block&,float confidence=1,Rect view={},bool battle=false);
Blocks narration(Blocks,Rect);
bool knownUiTerm(const Str&);
void arrangeUi(const Frame&,Rect,Blocks&);
void filterForeground(const Frame&,Rect,Blocks&);
}
