#include "ui_grouping_internal.h"
#include "madodra_text_rules.h"

namespace md {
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

namespace ui_detail {
// The thin divider is a low-contrast ridge with quiet pixels on both
// sides. A letter stem is brighter and does not span both outer ends.
int verticalRule(const Frame& f,Rect search,int low,int high,int required){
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

static bool recommendation(const Block& b,Rect view){
    return textRules::powerValue(b.ja) &&
           inside(b.box,hud::questCards.pixels(view));
}
bool carouselLayout(const Blocks& rows,Rect view){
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

QuestColumns questColumns(const Frame& f,Rect v,const Blocks& rows){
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

void partyCaption(Block& b,Rect view,int divider){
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

void questRowCaption(const Frame& f,Block& b,Rect view,QuestColumns columns,bool carousel,const Blocks& rows){
    const auto [divider,partyCell]=columns;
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
}

Rect missingQuestPartyName(const Frame& f,Rect v,const Blocks& rows){
    using namespace ui_detail;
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
}
