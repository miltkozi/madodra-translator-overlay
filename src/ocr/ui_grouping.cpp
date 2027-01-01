#include "ui_grouping_internal.h"
#include "madodra_text_rules.h"

namespace md {
using namespace ui_detail;
namespace {
// Frame geometry and raw labels survive foreground filtering. Each subsequent
// phase records its own evidence once, before the next pass can change it.
struct UiScreenContext {
    Foreground modal;
    Rect storyView;
    Rect result;
    bool wide;
    bool unions;
    bool raid;
    bool battle;
    bool corridor;

    bool towerHelp=false;
    bool inventory=false;
    bool carousel=false;
    bool mission=false;
    QuestColumns columns{};

    bool touchGacha=false;
    bool gacha=false;
};

bool tail(const Str& a,const Str& b){
    if(scalarCount(a)<2 || b.empty() || !kana(b.front()) || a.ends_with(L"。"))return false;
    return scalarCount(b)==1 || (scalarCount(b)<=4 && b.ends_with(L"。") && (scalarCount(a)>=6 || a.ends_with(textRules::softTail)));
}

// CTC sometimes drops the entire last line of a wrapped word. Only restore a
// known completion when the first cell below it contains an isolated glyph.
void recoverTail(const Frame& f,Rect view,Block& b){
    auto r=b.lines.back();
    wchar_t c=textRules::missingTail(b.ja);
    if(!c || r.h<10 || r.h>view.h/16 || r.w<6*r.h)return;
    Rect cell{r.x,r.bottom(),r.h,r.h};
    if(cell.bottom()>view.bottom() || cell.right()+r.h>view.right())return;
    int first=0,next=0,n=0;
    for(int y=cell.y+r.h/8;y<cell.bottom()-r.h/8;y+=2){
        auto row=f.pixels().data()+size_t(y)*f.w;
        for(int x=cell.x;x<cell.right();x+=2){
            first+=luminance(row[x])>170;next+=luminance(row[x+r.h])>170;++n;
        }
    }
    if(first*100>=n*4 && first*2<n && next*50<n){
        b.ja+=c;b.box=united(b.box,cell);b.lines.push_back(cell);
    }
}

void joinKatakanaNames(Rect view,Blocks& lines){
    // A centered dot can split a long katakana skill into two detections.
    // Limit this repair to a single name column, before vertical pairing.
    for(auto& a:lines){
        if(!a.ko.empty() || a.ja.empty() || !a.ja.contains(L'・') || !kana(a.ja.back()))continue;
        for(auto& b:lines){
            if(!b.ko.empty() || b.ja.empty() || !std::ranges::all_of(b.ja,[](auto c){return c>=L'ァ' && c<=L'ー';}))continue;
            int gap=b.box.x-a.box.right(),h=std::max(a.box.h,b.box.h);
            if(gap<0 || gap>h || abs(a.box.y-b.box.y)>h/4 || b.box.right()-a.box.x>view.w/5)continue;
            auto joined=a.ja+L"・"+b.ja;
            if(!knownUiTerm(joined))continue;
            a.ja=std::move(joined);a.box=united(a.box,b.box);a.lines={a.box};
            a.ruby.append_range(b.ruby);b.ja.clear();break;
        }
    }
}

bool standaloneRow(const Block& b){
    const auto& s=b.ja;
    // Result headers also have to reject a following row when they are
    // already in the group list. OCR padding can mask the font-size change.
    if(s.starts_with(textRules::memoryTitle)){
        auto tail=std::wstring_view(s).substr(textRules::memoryTitle.size());
        while(tail.starts_with(L' ') || tail.starts_with(L'　'))tail.remove_prefix(1);
        if(tail.starts_with(L'（') || tail.starts_with(L'('))return true;
    }
    return b.singleLine || textRules::standalone(s) || s==L"スキルレベル" ||
        s==L"戦闘スキル" || s==L"アビリティ" || s.starts_with(L"ガチャを引く") ||
        (s.starts_with(L"残り") && s.ends_with(L"無料")) || s.starts_with(L"交換期間");
}

Block* verticalMatch(const Block& line,Rect view,const UiScreenContext& screen,Blocks& groups){
    const auto r=line.box;
    Block* match=nullptr;
    int best=INT_MAX;
    for(auto& g:groups){
        if(!g.ko.empty() || g.lines.empty() || standaloneRow(g))continue;
        auto p=g.lines.back();
        int gap=r.y-p.bottom(),h=std::max(p.h,r.h);
        int dx=abs(r.x-p.x),center=abs(2*(r.x-p.x)+r.w-p.w)/2;
        // A name below a Kioku title can include the outline of its
        // plate. Accept that extra height only for a tightly aligned pair.
        if(screen.wide && screen.modal.bounds.w && line.ja==L"できます。" && center<h && gap>=-h/3 && gap<=h &&
           inside(p,screen.modal.bounds) && inside(r,screen.modal.bounds)){
            return &g;
        }
        bool card=g.ja.ends_with(textRules::memorySuffix) && gap<=0 && center<=h/4 && std::min(p.h,r.h)*5>=h*3;
        if(gap< -h/3 || gap>h/2 || (!card && std::min(p.h,r.h)*3<h*2) || g.lines.size()>=6 ||
            line.ja.starts_with(textRules::level) || guideRow(p,view))continue;
        bool continuation=tail(g.ja,line.ja);
        if(continuation && dx>h/2)continue;
        bool pair=std::max(p.w,r.w)<screen.result.w/5 && !continuation;
        int offset=pair?std::min(dx,center):dx;
        if(offset>h*2/3 || std::min(r.right(),p.right())<=std::max(r.x,p.x))continue;
        int score=offset+abs(gap);
        if(score<best){best=score;match=&g;}
    }
    return match;
}

void groupVerticalLines(const Frame& f,Rect view,const UiScreenContext& screen,Blocks& lines){
    Blocks groups;
    for(auto& line:lines){
        if(line.ja.empty() || rejectOrFitStatus(f,line))continue;
        Rect r=line.box;
        if(!line.ko.empty() || (guideRow(r,view) && (inputProfile(f).keyboard || japanese(line.ja)))){
            groups.push_back(std::move(line));
            continue;
        }
        if(!cleanUiLine(line,1.f,view,screen.battle))continue;
        if(line.lines.empty())line.lines.push_back(line.box);
        if(standaloneRow(line) || (screen.battle && actionBanner(r,view)) ||
           (line.ja.contains(textRules::duty) || line.ja.contains(textRules::bookTitle)) ||
           (screen.corridor && inside(r,pickupBand.pixels(view)))){
            if(uiLabel(line.ja))groups.push_back(std::move(line));
            continue;
        }
        r=line.box;
        Block* match=verticalMatch(line,view,screen,groups);
        bool wrap=match && (tail(match->ja,line.ja) || line.ja==L"できます。");
        if(!wrap && (!uiLabel(line.ja) || r.h>r.w*2))continue;
        if(!match){groups.push_back(std::move(line));continue;}
        if(screen.towerHelp && wrap && line.ja==L"う。")recoverTowerKana(f,screen.modal.bounds,*match);
        match->box=united(match->box,r);
        if(!wrap)match->ja+=L'\n';
        match->ja+=line.ja;match->lines.push_back(r);
        match->ruby.append_range(line.ruby);
    }
    lines=std::move(groups);
}

void sortBaselines(Rect view,Blocks& groups){
    // Baseline buckets make a row of cards read left to right despite OCR jitter.
    std::ranges::sort(groups,{},[](auto& b){return b.box.y;});
    for(auto first=groups.begin();first!=groups.end();){
        auto end=first+1;
        while(end!=groups.end() && end->box.y-first->box.y<=view.h/90)++end;
        std::sort(first,end,[](auto& a,auto& b){return a.box.x<b.box.x;});first=end;
    }
}
}

void arrangeUi(const Frame& f,Rect view,Blocks& lines){
    // 1. Skill cards own their entire layout. Union and raid titles can be
    // behind the modal, so capture those flags from the unfiltered rows.
    const auto modal=foreground(f,view);
    if(modal.bounds==hud::skillCard.pixels(view)){
        skillCardRows(view,lines);
        return;
    }
    const auto scene=SceneRouter::anchors(f,view);
    UiScreenContext screen{
        .modal=modal,
        .storyView=centeredView(view),
        .result=resultView(f,view),
        .wide=BattleViews(view).wide,
        .unions=std::ranges::find(lines,textRules::unionSearch,&Block::ja)!=lines.end(),
        .raid=std::ranges::find(lines,textRules::raid,&Block::ja)!=lines.end(),
        .battle=scene==SceneKind::BattleCommand || scene==SceneKind::BattleAction,
        .corridor=guideLayout(f,view)==GuideLayout::Corridor
    };
    filterForeground(f,view,lines);

    // 2. Only visible tower headings count. Strip diagram labels and fit
    // batch-skip cells before measuring any columns in the remaining rows.
    const auto towerHeading=hudBox(view,1400,1190,2440,1380);
    screen.towerHelp=screen.modal.bounds.w && std::ranges::any_of(lines,[&](const Block& b){
        return inside(b.box,screen.modal.bounds) && inside(b.box,towerHeading) && b.ja.ends_with(L"タワー");
    });
    if(screen.towerHelp)stripTowerDiagram(view,screen.modal.bounds,lines);
    batchSkipCaptions(view,screen.modal.close,lines);

    // 3. Freeze layout evidence before changing captions. Visit each block
    // in detection order because quest splitting consults earlier rows.
    screen.inventory=std::ranges::find(lines,textRules::acquired,&Block::ja)!=lines.end();
    screen.carousel=carouselLayout(lines,view);
    screen.mission=std::ranges::any_of(lines,[&](const Block& b){
        return b.box.y<view.y+view.h*9/100 && b.box.x<view.x+view.w/4 && b.ja.ends_with(textRules::mission);
    });
    screen.columns=questColumns(f,screen.storyView,lines);
    const auto tab=hud::missionTab.pixels(view);
    const auto chapter=hud::chapter.pixels(view);
    for(auto& b:lines){
        if(inside(b.box,chapter) && b.ja.starts_with(textRules::chapterPrefix)){
            b.ja=textRules::chapterStart;
            // Both links have a chevron immediately after the sixth glyph.
            b.box=b.box.y+b.box.h/2<view.y+view.h*53/100?hud::chapterTop.pixels(view):
                                                          hud::chapterBottom.pixels(view);
            b.lines={b.box};
            b.clipped=true;
        }
        headerArrowCaption(f,b,view);
        cardCaptions(b,view,screen.unions,screen.raid);
        if(!screen.wide)statCaption(b,view);
        questRowCaption(f,b,screen.storyView,screen.columns,screen.carousel,lines);
        if(!screen.wide && screen.mission && hud::missionSidebar(b.box,view)){
            // Selected left-sidebar tab includes the glowing diamond star (x=1.8..4.8%).
            inset(b,view.x+scaledInt(hud::arrowEnd,view.w,3840));
            b.clipped=true;
        }
        eventBonus(b,view);
        partyCaption(b,screen.storyView,screen.columns.divider);

        // Only the inventory ornament can produce a second false digit.
        if(!inside(b.box,tab) || !b.ja.ends_with(textRules::memory))continue;
        auto digits=b.ja.find_first_not_of(textRules::digits);
        if((digits!=1 && !(screen.inventory && digits==2)) || b.ja.size()!=digits+3)continue;
        const int ornament=b.box.w/int(b.ja.size());
        b.box.x+=ornament;
        b.box.w-=ornament;
        b.lines={b.box};
        b.ja.erase(0,digits);
    }

    // 4. Join names before sorting. Detect the touch action in normalized
    // text, then assemble the banner before exchange and cell isolation.
    joinKatakanaNames(view,lines);
    std::ranges::sort(lines,{},[](auto& b){return std::pair{b.box.y+b.box.h/2,b.box.x};});
    screen.touchGacha=screen.wide && std::ranges::any_of(lines,[](const Block& b){
        return b.ja.contains(L"ガチャを引く");
    });
    screen.gacha=gachaMenu(f,view) || screen.touchGacha;
    if(screen.gacha)assembleGachaBanner(view,screen.touchGacha,lines);
    alignExchangeRows(f,view,lines);
    isolateCells(f,lines);

    // 5. Battle numbers can sit between independently recovered buffs.
    // Fit status masks before pairing, then repair tails before sorting.
    if(!screen.battle)joinInlineNumbers(lines);
    groupVerticalLines(f,view,screen,lines);
    for(auto& b:lines)if(b.ko.empty() && !guideRow(b.box,view))recoverTail(f,view,b);
    sortBaselines(view,lines);
}
}
