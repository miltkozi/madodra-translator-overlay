#pragma once
#include "ui_ocr.h"

namespace md {
namespace ui_detail {
#if defined(__ELF__) && defined(__GNUC__)
#pragma GCC visibility push(hidden)
#endif

void isolateCells(const Frame&,Blocks&);
void measurePartyPrefix(const Frame&,Block&);
inline bool kana(wchar_t c){return (c>=L'ぁ' && c<=L'ゖ') || (c>=L'ァ' && c<=L'ヺ');}
inline bool protectedCommand(const Str& s) {
    if(s.empty())return false;
    if(knownUiTerm(s))return true;
    if(s.size()>2)return false;
    static constexpr std::wstring_view common[]={L"戻",L"次",L"前",L"戻る",L"次へ",L"編成",L"挑戦",
        L"強化",L"一覧",L"詳細",L"有償",L"無償",L"報酬",L"購入",L"決定",L"確認",L"倍速",L"装備",L"育成",
        L"設定",L"売却"};
    return std::ranges::find(common,s)!=std::end(common);
}
// Preserve individual source baselines when cutting a leading icon.
inline void inset(Block& b,int left){
    if(left<=b.box.x || left>=b.box.right())return;
    auto clip=[&](Rect& r){
        int x=std::max(left,r.x);
        r.w=std::max(0,r.right()-x);
        r.x=x;
    };
    clip(b.box);
    for(auto& r:b.lines)clip(r);
    std::erase_if(b.lines,[](Rect r){return !r.w;});
    if(b.lines.empty())b.lines={b.box};
}
inline bool malformedRank(std::wstring_view s){
    if(!s.contains(L"Ra") && !s.contains(L"ンクの報酬"))return false;
    // A suffix from a split reward description is not a standalone label.
    if(s.contains(L"Rankの報酬")){
        if(!s.starts_with(L"クエストRankは") && !s.starts_with(L"ピュエラピクトゥーラRank"))return true;
    }
    return s.starts_with(L"トRa") || std::ranges::any_of(s,[](wchar_t c){
        return c>=0xc0 && c<=0x24f && c!=L'×' && c!=L'÷';
    });
}

#if defined(__ELF__) && defined(__GNUC__)
#pragma GCC visibility pop
#endif
}
}
