#include "ui_grouping_internal.h"
#include "madodra_text_rules.h"

namespace md::ui_detail {
void statCaption(Block& b,Rect v){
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

// Floating status tags also appear while the action keys are changing.
// Look for a repeated phonetic run and a colored badge embedded between
// the letters. Leave the whole composite native when the tags collide.
bool rejectOrFitStatus(const Frame& f,Block& b){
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

// Some detectors return the sign and digits as a separate box. Require
// two close Japanese neighbours on the same baseline, not a table value.
void joinInlineNumbers(Blocks& lines){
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
}
