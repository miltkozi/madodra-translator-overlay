#pragma once
#include "ui_layout.h"
namespace md {
void halfRow(const UINT32*, const UINT32*, std::span<UINT32>);
void repair(Str&,bool);
void repairSpeaker(Str&);
void recoverUnknownSpeaker(const Frame&,Rect,Rect,Blocks&);
bool unknownSpeaker(std::wstring_view);
bool latinSpeaker(std::wstring_view);
bool subtitleCandidate(const Frame&,Rect,const Block&);
void repairDialogue(Str&);
bool unclosedDialogue(std::wstring_view);
void repairLabel(Str&);
void repairEpisode(Str&);
bool numberedEpisode(std::wstring_view);
void repairSkillCost(Str&);
void applyHudCaptions(const Frame&,Rect,Blocks&,bool skills);
void finishUi(const Frame&,Rect,Blocks&,bool skills);
bool cleanUiLine(Block&,float confidence=1,Rect view={},bool battle=false);
Blocks narration(Blocks,Rect);
using ReadRegion=std::function<Blocks(const Frame&,Rect)>;
void recoverRubyKana(const Frame&,Rect,Blocks&,const ReadRegion&);
Blocks readNarration(const Frame&,Rect,const ReadRegion&);
bool knownUiTerm(const Str&);
bool remainingCount(std::wstring_view);
std::vector<Rect> barrierSlots(const Frame&,Rect);
void recoverUiRegions(const Frame&,Rect,Blocks&,const ReadRegion&);
bool rankHeading(const Block&,Rect);
bool rankDescription(const Block&,Rect);
void arrangeUi(const Frame&,Rect,Blocks&);
void filterForeground(const Frame&,Rect,Blocks&);
}
