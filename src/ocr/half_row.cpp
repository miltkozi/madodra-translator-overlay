#include "ui_ocr.h"
#include "portable/simd.h"

namespace md {
void halfRow(const uint32_t* top, const uint32_t* bottom, std::span<uint32_t> out) {
    int x = 0, w = int(out.size());
#ifdef MADODRA_SSE2
    auto pair=[&](int i){
        auto load=[](const uint32_t* p){return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));};
        // Round once across all four pixels. Two unsigned averages
        // round upward twice and bias thin, anti-aliased strokes.
        auto a=load(top+i),b=load(bottom+i),zero=_mm_setzero_si128();
        auto lo=_mm_add_epi16(_mm_unpacklo_epi8(a,zero),_mm_unpacklo_epi8(b,zero));
        auto hi=_mm_add_epi16(_mm_unpackhi_epi8(a,zero),_mm_unpackhi_epi8(b,zero));
        auto sum=_mm_add_epi16(_mm_unpacklo_epi64(lo,hi),_mm_unpackhi_epi64(lo,hi));
        return _mm_packus_epi16(_mm_srli_epi16(_mm_add_epi16(sum,_mm_set1_epi16(2)),2),zero);
    };
    for(;x+4<=w;x+=4){
        auto v=_mm_unpacklo_epi64(pair(2*x),pair(2*x+4));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out.data()+x),v);
    }
#endif
    for (; x < w; ++x) {
        uint32_t pixel = 0;
        int i = 2 * x;
        for (int shift = 0; shift < 32; shift += 8) {
            auto channel = [shift](uint32_t p) { return (p >> shift) & 255u; };
            auto sum = channel(top[i]) + channel(top[i+1]) + channel(bottom[i]) + channel(bottom[i+1]);
            pixel |= ((sum + 2u) / 4u) << shift;
        }
        out[x] = pixel;
    }
}
}
