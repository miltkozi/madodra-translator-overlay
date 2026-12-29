#pragma once
#include "geometry.h"

namespace md {
inline bool hasRubyBase(std::wstring_view text,Rect base,Rect ruby){
    const int left=std::max(ruby.x,base.x),right=std::min(ruby.right(),base.right());
    if(left>=right || text.empty())return false;
    // Map the intersection to character cells, allowing one extra cell on
    // each side for OCR padding and proportional glyph widths.
    size_t first=size_t(left-base.x)*text.size()/base.w;
    size_t last=(size_t(right-base.x)*text.size()+base.w-1)/base.w;
    if(first)--first;
    if(last<text.size())++last;
    return std::ranges::any_of(text.substr(first,last-first),[](wchar_t ch){
        return (ch>=0x4e00 && ch<=0x9fff) || ch==0x3005;
    });
}
inline bool jp(wchar_t c){
    return (c>=0x3041&&c<=0x3096)||(c>=0x30a1&&c<=0x30fa)||(c>=0x3400&&c<=0x9fff)||(c>=0xff66&&c<=0xff9d);
}
}
