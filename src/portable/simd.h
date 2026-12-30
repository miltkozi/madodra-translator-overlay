#pragma once
#include <algorithm>
#include <cstdint>
#include <span>
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define MADODRA_SSE2
#include <emmintrin.h>
#elif defined(__ARM_NEON) && defined(__aarch64__) && !defined(__AARCH64EB__)
#define MADODRA_NEON64
#include <arm_neon.h>
#endif

namespace md::simd {
#ifdef MADODRA_SSE2
inline __m128i load(const void* p){return _mm_loadu_si128(static_cast<const __m128i*>(p));}
inline void store(void* p,__m128i v){_mm_storeu_si128(static_cast<__m128i*>(p),v);}

// Exact round-to-nearest for products of bytes. Even t + (t >> 8) fits in 16 bits.
inline __m128i scaleWords(__m128i channels,__m128i factors){
    auto t=_mm_add_epi16(_mm_mullo_epi16(channels,factors),_mm_set1_epi16(128));
    return _mm_srli_epi16(_mm_add_epi16(t,_mm_srli_epi16(t,8)),8);
}
inline __m128i scalePixels(__m128i pixels,__m128i alpha){
    // Each factor occupies the low word of a dword. Spread it over BGRA.
    auto pairs=_mm_or_si128(alpha,_mm_slli_epi32(alpha,16));
    auto zero=_mm_setzero_si128();
    auto lo=scaleWords(_mm_unpacklo_epi8(pixels,zero),_mm_unpacklo_epi32(pairs,pairs));
    auto hi=scaleWords(_mm_unpackhi_epi8(pixels,zero),_mm_unpackhi_epi32(pairs,pairs));
    return _mm_packus_epi16(lo,hi);
}
#elif defined(MADODRA_NEON64)
inline uint8x8_t scaleBytes(uint8x8_t channels,uint8x8_t alpha){
    auto t=vaddq_u16(vmull_u8(channels,alpha),vdupq_n_u16(128));
    return vshrn_n_u16(vsraq_n_u16(t,t,8),8);
}
#endif

// Straight RGBA/BGRA to little-endian PBGRA. Return the scalar tail offset.
inline int premultiply(const uint8_t* src,uint32_t* dst,int width,bool rgba){
    int x=0;
#ifdef MADODRA_SSE2
    for(;x+4<=width;x+=4){
        auto p=load(src+4*x);
        if(rgba){
            auto rb=_mm_and_si128(p,_mm_set1_epi32(0x00ff00ff));
            p=_mm_or_si128(_mm_andnot_si128(_mm_set1_epi32(0x00ff00ff),p),
                           _mm_or_si128(_mm_slli_epi32(rb,16),_mm_srli_epi32(rb,16)));
        }
        auto alpha=_mm_srli_epi32(p,24);
        // Scaling an opaque alpha channel by a restores the original a.
        if(_mm_movemask_epi8(_mm_cmpeq_epi32(alpha,_mm_set1_epi32(255)))!=0xffff)
            p=scalePixels(_mm_or_si128(p,_mm_slli_epi32(_mm_set1_epi32(255),24)),alpha);
        store(dst+x,p);
    }
#elif defined(MADODRA_NEON64)
    for(;x+16<=width;x+=16){
        auto p=vld4q_u8(src+4*x);
        if(rgba)std::swap(p.val[0],p.val[2]);
        auto a=p.val[3];
        if(vminvq_u8(a)!=255){
            for(int i=0;i<3;++i){
                auto c=p.val[i];
                p.val[i]=vcombine_u8(scaleBytes(vget_low_u8(c),vget_low_u8(a)),
                                     scaleBytes(vget_high_u8(c),vget_high_u8(a)));
            }
        }
        vst4q_u8(reinterpret_cast<uint8_t*>(dst+x),p);
    }
#else
    (void)src;(void)dst;(void)width;(void)rgba;
#endif
    return x;
}

inline void project(const uint32_t* row,std::span<uint16_t> peaks){
    size_t i=0;
#ifdef MADODRA_SSE2
    for(;i+8<=peaks.size();i+=8){
        auto a=load(row+i),b=load(row+i+4);
        auto bytes=_mm_set1_epi32(255);
        auto blue=_mm_packs_epi32(_mm_and_si128(a,bytes),_mm_and_si128(b,bytes));
        auto green=_mm_packs_epi32(_mm_and_si128(_mm_srli_epi32(a,8),bytes),_mm_and_si128(_mm_srli_epi32(b,8),bytes));
        auto red=_mm_packs_epi32(_mm_and_si128(_mm_srli_epi32(a,16),bytes),_mm_and_si128(_mm_srli_epi32(b,16),bytes));
        auto rg=_mm_add_epi16(red,_mm_add_epi16(green,green));
        auto raw=_mm_add_epi16(blue,_mm_mullo_epi16(rg,_mm_set1_epi16(3)));
        // All weighted sums are in [0,2550], so signed SSE2 max is exact.
        store(peaks.data()+i,_mm_max_epi16(load(peaks.data()+i),raw));
    }
#elif defined(MADODRA_NEON64)
    for(;i+8<=peaks.size();i+=8){
        auto p=vld4_u8(reinterpret_cast<const uint8_t*>(row+i));
        auto raw=vmlal_u8(vmovl_u8(p.val[0]),p.val[1],vdup_n_u8(6));
        raw=vmlal_u8(raw,p.val[2],vdup_n_u8(3));
        vst1q_u16(peaks.data()+i,vmaxq_u16(vld1q_u16(peaks.data()+i),raw));
    }
#endif
    for(;i<peaks.size();++i){
        auto p=row[i];
        peaks[i]=std::max(peaks[i],uint16_t(3*(p>>16&255)+6*(p>>8&255)+(p&255)));
    }
}

// Count strict threshold crossings, optionally stopping at the first block
// that reaches the decision limit. No POPCNT or unsigned SSE4 comparison.
template<int threshold,int limit=0>
inline int differences(const uint8_t* a,const uint8_t* b,size_t count){
    size_t i=0;
    int hits=0;
#ifdef MADODRA_SSE2
    auto sum=_mm_setzero_si128();
    auto total=[](__m128i v){return _mm_cvtsi128_si32(v)+_mm_cvtsi128_si32(_mm_srli_si128(v,8));};
    for(;i+16<=count;i+=16){
        auto x=load(a+i),y=load(b+i);
        auto delta=_mm_or_si128(_mm_subs_epu8(x,y),_mm_subs_epu8(y,x));
        auto above=_mm_subs_epu8(delta,_mm_set1_epi8(threshold));
        auto ones=_mm_min_epu8(above,_mm_set1_epi8(1));
        sum=_mm_add_epi64(sum,_mm_sad_epu8(ones,_mm_setzero_si128()));
        if constexpr(limit)if(total(sum)>=limit)return limit;
    }
    hits=total(sum);
#elif defined(MADODRA_NEON64)
    for(;i+16<=count;i+=16){
        auto delta=vabdq_u8(vld1q_u8(a+i),vld1q_u8(b+i));
        hits+=vaddvq_u8(vshrq_n_u8(vcgtq_u8(delta,vdupq_n_u8(threshold)),7));
        if constexpr(limit)if(hits>=limit)return limit;
    }
#endif
    for(;i<count;++i){
        hits+=a[i]>b[i]+threshold || b[i]>a[i]+threshold;
        if constexpr(limit)if(hits>=limit)return limit;
    }
    return hits;
}
}
