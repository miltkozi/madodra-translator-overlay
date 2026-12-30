#include "test_frames.h"

namespace md {
namespace {
// Retain the pre-optimization implementation as the independent byte oracle.
OwnedFrame referenceScale(const Frame& f,int width,int height){
    OwnedFrame dst(width,height?height:width*9/16);
    for(int j=0;j<dst.h;++j)for(int i=0;i<dst.w;++i){
        int left=i*f.w,right=left+f.w,top=j*f.h,bottom=top+f.h;
        uint64_t sum[3]{};
        for(int y=top/dst.h;y*dst.h<bottom;++y){
            int dy=std::min(bottom,(y+1)*dst.h)-std::max(top,y*dst.h);
            for(int x=left/dst.w;x*dst.w<right;++x){
                int dx=std::min(right,(x+1)*dst.w)-std::max(left,x*dst.w);
                auto px=f.pixels()[size_t(y)*f.w+x];
                for(int c=0;c<3;++c)sum[c]+=uint64_t(dx*dy)*((px>>(8*c))&255);
            }
        }
        auto& px=dst.data[size_t(j)*dst.w+i];
        int weight=f.w*f.h;
        px=0xff000000u;
        for(int c=0;c<3;++c)px|=UINT32((sum[c]+weight/2)/weight)<<(8*c);
    }
    return dst;
}
const bool compareScales=GetEnvironmentVariableW(L"MADODRA_SCALE_PARITY",nullptr,0)>0;
std::atomic_size_t comparisons{};
void verifyScale(const Frame& f,const Frame& scaled){
    if(!compareScales)return;
    auto expected=referenceScale(f,scaled.w,scaled.h);
    require(std::ranges::equal(expected.data,scaled.pixels()),"Area scaling byte mismatch");
    ++comparisons;
}

struct Axis {
    int cell;
    uint32_t fraction;
};
std::vector<Axis> axis(int src,int dst){
    std::vector<Axis> points;
    points.reserve(size_t(dst)+1);
    for(int i=0;i<=dst;++i){
        int cell=std::min(src-1,i*src/dst);
        points.push_back({cell,uint32_t(i*src-cell*dst)});
    }
    return points;
}

// floor(2^32 / divisor) underestimates a 32-bit quotient by at most one.
struct Average {
    uint32_t weight;
    uint64_t reciprocal;
    explicit Average(int area):weight(area),reciprocal((1ull<<32)/weight){}
    uint32_t operator()(uint32_t value) const {
        value+=weight/2;
        uint32_t q=uint32_t((value*reciprocal)>>32);
        return q+(value-q*weight>=weight);
    }
};
bool supported(const Frame& f){
    return uint64_t(f.w)*f.h*255+uint64_t(f.w)*f.h/2<=UINT32_MAX;
}
}

// For large sweeps, integrate once per immutable source. A corner is the
// integral interpolated in both axes, multiplied by dst.w*dst.h. Do all
// arithmetic modulo 2^32. After differencing the four corners each channel
// is in [0,255*source area], so the residue is the exact original sum.
AreaScaler::AreaScaler(const Frame& f):source(f){
    if(!supported(f))return;
    sums.resize(size_t(f.w+1)*(f.h+1));
    auto data=f.pixels();
    for(int y=0;y<f.h;++y){
        auto* prev=sums.data()+size_t(y)*(f.w+1);
        auto* row=prev+f.w+1;
        Pixel sum{};
        for(int x=0;x<f.w;++x){
            auto p=data[size_t(y)*f.w+x];
            sum.b+=p&255;
            sum.g+=(p>>8)&255;
            sum.r+=(p>>16)&255;
            row[x+1]={sum.b+prev[x+1].b,sum.g+prev[x+1].g,sum.r+prev[x+1].r};
        }
    }
}

// Produce one immutable frame per height, then discard it as soon as all
// consumers have inspected it. Explicit heights avoid double rounding.
void AreaScaler::heights(int first,int last,const std::function<void(const Frame&)>& inspect) const {
    parallelFor(first,last+1,[&](int h){inspect(scale(MulDiv(h,16,9),h));});
}

OwnedFrame AreaScaler::scale(int width,int height) const {
    if(sums.empty())return referenceScale(source,width,height);
    OwnedFrame dst(width,height?height:width*9/16);
    auto xs=axis(source.w,dst.w),ys=axis(source.h,dst.h);
    const Average average(source.w*source.h);
    std::vector<Pixel> previous(dst.w);
    for(int y=0;y<dst.h;++y){
        const auto [j,fy]=ys[y+1];
        const auto* upper=sums.data()+size_t(j)*(source.w+1);
        const auto* lower=upper+source.w+1;
        auto* row=dst.data.data()+size_t(y)*dst.w;
        Pixel left{};
        for(int x=0;x<dst.w;++x){
            const auto [i,fx]=xs[x+1];
            const auto a=upper[i],b=upper[i+1],c=lower[i],d=lower[i+1];
            auto horizontal=[&](uint32_t tl,uint32_t tr,uint32_t bl,uint32_t br){
                auto l=tl*dst.h+(bl-tl)*fy;
                auto r=tr*dst.h+(br-tr)*fy;
                return l*dst.w+(r-l)*fx;
            };
            Pixel corner{horizontal(a.b,b.b,c.b,d.b),horizontal(a.g,b.g,c.g,d.g),horizontal(a.r,b.r,c.r,d.r)};
            Pixel strip{corner.b-left.b,corner.g-left.g,corner.r-left.r};
            auto top=previous[x];
            row[x]=0xff000000u|average(strip.b-top.b)|(average(strip.g-top.g)<<8)|(average(strip.r-top.r)<<16);
            previous[x]=strip;
            left=corner;
        }
    }
    verifyScale(source,dst);
    return dst;
}

// A single resample needs only a row of vertical weighted sums. No rounding
// occurs between the two passes. The high endpoint may lie on a cell edge.
OwnedFrame scaled6(const Frame& f,int width,int height){
    if(!supported(f))return referenceScale(f,width,height);
    OwnedFrame dst(width,height?height:width*9/16);
    const Average average(f.w*f.h);
    auto xs=axis(f.w,dst.w);
    using RGB=std::array<uint32_t,3>;
    std::vector<RGB> columns(f.w);
    for(int y=0;y<dst.h;++y){
        const int top=y*f.h,bottom=top+f.h;
        std::ranges::fill(columns,RGB{});
        for(int k=top/dst.h;k*dst.h<bottom;++k){
            const auto* row=f.pixels().data()+size_t(k)*f.w;
            uint32_t dy=std::min(bottom,(k+1)*dst.h)-std::max(top,k*dst.h);
            for(int i=0;i<f.w;++i){
                auto p=row[i];
                columns[i][0]+=(p&255)*dy;
                columns[i][1]+=((p>>8)&255)*dy;
                columns[i][2]+=((p>>16)&255)*dy;
            }
        }
        for(int x=0;x<dst.w;++x){
            RGB sum{};
            const int left=x*f.w,right=left+f.w;
            for(int k=xs[x].cell;k*dst.w<right;++k){
                uint32_t dx=std::min(right,(k+1)*dst.w)-std::max(left,k*dst.w);
                for(int c=0;c<3;++c)sum[c]+=columns[k][c]*dx;
            }
            dst.data[size_t(y)*dst.w+x]=0xff000000u|average(sum[0])|(average(sum[1])<<8)|(average(sum[2])<<16);
        }
    }
    verifyScale(f,dst);
    return dst;
}
void reportScaleParity(){
    if(compareScales)output(L"PARITY  "+std::to_wstring(comparisons.load())+L" exact frame comparisons");
}
}
