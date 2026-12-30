#pragma once
#include "result.h"

namespace md {
// Native wide strings internally. UTF-8 is the sole bridge encoding.
// A zero scalar indicates malformed input (including embedded NUL).
inline uint32_t takeScalar(std::wstring_view& text)noexcept{
    auto c=uint32_t(text.front());
    text.remove_prefix(1);
    if constexpr(sizeof(wchar_t)==2){
        if(c>=0xd800 && c<=0xdbff && !text.empty()){
            auto lo=uint32_t(text.front());
            if(lo<0xdc00 || lo>0xdfff)return 0;
            text.remove_prefix(1);
            return 0x10000+((c-0xd800)<<10)+(lo-0xdc00);
        }
    }
    return c>0x10ffff || (c>=0xd800 && c<=0xdfff)?0:c;
}
inline uint32_t scalarAt(std::wstring_view text,size_t index){
    if constexpr(sizeof(wchar_t)==2){
        if(index && text[index]>=0xdc00 && text[index]<=0xdfff)--index;
    }
    text.remove_prefix(index);
    return takeScalar(text);
}
inline size_t utf16Length(std::wstring_view s){
    if constexpr(sizeof(wchar_t)==2)return s.size();
    else return s.size()+size_t(std::ranges::count_if(s,[](uint32_t ch){return ch>0xffff;}));
}
inline size_t scalarCount(std::wstring_view s){
    if constexpr(sizeof(wchar_t)==4)return s.size();
    size_t n=0;
    while(!s.empty()){takeScalar(s);++n;}
    return n;
}
inline std::wstring_view scalarPrefix(std::wstring_view text,size_t limit)noexcept{
    auto rest=text;
    while(limit && !rest.empty()){
        auto next=rest;
        if(!takeScalar(next))break;
        rest=next;
        --limit;
    }
    return text.substr(0,text.size()-rest.size());
}
Str utf8ToStr(std::string_view);
std::string strToUtf8(std::wstring_view);
bool validTranslationText(std::wstring_view)noexcept;
}
