#include "scan_state.h"
#include "ui_ocr.h"
#include "madodra_text_rules.h"

namespace md {
namespace {
// Recognize mutually exclusive page anchors in the same OCR snapshot.
// The unselected Shop icon is an ordinary part of the Home navigation bar.
bool mixedPages(const Blocks& rows,Rect v,const Foreground& front){
    int home=0,periods=0;
    bool legal=false,offer=false,exchange=false,modal=false,stock=false;
    for(const auto& b:rows){
        const auto& text=b.ja;
        if(inside(b.box,hud::navigation.pixels(v))){
            home+=textRules::matches(text,textRules::homeLinks);
            legal|=textRules::containsAny(text,textRules::legal);
        }
        offer|=inside(b.box,hud::shopOffer.pixels(v)) &&
                (textRules::containsAny(text,textRules::offers));
        exchange|=text.contains(L"交換所") && inside(b.box,hud::exchangeTitle.pixels(v));
        modal|=text.contains(L"交換") && inside(b.box,hud::exchangeDialog.pixels(v));
        periods+=text.contains(L"交換期間");
        stock|=text.starts_with(L"残り") && inside(b.box,hud::exchangeStock.pixels(v));
    }
    return (home>=2 && (legal || offer)) ||
           (!front.close && !front.bounds.w && exchange && stock && (modal || periods>=2));
}

// Skip confirmation has two pale buttons with a dark gap, a quiet panel
// interior and a centered gold heading. The close cross can be very dim.
bool operationPrompt(const Frame& f,Rect v){
    auto light=[&](int x,int y){
        auto px=v.x+scaledInt(x,v.w,3840),py=v.y+scaledInt(y,v.h,2160);
        return luminance(f.pixels()[size_t(py)*f.w+px]);
    };
    if(light(1920,1750)>90 || light(710,950)>95 || light(3010,1020)>95)return false;
    for(int start:{1120,2110}){
        int hits=0;
        for(int x=start;x<start+600;x+=40)hits+=light(x,1760)>115;
        if(hits<11)return false;
    }
    return f.strokeCount(hud::skipHeading.pixels(v))>=10 &&
           f.strokeCount(hud::skipBody.pixels(v))>=10;
}

bool similarSubtitle(const Block& old,const Block& row){
    if(row.kind!=BlockKind::Dialogue || !inside(row.box,old.box))return false;
    std::wstring_view shortText=old.ja,longText=row.ja;
    if(scalarCount(shortText)>scalarCount(longText))std::swap(shortText,longText);
    if(scalarCount(shortText)<5)return shortText==longText;
    while(!shortText.empty()){
        auto window=scalarPrefix(shortText,5);
        if(scalarCount(window)<5)break;
        if(longText.contains(window))return true;
        takeScalar(shortText);
    }
    return false;
}

// A bright, nearly flat patch after the movie is not new white lettering.
bool freshCaption(const Frame& f,Rect r){
    int step=std::max(1,r.h/26),hits=0;
    for(int y=r.y+step;y<r.bottom();y+=step){
        auto row=f.pixels().data()+size_t(y)*f.w;
        for(int x=r.x+step;x<r.right();x+=step){
            int ink=luminance(row[x]);
            if(ink>175 && ink-luminance(row[x-step])>75 && ++hits>=12)return true;
        }
    }
    return false;
}
}

bool ScanState::rejectMixedMenu(const Blocks& rows,Rect view,Clock::time_point now){
    if(route!=ScanRoute::Full || !mixedPages(rows,view,anchors.front))return false;
    clearUi();
    scheduler.automatic.reset();
    scheduler.automatic.request(now);
    scheduler.scheduleManual(now+AutoScan::settle);
    return true;
}

bool ScanState::canScanUi(const Frame& f,Rect view,Clock::time_point now)const{
    if(anchors.front.toast || anchors.front.reward!=RewardPanel::None || anchors.map.active() || dialogue.display.canAutoScan(now))return true;
    if(route==ScanRoute::Map && anchors.panel.w)return true;
    return route==ScanRoute::Full && (anchors.front.close || operationPrompt(f,view));
}

void StoryDisplay::filterFilmEcho(const Frame& f,Blocks& rows,Clock::time_point now)const{
    if(!lastSubtitle || now>=filmExitUntil)return;
    std::erase_if(rows,[&](const Block& row){
        return similarSubtitle(*lastSubtitle,row) && !freshCaption(f,row.box);
    });
}

PendingTitles snapshotTitles(const Frame& source,const Blocks& rows){
    PendingTitles titles;
    for(const auto& row:rows)if(row.kind==BlockKind::EpisodeTitle)titles.emplace_back().remember(source,row);
    return titles;
}

bool StoryDisplay::validatePendingTitle(const PendingTitles& source,const Frame& live,Blocks& rows,Clock::time_point now)const{
    // The final capture is authoritative even when its coarse signature
    // matches. Keep a completed body while dropping an expired heading.
    return std::erase_if(rows,[&](const Block& row){
        if(row.kind!=BlockKind::EpisodeTitle)return false;
        if(now<titleRetry && retiredTitle.matches(row.ja) && retiredTitle.lost(live,65))return true;
        if(title.matches(row.ja) && title.lost(live))return true;
        return std::ranges::any_of(source,[&](const TitleInk& baseline){
            return baseline.matches(row.ja) && baseline.lost(live);
        });
    })!=0;
}

bool StoryTracker::holdIncomplete(const Blocks& rows,bool unmarked,Clock::time_point now){
    if(!unmarked || bracketUntil!=Clock::time_point{})return false;
    if(!std::ranges::any_of(rows,[&](const Block& b){
        if(b.kind!=BlockKind::Dialogue)return false;
        auto line=b.ja.rfind(L'\n');
        bool shortRow=line!=Str::npos && scalarCount(std::wstring_view(b.ja).substr(line+1))<=3;
        bool growing=now-lastGrowth<100ms;
        // A completed first sentence can precede a still-undetected second
        // row. Its punctuation alone is not a completion signal.
        // A faint dot at the moving edge is also read as a full stop.
        // Require a settled observation before accepting it as terminal.
        bool tail=(growing && (line==Str::npos || b.ja.ends_with(L'。'))) ||
                  ((shortRow || growing) && !b.ja.empty() &&
                   !std::wstring_view(L"。！？!?…」）").contains(b.ja.back()));
        return tail || unclosedDialogue(b.ja);
    }))return false;
    bracketUntil=now+200ms;
    retryAfter=now+90ms;
    if(!storyPending)firstDirty=now;
    storyPending=true;
    return true;
}
}
