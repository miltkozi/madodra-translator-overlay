#pragma once
#include "geometry.h"
#include "portable/unicode.h"

namespace md {
inline bool supplementaryKanji(uint32_t c){
    return (c>=0x20000 && c<=0x2a6df) || (c>=0x2a700 && c<=0x2ee5f) ||
           (c>=0x2f800 && c<=0x2fa1f) || (c>=0x30000 && c<=0x3347f);
}
inline bool hasRubyBase(std::wstring_view text,Rect base,Rect ruby){
    const int left=std::max(ruby.x,base.x),right=std::min(ruby.right(),base.right());
    if(left>=right || text.empty())return false;
    // Map the intersection to character cells, allowing one extra cell on
    // each side for OCR padding and proportional glyph widths.
    const size_t cells=scalarCount(text);
    size_t first=size_t(left-base.x)*cells/base.w;
    size_t last=(size_t(right-base.x)*cells+base.w-1)/base.w;
    if(first)--first;
    if(last<cells)++last;
    for(size_t i=0;i<last;++i){
        auto ch=takeScalar(text);
        if(i>=first && ((ch>=0x4e00 && ch<=0x9fff) || ch==0x3005 || supplementaryKanji(ch)))return true;
    }
    return false;
}
inline bool jp(uint32_t c){
    if(c>0xffff)return supplementaryKanji(c) || (c>=0x1b000 && c<=0x1b16f);
    return (c>=0x3041&&c<=0x3096)||(c>=0x30a1&&c<=0x30fa)||(c>=0x3400&&c<=0x9fff)||(c>=0xff66&&c<=0xff9d);
}
}
