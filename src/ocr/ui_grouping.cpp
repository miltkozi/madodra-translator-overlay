#include "scene_router.h"
#include "ui_text_detail.h"
#include "madodra_text_rules.h"

namespace md {
using namespace ui_detail;
namespace {
bool tail(const Str& a,const Str& b){
    if(scalarCount(a)<2 || b.empty() || !kana(b.front()) || a.ends_with(L"。"))return false;
    return scalarCount(b)==1 || (scalarCount(b)<=4 && b.ends_with(L"。") && (scalarCount(a)>=6 || a.ends_with(textRules::softTail)));
}
// The small ょ just before a line break can be outside the detector's
// last box. Confirm one detached glyph before extending that line's mask.
void recoverTowerKana(const Frame& f,Rect panel,Block& paragraph){
    auto& line=paragraph.lines.back();
    if(!paragraph.ja.ends_with(L"まし") || !inside(line,panel) ||
       line.w<panel.w/2 || line.h<10 || line.h>panel.h/10)return;
    const int left=line.right(),right=std::min(panel.right(),left+line.h);
    if(right<=left || line.y<panel.y || line.bottom()>panel.bottom())return;
    int first=right,last=left,count=0;
    for(int y=line.y+line.h/6;y<line.bottom()-line.h/8;++y){
        auto row=f.pixels().data()+size_t(y)*f.w;
        for(int x=left;x<right;++x)if(luminance(row[x])>=180){
            first=std::min(first,x);last=std::max(last,x);++count;
        }
    }
    if(count<line.h*line.h/50 || first-left>line.h/3 ||
       last-first<line.h/6 || last-first>line.h*2/3 || last>=right-1)return;
    line.w=std::min(right,last+1+std::max(2,line.h/12))-line.x;
    paragraph.box=united(paragraph.box,line);
    paragraph.ja+=L'ょ';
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
}
// Normalize only default names. A custom name may end in パーティ2.
std::wstring_view defaultPartyNumber(std::wstring_view name){
    while(name.starts_with(L' ') || name.starts_with(L'　'))name.remove_prefix(1);
    if(name.starts_with(textRules::party))name.remove_prefix(4);
    else if(name.starts_with(L"Party"))name.remove_prefix(5);
    else return {};
    while(name.starts_with(L' ') || name.starts_with(L'　'))name.remove_prefix(1);
    while(name.ends_with(L' ') || name.ends_with(L'　'))name.remove_suffix(1);
    return name.find_first_not_of(textRules::digits)==name.npos?name:std::wstring_view{};
}
static void eventBonus(Block& b,Rect view){
    // The E/up-arrow can be read as E, 回, or omitted from the text
    // while still being covered by the OCR rectangle.
    bool icon=textRules::bonusIcon(b.ja);
    if(!icon && !b.ja.starts_with(textRules::bonus))return;
    int left=0;
    if(inside(b.box,hud::leftIcon.pixels(view)))left=hud::bonusLeft;
    if(inside(b.box,hud::footerIcons.pixels(view))){
        for(int x:hud::bonusColumns){
            int start=view.x+scaledInt(x,view.w,3840);
            if(abs(b.box.x-start)<=scaledInt(hud::bonusTolerance,view.w,3840)){left=x;break;}
        }
    }
    if(!left)return;
    if(icon)b.ja.erase(0,1);
    if(b.ja.size()>4 && b.ja.ends_with(L'%') && iswdigit(b.ja[4]))b.ja.insert(4,L" ");
    inset(b,view.x+scaledInt(left,view.w,3840));
    b.clipped=true;
}
bool remainingCount(std::wstring_view text){return textRules::remainingCount(text);}

// Anchor only paired rows on the settled Exchange grid. During a scroll
// the detected text must keep its actual position for retirement tracking.
static int productHalfWidth(const Frame& f,Rect view,int x,int y){
    // Use the outermost bright, neutral strokes rather than the number
    // of characters the recognizer happened to return.
    auto r=hudBox(view,x-320,y-35,x+320,y+35);
    int extent=0;
    for(int i=r.x;i<r.right();++i){
        int hits=0;
        for(int j=r.y;j<r.bottom();++j){
            auto p=f.pixels()[size_t(j)*f.w+i];
            int red=(p>>16)&255,green=(p>>8)&255,blue=p&255;
            hits+=std::min({red,green,blue})>175 && std::max({red,green,blue})-std::min({red,green,blue})<60;
        }
        if(hits>=std::max(1,r.h/16))extent=std::max(extent,abs(i-(r.x+r.w/2)));
    }
    // Round up to a stable width across compression and mascot glows.
    int reach=scaledInt(extent,3840,view.w);
    return std::clamp(((reach+31)/32)*32+20,128,320);
}
static void alignExchangeRows(const Frame& f,Rect view,Blocks& lines){
    auto has=[&](const Str& text){return std::ranges::find(lines,text,&Block::ja)!=lines.end();};
    if(!has(textRules::exchange) || !has(textRules::bulkExchange))return;
    for(int x:hud::productColumns)for(int y:hud::productRows){
        auto nameBand=hudBox(view,x-105,y-16,x+105,y+16);
        auto countBand=hudBox(view,x-48,y+108,x+48,y+140);
        auto name=std::ranges::find_if(lines,[&](const Block& row){
            return inside(row.box,nameBand) && row.box.w<view.w/5 && japanese(row.ja) && !remainingCount(row.ja);
        });
        auto count=std::ranges::find_if(lines,[&](const Block& row){
            return inside(row.box,countBand) && remainingCount(row.ja);
        });
        if(name==lines.end() || count==lines.end())continue;
        auto place=[](Block& b,Rect r){
            b.box=r;
            b.lines={r};
            b.singleLine=b.clipped=true;
        };
        // Bound the mask by the printed product and the dark quantity rail.
        int half=productHalfWidth(f,view,x,y);
        place(*name,hudBox(view,x-half,y-42,x+half,y+42));
        std::erase(count->ja,L' ');
        std::erase(count->ja,L'　');
        place(*count,hudBox(view,x-180,y+93,x+180,y+155));
    }
}
// The thin divider is a low-contrast ridge with quiet pixels on both
// sides. A letter stem is brighter and does not span both outer ends.
static int verticalRule(const Frame& f,Rect search,int low,int high,int required=14){
    int step=std::max(2,search.h/10);
    for(int x=std::max(step,search.x);x<std::min(f.w-step,search.right());++x){
        int hits=0;
        for(int i=0;i<16;++i){
            auto p=f.pixels().data()+size_t(search.y+i*(search.h-1)/15)*f.w+x;
            int rise=luminance(*p)-std::max(luminance(p[-step]),luminance(p[step]));
            hits+=rise>=low && rise<=high;
        }
        if(hits>=required)return x;
    }
    return 0;
}
static bool returnHeader(std::wstring_view text){
    return textRules::matches(text,textRules::returnHeaders);
}
static void headerArrowCaption(const Frame& f,Block& b,Rect view){
    if(b.box.y>=view.y+view.h*8/100 || b.box.bottom()>view.y+view.h*10/100)return;
    if(b.box.x>view.x+view.w*8/100 || !supportedView(view.w,view.h))return;
    int rule=verticalRule(f,hud::returnDivider.pixels(view),std::clamp(view.w/110,3,9),72);
    // At small scales the four-pixel rule can straddle two samples.
    // Require the arrow's bright lower arm and dark hollow before using
    // its layout, and only for a page known to carry a return control.
    auto name=std::wstring_view(b.ja);
    if(view.w<960 && (returnHeader(name) || (!name.empty() && returnHeader(name.substr(1))))){
        auto patch=hud::returnArm.pixels(view);
        int peak=0;
        for(int y=patch.y;y<patch.bottom();++y){
            int sum=0;
            for(int x=patch.x;x<patch.right();++x)sum+=luminance(f.pixels()[size_t(y)*f.w+x]);
            peak=std::max(peak,sum/patch.w);
        }
        int hollow=luminance(f.pixels()[size_t(view.y+scaledInt(hud::returnHollow.y,view.h,2160))*f.w+view.x+scaledInt(hud::returnHollow.x,view.w,3840)]);
        if(peak>hollow+32)rule=view.x+scaledInt(hud::returnRule,view.w,3840);
    }
    int divider=rule?rule+scaledInt(hud::returnPadding,view.w,3840):b.box.x;
    int arrowEnd=view.x+scaledInt(hud::arrowEnd,view.w,3840); // 5.0%
    // A clean box can still feather left across the rule on a light page.
    if(b.box.x>divider+view.w/80 || b.box.right()<=divider+view.w/64)return;
    if(b.box.x<arrowEnd && b.ja.size()>=3 && textRules::arrowNoise.contains(b.ja.front())){
        auto rest=b.ja.substr(1);
        if(!knownUiTerm(b.ja) && (knownUiTerm(rest) || returnHeader(rest))){
            b.ja=std::move(rest);
            b.clipped=true;
        }
    }
    if(!rule)return;
    inset(b,divider);
    b.clipped=true;
}
static void statCaption(Block& b,Rect v){
    int left=0;
    if(inside(b.box,hud::statIconLeft.pixels(v)))left=hud::statTextLeft;
    if(inside(b.box,hud::statIconRight.pixels(v)))left=hud::statTextRight;
    if(!left || b.box.x>v.x+scaledInt(left+36,v.w,3840))return;
    for(std::wstring_view name:textRules::stats){
        if(!b.ja.ends_with(name) || b.ja.size()>name.size()+1)continue;
        // On the detail page the outgoing menu's ま can bleed through
        // the sword column. Only that overlap and the boxed icon read 回
        // may lose a prefix. A lexical modifier such as 総 is significant.
        if(b.ja.size()!=name.size() && b.ja.front()!=L'回' &&
           !(left==hud::statTextRight && b.ja==textRules::attackOverlap && b.box.x<v.x+scaledInt(hud::statOverlap,v.w,3840)))continue;
        b.ja=name;
        inset(b,v.x+scaledInt(left,v.w,3840));
        b.singleLine=b.clipped=true;
        return;
    }
}
static bool recommendation(const Block& b,Rect view){
    return textRules::powerValue(b.ja) &&
           inside(b.box,hud::questCards.pixels(view));
}
static bool carouselLayout(const Blocks& rows,Rect view){
    bool left=false,right=false;
    for(const auto& b:rows){
        if(b.ja.ends_with(textRules::mainQuest) && inside(b.box,hud::questHeader.pixels(view)))return true;
        // Both recommendations flank the centre of a card at a fixed
        // separation, even as the header disappears during the slide.
        if(!recommendation(b,view))continue;
        left|=inside(b.box,hud::questLeft.pixels(view));
        right|=inside(b.box,hud::questRight.pixels(view));
    }
    return left && right;
}
// Centered quests draw separate short rules. Sample only the central
// portion of this row, even when OCR padding exceeds the rule height.
static int questStatRule(const Frame& f,Rect v,Rect row){
    auto search=hud::questRuleSearch.pixels(v);
    search.h=std::min(row.h,scaledInt(60,v.h,2160));
    search.y=row.y+(row.h-search.h)/2;
    if(search.h<2 || search.y<0 || search.bottom()>f.h)return 0;
    return verticalRule(f,search,16,180,12);
}
static size_t partyPowerEnd(const Block& b,Rect v,int divider);
static bool explicitPartyDivider(std::wstring_view text,size_t start){
    return text.substr(0,start).find_first_of(L"|｜¦")!=text.npos;
}
// A vertical stroke can cross several unrelated rows. Verify the name
// boundary on this baseline both when finding the rule and when clipping.
static size_t centeredPartyStart(const Block& b,Rect v,int rule,const Blocks& rows){
    auto start=partyPowerEnd(b,v,rule);
    if(!start || start==b.ja.size())return 0;
    std::wstring_view text=b.ja;
    if(explicitPartyDivider(text,start))return start;
    auto name=text.substr(start);
    for(std::wstring_view token:{L"パーティ",L"Party"}){
        auto pos=name.rfind(token);
        if(pos==name.npos)continue;
        // Whitespace can also precede a quantity such as 100 回パーティ編成.
        if(name.ends_with(token) || !defaultPartyNumber(name.substr(pos)).empty())return start;
    }
    const auto band=hud::carouselRewards.pixels(v);
    for(const auto& anchor:rows){
        auto r=anchor.box;
        if(!inside(r,band) || abs(r.y+r.h/2-b.box.y-b.box.h/2)>=v.h/45)continue;
        if((anchor.ja==textRules::party && r.right()<=b.box.x) ||
           (anchor.ja==textRules::formation && r.x>=b.box.right()))return start;
    }
    return 0;
}
static int centeredQuestDivider(const Frame& f,Rect v,const Blocks& rows){
    // The centered Rank dialog has two short divider segments in the
    // same column, well to the left of the sliding party panel.
    bool rank=std::ranges::any_of(rows,[&](const Block& b){
        return b.ja.contains(textRules::questRank) && inside(b.box,hud::rankPanel.pixels(v));
    });
    if(rank){
        int a=verticalRule(f,hud::upperRule.pixels(v),16,180,11);
        int b=verticalRule(f,hud::lowerRule.pixels(v),16,180,11);
        if(a && b && abs(a-b)<=std::max(2,v.w/600))return std::max(a,b);
    }
    // Rankless quests have only one rule. Follow the detected party
    // baseline instead of requiring the two fixed Rank-dialog heights.
    for(const auto& b:rows){
        if(!inside(b.box,hud::questParty.pixels(v)) || b.ja.empty())continue;
        const bool party=b.ja.contains(textRules::party) || b.ja.contains(L"Party");
        const bool numbered=textRules::digits.contains(b.ja.front());
        if(!party && !numbered)continue;
        int rule=questStatRule(f,v,b.box);
        if(!rule || b.box.right()<=rule)continue;
        if(!numbered)return rule;
        if(centeredPartyStart(b,v,rule,rows))return rule;
    }
    return 0;
}
struct PanelDivider { int x; bool measured; };
static PanelDivider panelDivider(const Frame& f,Rect v,const Blocks& rows){
    for(auto& b:rows)if(b.ja.ends_with(textRules::attribute) && b.ja.find_first_of(L"？?")!=Str::npos &&
                         inside(b.box,hud::questLabels.pixels(v))){
        auto rule=verticalRule(f,hudBox(v,2670,1170,2790,1260),16,180,10);
        if(rule)return {rule,true};
    }
    bool anchored=false;
    int power=0,party=0,condition=0;
    for(const auto& b:rows){
        anchored|=(b.ja==textRules::formation && inside(b.box,hud::formationButton.pixels(v))) ||
                  (b.ja==textRules::challenge && inside(b.box,hud::challengeButton.pixels(v)));
        if(b.ja==textRules::recommended && inside(b.box,hud::recommendedPower.pixels(v)))power=b.box.x;
        if(b.ja==textRules::party && inside(b.box,hud::partyLabel.pixels(v)))party=b.box.x;
        if((b.ja==textRules::condition || b.ja.starts_with(textRules::partyCondition)) &&
           inside(b.box,hud::questCondition.pixels(v)))condition=b.box.x;
    }
    // During entry the buttons are still off-screen. The aligned power
    // rows and condition travel together, including the numeric column.
    bool aligned=power && party && abs(power-party)<=v.w/80;
    anchored|=aligned && condition && abs(condition-power-scaledInt(hud::powerOffset,v.w,3840))<=v.w/60;
    if(!anchored && !party)return {};
    const auto panel=hud::questDivider.pixels(v);
    auto search=panel;
    int expected=v.x+scaledInt(hud::questRule,v.w,3840);
    if(aligned || condition){
        expected=condition?condition+scaledInt(hud::conditionWidth,v.w,3840):power+scaledInt(hud::powerWidth,v.w,3840);
        int range=std::max(2,v.w/96);
        search.x=expected-range;
        search.w=range*2+1;
    }
    auto locate=[&](Rect area){return verticalRule(f,area,std::clamp(v.w/40,6,32),180,v.w<640?9:14);};
    int rule=locate(search);
    // A clean detection starts after the swords, unlike an icon-inclusive
    // one. Search the physical panel before trusting a derived offset.
    if(!rule && search!=panel)rule=locate(panel);
    // Offsets refer to the centre of the four-pixel rule. At subpixel
    // widths protect the whole detected column on the numeric side.
    if(rule)return {rule+std::max(1,scaledInt(2,v.w,3840)),true};
    return {anchored?expected:0,false};
}
static constexpr std::wstring_view partySeparators=L" 　\t|｜¦";
// Return the first character after the power and optional rule. Reject
// malformed thousands groups rather than consuming a digit from the name.
static size_t partyPowerEnd(const Block& b,Rect v,int divider){
    int width=divider-b.box.x;
    if(width<v.w/40 || width>v.w/10)return 0;
    std::wstring_view s=b.ja;
    auto end=std::min(s.size(),s.find_first_not_of(L"0123456789０１２３４５６７８９,，"));
    if(!end)return 0;
    const bool attached=end<s.size() && !partySeparators.contains(s[end]);
    auto value=s.substr(0,end);
    auto comma=value.find_first_of(L",，");
    if(comma==Str::npos){
        if(end<3 || end>5)return 0;
        if(attached){
            // With no separator a leading name digit can join the power.
            // Check the minimum source width including the thousands
            // comma and gutter. Ones have a narrower advance in this font.
            int advance=end>3?52:30;
            for(auto digit:value)advance+=((digit==L'1' || digit==L'１')?28:44);
            if(width<scaledInt(advance,v.w,3840))return 0;
        }
    }else if(!comma || comma>3 || end!=comma+4 || value.find_first_of(L",，",comma+1)!=Str::npos)return 0;
    return std::min(s.size(),s.find_first_not_of(partySeparators,end));
}

// The moving quest panel shares a divider with the recommendation above.
static Rect partyNameCell(Rect v,PanelDivider rule,const Blocks& rows){
    const int divider=rule.x;
    if(divider<=v.x+v.w/2)return {};
    auto edit=std::ranges::find_if(rows,[&](const Block& b){
        return b.ja==textRules::formation && inside(b.box,hud::formationButton.pixels(v));
    });
    const auto band=hud::partyLabel.pixels(v);
    auto label=[&](const Block& b){
        return b.ja==textRules::party && inside(b.box,band) && b.box.right()<divider-v.w/16;
    };
    // With only one control, require a physical rule and a merged power
    // on the same baseline. Only the button can bound an empty OCR crop.
    auto anchor=edit;
    if(anchor==rows.end()){
        if(!rule.measured)return {};
        anchor=std::ranges::find_if(rows,label);
        if(anchor==rows.end())return {};
    }
    const int cy=anchor->box.y+anchor->box.h/2;
    const int left=divider+std::max(1,scaledInt(8,v.w,3840));
    const int stop=edit!=rows.end()?edit->box.x:band.right();
    const int right=edit!=rows.end()?stop-v.w/50:stop;
    if(right-left<v.w/12 || right-left>v.w/4)return {};
    const Rect cell{left,cy-v.h/36,right-left,v.h/18};
    for(const auto& b:rows){
        if(!inside(b.box,band) || abs(b.box.y+b.box.h/2-cy)>=v.h/45)continue;
        if(edit!=rows.end() && label(b))return cell;
        if(rule.measured && b.box.right()>left && b.box.right()<=stop){
            auto end=partyPowerEnd(b,v,divider);
            if(end && end<b.ja.size())return cell;
        }
    }
    return {};
}

struct QuestColumns { int divider; Rect partyCell; };
static QuestColumns questColumns(const Frame& f,Rect v,const Blocks& rows){
    if(!supportedView(v.w,v.h))return {};
    const auto divider=panelDivider(f,v,rows);
    const auto cell=partyNameCell(v,divider,rows);
    // The right panel's label also falls in the centered quest search
    // area. A background stroke must not override two aligned controls.
    if(!cell.w){
        if(int rule=centeredQuestDivider(f,v,rows))return {rule,{}};
    }
    return {divider.x,cell};
}

static void partyCaption(Block& b,Rect view,int divider){
    const auto r=b.box;
    const bool centered=inside(r,hud::leftPower.pixels(view));
    if(!centered && !inside(r,hud::rightPower.pixels(view)))return;
    int start=view.x+view.w*(centered?hud::partyLeft:hud::partyRight)/1000;
    auto digits=defaultPartyNumber(b.ja);
    size_t prefix=0;
    if(digits.empty()){
        // A blurred rule or missing control can defeat normal splitting.
        // In the known power column accept an explicit bar or exact default.
        int pad=scaledInt(16,view.w,3840);
        if(!divider || centered!=(divider<view.x+view.w/2))divider=start-pad;
        prefix=partyPowerEnd(b,view,divider);
        if(!prefix || prefix==b.ja.size())return;
        digits=defaultPartyNumber(std::wstring_view(b.ja).substr(prefix));
        if(digits.empty() && !explicitPartyDivider(b.ja,prefix))return;
        start=std::max(start,divider+pad);
    }
    if(r.right()<=start+r.h)return;
    inset(b,start);
    b.lines={b.box};
    b.ruby.clear();
    if(digits.empty())b.ja.erase(0,prefix);
    else{
        Str number(digits);
        b.ja=textRules::party+number;
        b.ko=textRules::partyNumberKo+number;
    }
    b.clipped=b.singleLine=true;
}

Rect missingQuestPartyName(const Frame& f,Rect v,const Blocks& rows){
    if(std::ranges::find(rows,textRules::formation,&Block::ja)==rows.end())return {};
    const auto [divider,cell]=questColumns(f,v,rows);
    if(!cell.w)return {};
    bool power=false;
    for(const auto& b:rows){
        if(b.ja.empty() || !inside(b.box,{v.x,cell.y,v.w,cell.h}))continue;
        if(abs(b.box.x+b.box.w/2-divider)<=v.w/100 && b.box.w<=v.w/50 &&
           b.ja.find_first_not_of(partySeparators)==Str::npos)continue;
        if(abs(b.box.right()-divider)<=v.w/50 && partyPowerEnd(b,v,divider)==b.ja.size())power=true;
        // Latin and single-character names are occupied even when the
        // general translation filter would keep their native lettering.
        else if(b.box.x<cell.right() && b.box.right()>cell.x)return {};
    }
    return power?cell:Rect{};
}

static void questRowCaption(const Frame& f,Block& b,Rect view,int divider,Rect partyCell,bool carousel,const Blocks& rows){
    // A carousel recommendation precedes an icon and a native numeric value.
    if(carousel && recommendation(b,view)){
        b.ja=textRules::recommended;
        b.box.w=std::min(b.box.w,scaledInt(hud::recommendationWidth,view.w,3840));
        b.lines={b.box};
        b.singleLine=b.clipped=true;
    }
    if(divider && divider<view.x+view.w/2){
        if(guideRow(b.box,view) || b.lines.size()>1 || b.ja.contains(L'\n'))return;
        if((b.ja==textRules::drops || b.ja==textRules::firstReward || b.ja==textRules::formation) &&
           inside(b.box,hud::carouselRewards.pixels(view))){
            b.inkHeight=scaledInt(b.ja==textRules::formation?58:52,view.h,2160);
            b.singleLine=true;
            return;
        }
        bool stats=inside(b.box,hud::carouselStats.pixels(view));
        auto first=b.ja.find_first_not_of(L" 　");
        bool numbered=first!=Str::npos && textRules::digits.contains(b.ja[first]);
        if(stats && b.box.right()>divider && (b.box.x<divider || numbered)){
            const int rule=questStatRule(f,view,b.box);
            if(!rule || abs(rule-divider)>std::max(2,view.w/600))return;
            if(b.ja.ends_with(textRules::attribute)){
                b.ja=textRules::attribute;
                b.ko=textRules::attributeKo;
            }else{
                auto start=centeredPartyStart(b,view,rule,rows);
                if(start)b.ja.erase(0,start);
                Str number(defaultPartyNumber(b.ja));
                if(!number.empty() || b.ja==textRules::party){
                    b.ja=textRules::party+number;
                    b.ko=textRules::partyKo+number;
                }else if(!start)return;
            }
            inset(b,rule+scaledInt(16,view.w,3840));
            b.clipped=true;
            b.ruby.clear();
            b.inkHeight=scaledInt(46,view.h,2160);
            b.singleLine=true;
        }
        return;
    }
    if(!divider || !inside(b.box,hud::questLabels.pixels(view)))return;
    const int rightCol=divider+scaledInt(20,view.w,3840);
    if(b.ja==textRules::recommended || b.ja==textRules::party){
        inset(b,divider-scaledInt(hud::questLabelWidth,view.w,3840));
        b.clipped=b.singleLine=true;
    }else if(b.ja.ends_with(textRules::attribute)){
        b.ja=textRules::attribute;
        b.ko=textRules::attributeKo;
        inset(b,rightCol);
        b.clipped=b.singleLine=true;
    }else if(b.box.right()>rightCol){
        if(partyCell.w && b.box.x<partyCell.right() && inside(b.box,{view.x,partyCell.y,view.w,partyCell.h})){
            auto start=partyPowerEnd(b,view,divider);
            if(start && start<b.ja.size())b.ja.erase(0,start);
            b.ruby.clear();
        }else if(!b.ja.contains(textRules::party) || textRules::digits.contains(b.ja.front()))return;
        inset(b,rightCol);
        b.clipped=b.singleLine=true;
    }
}
// Floating status tags also appear while the action keys are changing.
// Look for a repeated phonetic run and a colored badge embedded between
// the letters. Leave the whole composite native when the tags collide.
static bool rejectOrFitStatus(const Frame& f,Block& b){
    auto text=std::wstring_view(b.ja);
    auto r=b.box;
    if(!(text.ends_with(textRules::up) || text.ends_with(textRules::down)) || !japanese(text) || r.w<=3*r.h || r.h<8 ||
       r.x<0 || r.y<0 || r.right()>f.w || r.bottom()>f.h)return false;
    bool repeat=false;
    for(size_t i=0;i+4<=text.size();++i){
        auto run=text.substr(i,2);
        if(!std::ranges::all_of(run,[](wchar_t c){return c>=L'ァ' && c<=L'ー';}))continue;
        // The intervening badge may itself be decoded as one or two glyphs.
        for(size_t step=2;step<=4 && i+step+2<=text.size();++step)
            if(run==text.substr(i+step,2))repeat=true;
    }
    auto pixels=f.pixels().data();
    auto coloredColumn=[&](int x){
        int colored=0;
        for(int y=r.y;y<r.bottom();++y){
            auto p=pixels[size_t(y)*f.w+x];
            int red=p>>16&255,green=p>>8&255,blue=p&255;
            colored+=std::max(red,blue)>145 && green>90 && abs(red-blue)>55;
        }
        return colored;
    };
    int leading=0;
    for(int x=std::max(0,r.x-r.h);x<r.x;++x)leading+=coloredColumn(x);
    bool hasLeading=leading>r.h*r.h/8;
    // At small sizes two effects may collapse into a mixed-script stem
    // with no repeated kana. Require both badges and a measured low
    // confidence. UP/DOWN itself is never evidence of a mixed stem.
    auto stem=text.substr(0,text.size()-(text.ends_with(textRules::up)?2:4));
    bool mixed=hasLeading && b.confidence>0 && b.confidence<.8f &&
               std::ranges::any_of(stem,[](wchar_t c){return (c>=L'A' && c<=L'Z') || (c>=L'a' && c<=L'z');});
    if((repeat || mixed) && r.w>5*r.h){
        // Look for an icon-sized peak in saturation between quieter
        // columns. A uniform colored panel is not evidence of overlap.
        int span=r.h/2;
        std::vector<int> sums(r.w+1);
        for(int i=0;i<r.w;++i)sums[i+1]=sums[i]+coloredColumn(r.x+i);
        auto band=[&](int i){return sums[i+span]-sums[i];};
        for(int i=span;i+2*span<=r.w;++i){
            int peak=band(i);
            if(peak*4>=span*r.h && peak>2*std::max(band(i-span),band(i+span)))return true;
        }
    }
    if(!hasLeading)return false;

    // Only the continuous band of neutral letters through the middle
    // belongs to this effect. A detached bright arc below is a character
    // emblem. Confine both erasure and layout to the measured lettering.
    int left=r.right(),right=r.x;
    auto letters=[&](int y){
        int first=r.right(),end=r.x,count=0;
        for(int x=r.x;x<r.right();++x){
            auto p=pixels[size_t(y)*f.w+x];
            int red=p>>16&255,green=p>>8&255,blue=p&255;
            if(std::min({red,green,blue})<=202 || abs(red-blue)>42)continue;
            first=std::min(first,x);end=x+1;++count;
        }
        if(count<std::max(1,r.w/100))return false;
        left=std::min(left,first);right=std::max(right,end);
        return true;
    };
    int top=r.y+r.h/2,bottom=top;
    while(top>r.y && letters(top-1))--top;
    while(bottom<r.bottom() && letters(bottom))++bottom;
    if(bottom-top<r.h/3 || right-left<r.w*3/4)return false;
    int pad=std::max(1,r.h/16);
    left=std::max(r.x,left-pad);right=std::min(r.right(),right+pad);
    top=std::max(r.y,top-pad);bottom=std::min(r.bottom(),bottom+pad);
    b.box={left,top,right-left,bottom-top};
    b.lines={b.box};
    b.singleLine=b.clipped=true;
    // If another badge touches the last letter, stop its erasure mask
    // at the badge's horizontal black rim. Keep one text layout.
    for(int y=bottom-r.h/6;y<bottom;++y){
        auto line=pixels+size_t(y)*f.w;
        int x=right;
        while(x>left && luminance(line[x-1])<45)--x;
        if(right-x<r.h/8 || right-x>r.h || right+pad>=f.w || luminance(line[right+pad])>=45)continue;
        b.lines={{left,top,x-left,bottom-top},{x,top,right-x,y-top}};
        break;
    }
    return false;
}
static bool standaloneRow(const Block& b){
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
// Some detectors return the sign and digits as a separate box. Require
// two close Japanese neighbours on the same baseline, not a table value.
static void joinInlineNumbers(Blocks& lines){
    for(auto& token:lines){
        auto s=std::wstring_view(token.ja);
        if(s.empty() || s.size()>7 || !token.ko.empty() || token.lines.size()>1 || token.clipped)continue;
        const bool sign=textRules::numberSigns.contains(s.front());
        const bool percent=s.ends_with(L'%') || s.ends_with(L'％');
        if(sign)s.remove_prefix(1);
        if(percent)s.remove_suffix(1);
        if(s.empty() || s.find_first_not_of(textRules::digits)!=s.npos)continue;
        auto r=token.box;
        Block *left=nullptr,*right=nullptr;
        for(auto& b:lines){
            auto p=b.box;
            int h=std::max(r.h,p.h);
            if(std::min(r.h,p.h)*2<h || abs(2*(p.y-r.y)+p.h-r.h)>h/2 ||
               b.clipped || b.singleLine || b.lines.size()>1 || !b.ko.empty() || !japanese(b.ja))continue;
            int before=r.x-p.right(),after=p.x-r.right();
            if(before>=-h/4 && before<=h/2 && (!left || p.right()>left->box.right()))left=&b;
            if(after>=-h/4 && after<=h/2 && (!right || p.x<right->box.x))right=&b;
        }
        if(!left || !right || left==right || left->ja.ends_with(L'。'))continue;
        if(!sign && !percent && !textRules::numberSuffixes.contains(right->ja.front()))continue;
        left->ja+=token.ja+right->ja;
        left->box=united(united(left->box,r),right->box);
        left->lines={left->box};
        left->ruby.append_range(right->ruby);
        token.ja.clear();
        right->ja.clear();
    }
}

static void cardCaptions(Block& b,Rect v,bool unions,bool raid){
    auto fit=[&](int height){
        b.lines={b.box};
        b.clipped=b.singleLine=true;
        b.inkHeight=scaledInt(height,v.h,2160);
    };
    if(unions && inside(b.box,hud::unionCards.pixels(v))){
        // The portrait level and crossed swords are native. The two
        // power labels start in the same column, even on a scrolling list.
        if(b.ja.ends_with(textRules::masterPower) || b.ja.ends_with(textRules::unionPower)){
            b.ja=b.ja.ends_with(textRules::masterPower)?textRules::masterPower:textRules::unionPower;
            inset(b,v.x+scaledInt(hud::unionLabel,v.w,3840));
            fit(50);
        }else if(b.box.x<v.x+v.w*35/100 && japanese(b.ja)){
            fit(50);
            b.leading=true;
        }
    }
    if(!raid || !inside(b.box,hud::raidCard.pixels(v)))return;
    if(b.ja.starts_with(textRules::achievement) || b.ja.starts_with(textRules::achievementNoise)){
        // The much larger gold percentage shares the baseline. Its top
        // and right edges are not part of the small adjacent label.
        b.ja=textRules::achievement;
        b.box=hud::raidRate.pixels(v);
        fit(50);
    }else if(b.ja==textRules::raidEvent)fit(82);
    else if(b.ja.starts_with(textRules::remaining))fit(48);
}
// The Batch Skip list scrolls vertically. Keep each detected baseline, but
// confine the columns to the space between the rules and element badges.
static void batchSkipCaptions(const Frame& f,Rect v,Blocks& rows){
    if(!supportedView(v.w,v.h))return;
    auto hasLabel=[&](Rect area){
        return std::ranges::any_of(rows,[&](const Block& b){
            return b.ja==L"まとめてスキップ" && inside(b.box,area);
        });
    };
    // The X can disappear at small scales. The matching title and action
    // button still identify the menu independently of the list contents.
    if(!hasLabel(hudBox(v,1980,1790,2800,2000)))return;
    if(!foreground(f,v).close && !hasLabel(hudBox(v,0,0,1000,180)))return;
    auto list=hudBox(v,820,460,3000,1780);
    for(auto& b:rows){
        if(b.ja.starts_with(L"※対象コンテンツ"))b.clipped=b.singleLine=true;
        if(!inside(b.box,list))continue;
        auto fit=[&](int left,int right,int height){
            auto cell=hudBox(v,left,0,right,height);
            if(!inside(b.box,{cell.x,v.y,cell.w,v.h}))return;
            auto& r=b.box;
            int h=std::min(r.h,cell.h);
            int x=std::max(r.x,cell.x);
            r={x,r.y+(r.h-h)/2,std::min(r.right(),cell.right())-x,h};
            b.lines={r};
            b.ruby.clear(); // The dotted separator can be detected as a reading.
            b.clipped=b.singleLine=true;
        };
        if(b.ja==L"実行回数" || b.ja==L"消費")fit(2090,2340,70);
        else if(b.ja.starts_with(L"バトル"))fit(1768,2050,80);
        else if(b.ja==L"魔力解放強化")fit(1070,1482,80);
        else if(inside(b.box,hudBox(v,1100,460,1720,1780)))b.clipped=true;
    }
}
// The disabled layer card is visible underneath the tower drawer. A
// detector can span its heading and the first-reward label in one box.
void recoverTower(const Frame& f,Rect v,Blocks& rows,const ReadRegion& read){
    if(foreground(f,v).bounds.w)return;
    const auto inactive=hudBox(v,505,295,1950,820);
    const auto area=hudBox(v,1970,256,3780,1800);
    const auto seam=hudBox(v,1500,280,2310,1130);
    auto floor=[&](const Block& b){return inside(b.box,inactive) && b.ja.contains(L"鏡層");};
    auto merged=[&](const Block& b){
        return inside(b.box,seam) && b.box.x<area.x && b.box.right()>area.x &&
               (b.ja.contains(L"鏡層") || b.ja.contains(L"初回報酬"));
    };
    bool tower=false,details=false,reward=false;
    for(const auto& b:rows){
        tower|=floor(b) || (b.ja==L"タワー" && inside(b.box,hudBox(v,0,0,1600,260)));
        if(!inside(b.box,area))continue;
        details|=b.ja.starts_with(L"推奨") || b.ja.starts_with(L"パーティ") || b.ja==L"編成";
        reward|=b.ja==L"初回報酬";
    }
    if(!tower || !details)return;
    if(read && std::ranges::any_of(rows,merged)){
        for(auto& row:read(f,area))if(inside(row.box,area) && row.ja.contains(L"初回報酬")){
            std::erase_if(rows,[&](auto& b){return merged(b) && abs(b.box.y-row.box.y)<v.h/16;});
            if(!reward)rows.push_back(std::move(row));
            reward=true;
            break;
        }
    }
    if(reward)std::erase_if(rows,[&](const Block& b){return floor(b) && b.box.right()<=area.x;});
}

static void skillCardRows(Rect v,Blocks& rows){
    auto header=hudBox(v,1980,350,3750,638);
    auto body=hud::skillBody.pixels(v);
    Blocks result;
    Block paragraph{BlockKind::Ui,{},{},{}};
    std::ranges::sort(rows,{},[](auto& b){return b.box.y;});
    for(auto& row:rows){
        if(inside(row.box,header)){
            if(!japanese(row.ja))continue; // Keep separate native Lv and SP numbers.
            row.clipped=row.singleLine=true;
            result.push_back(std::move(row));
        }else if(inside(row.box,body) && row.box.bottom()<=body.bottom()+v.h/180 && row.box.h>=v.h/54){
            if(row.ja.contains(L"ブレイク") && row.ja.contains(L"削減")){
                row.singleLine=row.clipped=true;
                result.push_back(std::move(row));
                continue;
            }
            if(!japanese(row.ja))continue;
            if(!paragraph.ja.empty())paragraph.ja+=L'\n';
            paragraph.ja+=row.ja;
            paragraph.lines.push_back(row.box);
            paragraph.box=paragraph.box.w?united(paragraph.box,row.box):row.box;
            paragraph.ruby.append_range(row.ruby);
        }
    }
    if(paragraph.box.w){paragraph.clipped=true;result.push_back(std::move(paragraph));}
    rows=std::move(result);
}

void arrangeUi(const Frame& f,Rect view,Blocks& lines){
    auto modal=foreground(f,view);
    if(modal.bounds==hud::skillCard.pixels(view)){skillCardRows(view,lines);return;}
    const auto storyView=centeredView(view);
    const auto result=resultView(f,view);
    const bool wide=BattleViews(view).wide;
    const bool unions=std::ranges::find(lines,textRules::unionSearch,&Block::ja)!=lines.end();
    const bool raid=std::ranges::find(lines,textRules::raid,&Block::ja)!=lines.end();
    filterForeground(f,view,lines);
    const auto towerHeading=hudBox(view,1400,1190,2440,1380);
    const bool towerHelp=modal.bounds.w && std::ranges::any_of(lines,[&](const Block& b){
        return inside(b.box,modal.bounds) && inside(b.box,towerHeading) && b.ja.ends_with(L"タワー");
    });
    if(towerHelp){
        const auto picture=hudBox(view,880,310,2990,1200);
        const auto body=hudBox(view,660,1380,3180,1810);
        bool caption=false,diagram=false;
        for(const auto& b:lines)if(inside(b.box,modal.bounds)){
            caption|=inside(b.box,body) && b.box.w>modal.bounds.w/3;
            diagram|=inside(b.box,picture) && b.ja.contains(L"鏡層");
        }
        if(caption && diagram)std::erase_if(lines,[&](const Block& b){
            return inside(b.box,picture) && (b.ja.contains(L"鏡層") || b.ja==L"初回報酬" || b.ja==L"挑戦");
        });
    }
    batchSkipCaptions(f,view,lines);
    // Only the inventory ornament is a false digit. Quantities elsewhere are real.
    const bool inventory=std::ranges::find(lines,textRules::acquired,&Block::ja)!=lines.end();
    const bool carousel=carouselLayout(lines,view);
    const bool mission=std::ranges::any_of(lines,[&](const Block& b){
        return b.box.y<view.y+view.h*9/100 && b.box.x<view.x+view.w/4 && b.ja.ends_with(textRules::mission);
    });
    const auto [divider,partyCell]=questColumns(f,storyView,lines);
    auto tab=hud::missionTab.pixels(view);
    auto chapter=hud::chapter.pixels(view);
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
        cardCaptions(b,view,unions,raid);
        if(!wide)statCaption(b,view);
        questRowCaption(f,b,storyView,divider,partyCell,carousel,lines);
        if(!wide && mission && hud::missionSidebar(b.box,view)){
            // Selected left-sidebar tab includes the glowing diamond star (x=1.8..4.8%).
            inset(b,view.x+scaledInt(hud::arrowEnd,view.w,3840));
            b.clipped=true;
        }
        eventBonus(b,view);
        partyCaption(b,storyView,divider);
        if(!inside(b.box,tab) || !b.ja.ends_with(textRules::memory))continue;
        auto digits=b.ja.find_first_not_of(L"0123456789０１２３４５６７８９");
        if((digits!=1 && !(inventory && digits==2)) || b.ja.size()!=digits+3)continue;
        int inset=b.box.w/int(b.ja.size());
        b.box.x+=inset;b.box.w-=inset;b.lines={b.box};b.ja.erase(0,digits);
    }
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
    std::ranges::sort(lines,{},[](auto& b){return std::pair{b.box.y+b.box.h/2,b.box.x};});
    // The translucent banner can fuse adjacent detection rows. Lay out the
    // whole description together while retaining its per-line erasure masks.
    const bool touchGacha=wide && std::ranges::any_of(lines,[](auto& b){return b.ja.contains(L"ガチャを引く");});
    if(gachaMenu(f,view) || touchGacha){
        auto heading=bannerHeading.pixels(view);
        for(auto& first:lines){
            if(!inside(first.box,heading) || !(first.ja.ends_with(textRules::featureHead) || first.ja.ends_with(textRules::shortFeatureHead)))continue;
            for(auto& second:lines){
                if(!inside(second.box,heading) || !second.ja.starts_with(textRules::featureTail) ||
                   second.box.y<=first.box.y || second.box.y>first.box.bottom()+first.box.h/2)continue;
                if(first.ja.ends_with(textRules::shortFeatureHead))first.ja+=L'ー';
                first.ja+=second.ja;
                first.lines={first.box,second.box};
                first.ruby.append_range(second.ruby);
                first.box=united(first.box,second.box);
                first.clipped=true;
                second.ja.clear();
                break;
            }
        }
        auto band=touchGacha?Roi{.55,.26,.38,.20}.pixels(view):bannerBody.pixels(view);
        Block description{BlockKind::Ui,{},L"",L""};
        for(auto& row:lines){
            // A lone kanji in the PU badge fails the ordinary UI-language
            // filter. Keep it independent of the description and its mask.
            if(textRules::pickupRate(row.ja) &&
               inside(row.box,hud::questPower.pixels(view))){
                row.ko=textRules::pickupKo+row.ja.substr(3);
                row.clipped=row.singleLine=true;
                continue;
            }
            if(!row.ko.empty() || !japanese(row.ja) || !inside(row.box,band))continue;
            // A bright promo can obscure the beginning of this centered
            // line. Reflect the right edge to cover the missing prefix.
            if(row.ja.starts_with(textRules::bonusTail)){
                int left=2*(view.x+scaledInt(hud::bannerCenter,view.w,1920))-row.box.right();
                if(left<row.box.x && left>=band.x){
                    row.box.w+=row.box.x-left;
                    row.box.x=left;
                    row.ja=textRules::bonusPrefix+row.ja;
                }
            }
            if(!description.ja.empty() && scalarCount(row.ja)>3)description.ja+=L'\n';
            description.ja+=row.ja;
            int bottom=std::min(band.bottom(),row.box.bottom());
            row.box.y=std::max(band.y,row.box.y);
            row.box.h=bottom-row.box.y;
            int right=std::min(band.right(),row.box.right());
            row.box.x=std::max(band.x,row.box.x);
            row.box.w=right-row.box.x;
            description.lines.push_back(row.box);
            description.ruby.append_range(row.ruby);
            description.box=description.box.w?united(description.box,row.box):row.box;
            row.ja.clear();
        }
        if(description.box.w){
            description.clipped=true;
            lines.push_back(std::move(description));
        }
    }
    alignExchangeRows(f,view,lines);
    isolateCells(f,lines);
    Blocks groups;
    auto hud=SceneRouter::anchors(f,view);
    bool battle=hud==SceneKind::BattleCommand || hud==SceneKind::BattleAction;
    // Battle numbers can sit between two independently recovered buffs.
    if(!battle)joinInlineNumbers(lines);
    bool corridor=guideLayout(f,view)==GuideLayout::Corridor;
    for(auto& line:lines){
        if(line.ja.empty() || rejectOrFitStatus(f,line))continue;
        Rect r=line.box;
        if(!line.ko.empty() || (guideRow(r,view) && (inputProfile(f).keyboard || japanese(line.ja)))){
            groups.push_back(std::move(line));
            continue;
        }
        if(!cleanUiLine(line,1.f,view,battle))continue;
        if(line.lines.empty())line.lines.push_back(line.box);
        if(standaloneRow(line) || (battle && actionBanner(r,view)) ||
           (line.ja.contains(textRules::duty) || line.ja.contains(textRules::bookTitle)) ||
           (corridor && inside(r,pickupBand.pixels(view)))){
            if(uiLabel(line.ja))groups.push_back(std::move(line));
            continue;
        }
        r=line.box;
        Block* match=nullptr;
        int best=INT_MAX;
        for(auto& g:groups){
            if(!g.ko.empty() || g.lines.empty() || standaloneRow(g))continue;
            auto p=g.lines.back();
            int gap=r.y-p.bottom(),h=std::max(p.h,r.h);
            int dx=abs(r.x-p.x),center=abs(2*(r.x-p.x)+r.w-p.w)/2;
            // A name below a Kioku title can include the outline of its
            // plate. Accept that extra height only for a tightly aligned pair.
            if(wide && modal.bounds.w && line.ja==L"できます。" && center<h && gap>=-h/3 && gap<=h &&
               inside(p,modal.bounds) && inside(r,modal.bounds)){
                match=&g;
                break;
            }
            bool card=g.ja.ends_with(textRules::memorySuffix) && gap<=0 && center<=h/4 && std::min(p.h,r.h)*5>=h*3;
            if(gap< -h/3 || gap>h/2 || (!card && std::min(p.h,r.h)*3<h*2) || g.lines.size()>=6 ||
                line.ja.starts_with(textRules::level) || guideRow(p,view))continue;
            bool continuation=tail(g.ja,line.ja);
            if(continuation && dx>h/2)continue;
            bool pair=std::max(p.w,r.w)<result.w/5 && !continuation;
            int offset=pair?std::min(dx,center):dx;
            if(offset>h*2/3 || std::min(r.right(),p.right())<=std::max(r.x,p.x))continue;
            int score=offset+abs(gap);
            if(score<best){best=score;match=&g;}
        }
        bool wrap=match && (tail(match->ja,line.ja) || line.ja==L"できます。");
        if(!wrap && (!uiLabel(line.ja) || r.h>r.w*2))continue;
        if(!match){groups.push_back(std::move(line));continue;}
        if(towerHelp && wrap && line.ja==L"う。")recoverTowerKana(f,modal.bounds,*match);
        match->box=united(match->box,r);
        if(!wrap)match->ja+=L'\n';
        match->ja+=line.ja;match->lines.push_back(r);
        match->ruby.append_range(line.ruby);
    }
    for(auto& b:groups)if(b.ko.empty() && !guideRow(b.box,view))recoverTail(f,view,b);
    // Baseline buckets make a row of cards read left to right despite OCR jitter.
    std::ranges::sort(groups,{},[](auto& b){return b.box.y;});
    for(auto first=groups.begin();first!=groups.end();){
        auto end=first+1;
        while(end!=groups.end() && end->box.y-first->box.y<=view.h/90)++end;
        std::sort(first,end,[](auto& a,auto& b){return a.box.x<b.box.x;});first=end;
    }
    lines=std::move(groups);
}
}
