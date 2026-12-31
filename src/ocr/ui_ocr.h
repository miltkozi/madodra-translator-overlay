#pragma once
#include "scene_router.h"
#include "ocr_text.h"
#include "glossary.h"
#include "cache.h"
namespace md {
inline bool allowNarration(NarrationScan mode,const Frame& frame,Rect view) {
    return mode==NarrationScan::Confirmed ||
           (mode==NarrationScan::Auto && SceneRouter::anchors(frame,view)==SceneKind::Story);
}
void appendDetection(const Frame&,Blocks&,Rect,Str,float,bool ui,bool battle);
void joinStory(Block&,const Block&);
Str rubyBaseline(std::wstring_view);
Str restoreRuby(std::wstring_view retry,std::initializer_list<std::wstring_view> originals);
bool completeDialogueTail(Block&,const Block&);
bool recoverSplitDialogue(Block& left,const Block& right,Blocks& wider);
int fittedGlyphWidth(std::wstring_view,int pitch,int percent,int available);
void normalizeLabel(Block&,Rect view);
void finishOcr(const Frame&,Rect,const LayoutConfig&,bool ui,bool skills,bool winOcr,Blocks&);
bool selectStory(const Frame&,Rect,const LayoutConfig&,Rect speaker,Blocks&,std::optional<Block>&,std::optional<Block>&);
void halfRow(const uint32_t*, const uint32_t*, std::span<uint32_t>);
void repair(Str&,bool);
void repairSpeaker(Str&);
void recoverUnknownSpeaker(const Frame&,Rect,Rect,Blocks&);
bool unknownSpeaker(std::wstring_view);
bool latinSpeaker(std::wstring_view);
inline bool validStoryHeight(Rect line,Rect view){
    return line.h>=view.h/60 && line.h<=view.h/12;
}
bool subtitleCandidate(const Frame&,Rect,const Block&);
void repairDialogue(Str&);
bool unclosedDialogue(std::wstring_view);
void repairLabel(Str&);
void repairEpisode(Str&);
bool numberedEpisode(std::wstring_view);
void repairSkillCost(Str&);
void applyHudCaptions(const Frame&,Rect,Blocks&,bool skills);
void finishUi(const Frame&,Rect,Blocks&,bool skills);
void fitBattleAction(Block&,Rect);
bool cleanUiLine(Block&,float confidence=1,Rect view={},bool battle=false);
Blocks joinNarration(Blocks);
Blocks narration(Blocks,Rect,const Frame* frame=nullptr);
// Share the contrast transform between the OCR mask and raw-frame ink checks.
inline int narrationInkLevel(uint32_t pixel,bool black){
    int level=black && coloredInk(pixel)
        ?std::max({int(pixel>>16&255),int(pixel>>8&255),int(pixel&255)}):luminance(pixel);
    return std::clamp((level-(black?84:128))*3,0,255);
}
Rect rubyInkRows(const Frame&,Rect,bool blackNarration=false);
bool rubyInkFits(Rect upper,Rect lower);
using ReadRegion=std::function<Blocks(const Frame&,Rect)>;
void recoverRubyKana(const Frame&,Rect,Blocks&,const ReadRegion&);
Blocks readNarration(const Frame&,Rect,const ReadRegion&);
Blocks storyGuides(const Frame&, Rect, Cache* = nullptr,const TranslationKeys& keys={});
bool remainingCount(std::wstring_view);
std::vector<Rect> barrierSlots(const Frame&,Rect);
void recoverTower(const Frame&,Rect,Blocks&,const ReadRegion&);
void recoverUiRegions(const Frame&,Rect,Blocks&,const ReadRegion&,bool hasConfidence=true);
bool rankHeading(const Block&,Rect);
bool rankDescription(const Block&,Rect);
void arrangeUi(const Frame&,Rect,Blocks&);
void filterForeground(const Frame&,Rect,Blocks&);
}
