#pragma once
#include "ui_text_detail.h"

namespace md {
// Quest recovery also runs before arrangeUi in the regional OCR pass.
std::wstring_view defaultPartyNumber(std::wstring_view);
Rect missingQuestPartyName(const Frame&,Rect,const Blocks&);

namespace ui_detail {
#if defined(__ELF__) && defined(__GNUC__)
#pragma GCC visibility push(hidden)
#endif

// Shared by the return arrow and quest column detectors.
int verticalRule(const Frame&,Rect search,int low,int high,int required=14);

void skillCardRows(Rect view,Blocks&);
void stripTowerDiagram(Rect view,Rect panel,Blocks&);
void batchSkipCaptions(Rect view,bool close,Blocks&);
void headerArrowCaption(const Frame&,Block&,Rect view);
void cardCaptions(Block&,Rect view,bool unions,bool raid);
void eventBonus(Block&,Rect view);
void recoverTowerKana(const Frame&,Rect panel,Block&);

struct QuestColumns { int divider; Rect partyCell; };
QuestColumns questColumns(const Frame&,Rect storyView,const Blocks&);
bool carouselLayout(const Blocks&,Rect view);
void questRowCaption(const Frame&,Block&,Rect storyView,QuestColumns,bool carousel,const Blocks&);
void partyCaption(Block&,Rect storyView,int divider);

void assembleGachaBanner(Rect view,bool touchGacha,Blocks&);
void alignExchangeRows(const Frame&,Rect view,Blocks&);

void statCaption(Block&,Rect view);
void joinInlineNumbers(Blocks&);
bool rejectOrFitStatus(const Frame&,Block&);

#if defined(__ELF__) && defined(__GNUC__)
#pragma GCC visibility pop
#endif
}
}
