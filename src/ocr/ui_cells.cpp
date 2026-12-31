#include "ui_text_detail.h"

namespace md::ui_detail {
namespace {
using View=std::wstring_view;
constexpr View digits=L"0123456789０１２３４５６７８９";

// Keep numeric detections as evidence until grouping, even though they
// will not be translated. Two aligned label/value pairs establish a table.
void markTable(Blocks& rows){
    struct Pair { Rect label,value; };
    std::vector<Pair> pairs;
    for(auto& value:rows){
        if(value.ja.empty() || value.ja.find_first_not_of(L"0123456789０１２３４５６７８９,%.+-，％．＋－")!=Str::npos ||
           value.ja.find_first_of(digits)==Str::npos)continue;
        auto v=value.box;
        Rect closest{};
        for(auto& row:rows){
            auto r=row.box;
            if(r.right()+r.h>v.x || r.right()<=closest.right() || !uiLabel(row.ja))continue;
            if(abs(2*(r.y-v.y)+r.h-v.h)>r.h/2 || std::min(r.h,v.h)*3<std::max(r.h,v.h)*2)continue;
            closest=r;
        }
        if(closest.w)pairs.push_back({closest,v});
    }
    for(auto [label,value]:pairs){
        int h=label.h;
        if(!std::ranges::any_of(pairs,[&](const Pair& p){
            int dy=abs(p.label.y-label.y);
            return dy>=h*2/3 && dy<=h*3 && abs(p.label.x-label.x)<h/2 &&
                   abs(p.value.right()-value.right())<h/2;
        }))continue;
        // An indented detail or a row with an undetected single digit
        // keeps its own baseline, directly beneath the aligned label.
        for(auto& row:rows){
            auto r=row.box;
            if(!uiLabel(row.ja) || abs(r.x-label.x)>h/2 || r.right()>=value.x ||
               r.y<label.y || r.y>label.bottom()+h/2 || r.h*3<2*h || r.h*2>3*h)continue;
            row.leading=row.clipped=row.singleLine=true;
        }
    }
}

// Find a warm, isolated leading glyph followed by neutral lettering.
// Insist on a full icon cell, a dark gutter and enough width for the text.
void protectIcon(const Frame& f,Block& b){
    auto r=b.box;
    if(b.clipped || b.ja.size()<2 || b.ja.size()>10 || r.w<2*r.h ||
       !std::ranges::all_of(b.ja,[](wchar_t c){return kana(c) || c==L'ー' || (c>=0x4e00 && c<=0x9fff);}))return;
    int gold=0,last=-1,gutter=-1;
    for(int x=0;x<std::min(r.w,3*r.h/2);++x){
        int warm=0,white=0,dark=0;
        for(int y=r.y;y<r.bottom();++y){
            auto p=f.pixels()[size_t(y)*f.w+r.x+x];
            int red=p>>16&255,green=p>>8&255,blue=p&255;
            warm+=red>185 && green>160 && red-blue>34 && green-blue>15;
            white+=std::min({red,green,blue})>190 && abs(red-blue)<30;
            dark+=luminance(p)<110;
        }
        if(warm>=std::max(1,r.h/16)){++gold;last=x;}
        else if(dark*2>r.h && !white)gutter=x;
        // A polished rim can have white highlights inside the warm run.
        if(white<std::max(1,r.h/20) || x-last<r.h/8 || x<r.h*2/3)continue;
        if(gutter>last && gold>=r.h/3 && (r.w-x)*5>=int(b.ja.size())*r.h*2){
            // A gold title over a glint can also have a short white gap.
            // Confirm neutral strokes throughout the remaining label.
            int neutral=0,tinted=0;
            for(int y=r.y;y<r.bottom();++y)for(int i=r.x+x;i<r.right();++i){
                auto p=f.pixels()[size_t(y)*f.w+i];
                if(luminance(p)<185)continue;
                if(abs(int(p>>16&255)-int(p&255))<30)++neutral;
                else ++tinted;
            }
            if(neutral<=tinted)return;
            inset(b,r.x+(last+2*x)/3);
            b.clipped=b.singleLine=true;
        }
        break;
    }
}

// Measure actual lettering rather than padded detector boxes. Approximate
// advances only locate the search window; cuts must lie in an ink-free gap.
struct Ink {
    std::vector<int> columns;
    int top,bottom,left,right;
    Ink(const Frame& f,Rect r):columns(r.w),top(r.h),bottom(0),left(r.w),right(0){
        for(int y=0;y<r.h;++y){
            auto p=f.pixels().data()+size_t(r.y+y)*f.w+r.x;
            int count=0;
            for(int x=0;x<r.w;++x){
                int red=p[x]>>16&255,green=p[x]>>8&255,blue=p[x]&255;
                if(red+green+blue<585 && !(green>148 && blue>red+32))continue;
                ++columns[x];++count;
                left=std::min(left,x);right=std::max(right,x+1);
            }
            if(count>=std::max(1,r.w/75)){top=std::min(top,y);bottom=y+1;}
        }
    }
    int gap(int position,int total,bool faded=false)const{
        // Spent attempts are greyed out. Those digits need not register
        // as bright ink, so estimate the fraction from the whole detection.
        int expected=faded?scaledInt(int(columns.size()),position,total):left+scaledInt(right-left,position,total);
        int best=0,distance=(bottom-top)/4+1;
        for(int x=left;x<right;){
            if(columns[x]){++x;continue;}
            int begin=x;
            while(x<right && !columns[x])++x;
            int center=(begin+x)/2;
            if(faded && x-begin<std::max(2,(bottom-top)/5))continue;
            if(abs(center-expected)<distance){distance=abs(center-expected);best=center;}
        }
        return best;
    }
};

void isolateNumber(const Frame& f,Block& b,Blocks& suffixes){
    Str compact=b.ja;
    if(compact.starts_with(L"挑戦可能")){
        std::erase(compact,L' ');
        std::erase(compact,L'　');
    }
    View s=compact;
    auto first=s.find_first_of(digits);
    if(first==s.npos)return;
    auto end=s.find_first_not_of(digits,first);
    if(end==s.npos)return;
    bool bonus=first>1 && (s[first-1]==L'+' || s[first-1]==L'＋');
    if(bonus){
        // A signed percentage belongs to the skill sentence, including
        // any duration or stack count following the percent sign.
        if(s[end]==L'%' || s[end]==L'％')return;
        --first;
        if(!uiLabel(s.substr(0,first)) || !uiLabel(s.substr(end)))return;
    }else if(first && (s[end]==L'/' || s[end]==L'／') && end+1<s.size() && s.find_first_not_of(digits,end+1)==s.npos){
        if(!uiLabel(s.substr(0,first)))return;
        end=s.size();
    }else if(first || !b.leading || !uiLabel(s.substr(end)))return;
    auto r=b.box;
    Ink ink(f,r);
    int span=ink.bottom-ink.top;
    if(span<r.h/3 || span>r.h*9/10)return;
    int prefix=int(scalarCount(s.substr(0,first)))*10,number=int(end-first)*6;
    int total=prefix+number+int(scalarCount(s.substr(end)))*10;
    bool faded=end==s.size() && s.substr(0,first)==L"挑戦可能" && ink.right<r.w-span;
    int left=first?ink.gap(prefix,total,faded):0;
    int right=end<s.size()?ink.gap(prefix+number,total):r.w;
    if((first && !left) || right<=left || (end<s.size() && r.w-right<span))return;
    // Leave the sign, digits, slash and their original color untouched.
    int pad=std::max(1,span/5);
    int y=std::max(0,ink.top-pad),h=std::min(r.h,ink.bottom+pad)-y;
    auto place=[&](Block& row,View text,int start,int stop){
        row.ja=trim(Str(text));
        row.box={r.x+start,r.y+y,stop-start,h};
        row.lines={row.box};
        row.singleLine=row.clipped=true;
    };
    if(bonus){
        suffixes.push_back(b);
        place(suffixes.back(),s.substr(end),right,std::min(r.w,ink.right+pad));
    }
    if(first)place(b,s.substr(0,first),std::max(0,ink.left-pad),left);
    else place(b,s.substr(end),right,r.w);
}

// Recognizers can include the small emblem before the level token.
bool levelToken(View s){
    if(s.size()>4 && (s[1]==L'L' || s[1]==L'l') && !iswalnum(s.front()))s.remove_prefix(1);
    return s.size()>3 && (s[0]==L'L' || s[0]==L'l') && (s[1]==L'V' || s[1]==L'v') &&
           s[2]==L'.' && s.find_first_not_of(digits,3)==s.npos;
}

// Pair signed ribbons with the level below each avatar. A missing level
// can be inferred only at the next (or intermediate) aligned ribbon.
void playerCards(Blocks& rows){
    struct Card { Block* ribbon; Rect level; Str prefix; bool fragment; };
    std::vector<Card> cards;
    std::vector<Rect> levels;
    for(auto& b:rows)if(levelToken(b.ja))levels.push_back(b.box);
    if(levels.size()<2)return;
    for(auto& b:rows){
        View s=b.ja;
        auto plus=s.find_first_of(L"+＋");
        if(plus==s.npos || !plus || plus+1>=s.size() || !digits.contains(s[plus+1]))continue;
        auto r=b.box;
        Rect level{};
        for(auto a:levels){
            int dy=a.y-r.y;
            if(abs(r.x-a.x)<2*a.h && dy>=2*a.h && dy<=7*a.h && r.w>a.w &&
               (!level.w || a.y<level.y))level=a;
        }
        auto unit=s.find_first_not_of(digits,plus+1);
        // Only mixed OCR debris between digits and a Japanese unit is
        // suspicious. Preserve plain quantities and units such as % or pt.
        if(unit==s.npos || !japanese(s.substr(unit)) || s[unit]==L'%' || s[unit]==L'％')continue;
        bool fragment=s[unit]<128 && japanese(s.substr(unit+1));
        cards.push_back({&b,level,Str(s.substr(0,plus)),fragment});
    }
    // Short labels still need an exact match. A single glyph may vary
    // on otherwise aligned ribbons; the sign is not part of the label.
    auto samePrefix=[](View a,View b){
        if(scalarCount(a)!=scalarCount(b) || scalarCount(a)<3)return a==b;
        int differences=0;
        while(!a.empty())if(takeScalar(a)!=takeScalar(b) && ++differences>1)return false;
        return true;
    };
    // Find the two closest confirmed cards in the same column. Never
    // use an inferred location as evidence for another prediction.
    for(auto& card:cards){
        auto r=card.ribbon->box;
        const Card *first=nullptr,*second=nullptr;
        auto distance=[&](const Card* c){return abs(c->ribbon->box.y-r.y);};
        for(auto& peer:cards){
            if(!peer.level.w || peer.fragment ||
               abs(peer.ribbon->box.x-r.x)>=std::max(peer.ribbon->box.h,r.h) ||
               !samePrefix(peer.prefix,card.prefix))continue;
            if(!first || distance(&peer)<distance(first)){
                second=first;
                first=&peer;
            }else if(!second || distance(&peer)<distance(second))second=&peer;
        }
        if(!second)continue;
        if(first->ribbon->box.y>second->ribbon->box.y)std::swap(first,second);
        auto u=first->ribbon->box,v=second->ribbon->box;
        int pitch=v.y-u.y,offset=r.y-u.y,h=std::max(u.h,v.h);
        if(pitch<3*h || abs(first->level.x-second->level.x)>h ||
           abs(second->level.y-first->level.y-pitch)>h/2)continue;
        Rect avatar=card.level;
        if(!avatar.w || card.fragment){
            if(std::min({abs(offset+pitch),abs(offset-2*pitch),abs(2*offset-pitch)})>h/2)continue;
            if(card.fragment){
                if(r.h*7>=6*std::min(u.h,v.h) || r.w>=std::min(u.w,v.w) || r.y>=u.y)continue;
                card.ribbon->ja.clear();
            }
            if(!avatar.w){
                avatar=first->level;
                avatar.y+=offset;
            }
        }
        int gap=avatar.y-r.y;
        for(auto& row:rows){
            int dx=row.box.x-avatar.right(),dy=avatar.y-row.box.y;
            if(dx>0 && dx<2*avatar.h && dy*2>=gap && dy*10<=gap*9 && uiLabel(row.ja))row.ja.clear();
        }
    }
}
}

void measurePartyPrefix(const Frame& f,Block& b){
    if(b.ja.size()!=5 || (!b.ja.ends_with(L"パーティ") && !b.ja.ends_with(L"パーテイ")))return;
    Block label=b;
    label.ja=L"パーティ";
    protectIcon(f,label);
    if(label.clipped)b=std::move(label);
}

void isolateCells(const Frame& f,Blocks& rows){
    markTable(rows);
    playerCards(rows);
    Blocks suffixes;
    for(auto& b:rows){
        auto r=b.box;
        if(b.ja.empty() || !b.ko.empty() || b.lines.size()>1 || r.h<8 || r.w<1 ||
           r.x<0 || r.y<0 || r.right()>f.w || r.bottom()>f.h)continue;
        protectIcon(f,b);
        isolateNumber(f,b,suffixes);
    }
    rows.append_range(std::move(suffixes));
}
}
