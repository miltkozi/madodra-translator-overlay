#include "scene_router.h"
namespace md {
namespace {
struct Surface {
    HDC screen=GetDC(nullptr),dc=CreateCompatibleDC(screen);
    HBITMAP dib{};
    HGDIOBJ prev{};
    void* bits{};
    Surface(const Surface&)=delete;
    Surface& operator=(const Surface&)=delete;
    Surface(int w,int h){
        BITMAPINFO bi{};bi.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
        dib=CreateDIBSection(screen,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
        if(dib && dc)prev=SelectObject(dc,dib);
        if(!screen || !prev || !bits){release();throw std::runtime_error("DIB allocation failed");}
    }
    void release(){
        if(prev)SelectObject(dc,prev);
        if(dib)DeleteObject(dib);
        if(dc)DeleteDC(dc);
        if(screen)ReleaseDC(nullptr,screen);
    }
    ~Surface(){release();}
};
com_ptr<IWICImagingFactory> wic(){
    com_ptr<IWICImagingFactory> factory;
    check_hresult(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(factory.put())));
    return factory;
}
struct DrawingSurface{
    int width,height;
    com_ptr<IWICBitmap> bitmap;
    com_ptr<ID2D1RenderTarget> target;
    com_ptr<ID2D1SolidColorBrush> brush;

    DrawingSurface(int w,int h,IWICImagingFactory* factory,ID2D1Factory* d2d):width(w),height(h){
        check_hresult(factory->CreateBitmap(w,h,GUID_WICPixelFormat32bppPBGRA,WICBitmapCacheOnLoad,bitmap.put()));
        auto props=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        check_hresult(d2d->CreateWicBitmapRenderTarget(bitmap.get(),props,target.put()));
        check_hresult(target->CreateSolidColorBrush(D2D1::ColorF(0u),brush.put()));
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
    void upload(const Frame& f){
        WICRect area{0,0,width,height};
        com_ptr<IWICBitmapLock> lock;
        check_hresult(bitmap->Lock(&area,WICBitmapLockWrite,lock.put()));
        UINT stride{},bytes{};
        BYTE* dest{};
        check_hresult(lock->GetStride(&stride));
        check_hresult(lock->GetDataPointer(&bytes,&dest));
        if(stride==UINT(width)*4)memcpy(dest,f.data.data(),f.data.size()*4);
        else for(int y=0;y<height;++y)memcpy(dest+y*stride,f.data.data()+y*width,width*4);
    }
};
struct Types {
    com_ptr<IWICImagingFactory> imaging=wic();
    com_ptr<ID2D1Factory> d2d;
    com_ptr<IDWriteFactory> dw;
    com_ptr<IDWriteFontCollection> fonts;
    std::unique_ptr<DrawingSurface> idle;
    std::unique_ptr<DrawingSurface> acquire(int w,int h){
        if(idle && idle->width==w && idle->height==h)return std::move(idle);
        idle.reset();
        return std::make_unique<DrawingSurface>(w,h,imaging.get(),d2d.get());
    }
    Types(){
        check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,d2d.put()));
        check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),reinterpret_cast<IUnknown**>(dw.put())));
        check_hresult(dw->GetSystemFontCollection(fonts.put()));
    }
    Str font(const Str& requested){
        for(auto s:{requested.c_str(),L"Pretendard",L"Noto Sans KR",L"Malgun Gothic",L"Yu Gothic UI"}){
            UINT32 i{};BOOL ok{};fonts->FindFamilyName(s,&i,&ok);if(ok)return s;
        }
        return L"Segoe UI";
    }
};
thread_local std::unique_ptr<Types> resources;
Types& types(){
    if(!resources)resources=std::make_unique<Types>();
    return *resources;
}
}
void releaseGraphics()noexcept{resources.reset();}
Frame::Frame(int width,int height):w(width),h(height){
    require(w>0 && h>0 && w<=16384 && h<=16384 && int64_t(w)*h<=67000000,"Invalid frame size");
    data.resize(size_t(w)*h);
}
Result<Frame> Frame::capture(Rect r){
    return attempt([&]{
    thread_local std::unique_ptr<Surface> reusable;
    thread_local SIZE size{};
    if(!reusable || size.cx!=r.w || size.cy!=r.h){
        reusable=std::make_unique<Surface>(r.w,r.h);size={r.w,r.h};
    }
    auto& s=*reusable;
    require(BitBlt(s.dc,0,0,r.w,r.h,s.screen,r.x,r.y,SRCCOPY)!=0,"Desktop capture failed");
    GdiFlush();
    Frame f;f.w=r.w;f.h=r.h;
    f.dib={static_cast<UINT32*>(s.bits),size_t(r.w)*r.h};
    return f;
    });
}
void present(HWND wnd,Rect r,const Frame& f){
    thread_local std::unique_ptr<Surface> display;
    thread_local SIZE size{};
    if(!display || size.cx!=f.w || size.cy!=f.h){
        display=std::make_unique<Surface>(f.w,f.h);size={f.w,f.h};
    }
    auto& s=*display;memcpy(s.bits,f.data.data(),f.data.size()*4);
    POINT dest{r.x,r.y},src{};SIZE sz{f.w,f.h};
    BLENDFUNCTION alpha{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
    require(retryPresent([&]{return UpdateLayeredWindow(wnd,s.screen,&dest,&sz,s.dc,&src,0,&alpha,ULW_ALPHA)!=0;}),
        "Overlay update failed");
}
Frame Frame::load(const Path& file){
    com_ptr<IWICBitmapDecoder> dec;com_ptr<IWICBitmapFrameDecode> page;com_ptr<IWICFormatConverter> conv;
    check_hresult(types().imaging->CreateDecoderFromFilename(file.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,dec.put()));
    check_hresult(dec->GetFrame(0,page.put()));UINT w0{},h0{};check_hresult(page->GetSize(&w0,&h0));
    Frame f(w0,h0);
    check_hresult(types().imaging->CreateFormatConverter(conv.put()));
    check_hresult(conv->Initialize(page.get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
    check_hresult(conv->CopyPixels(nullptr,w0*4,w0*h0*4,reinterpret_cast<BYTE*>(f.data.data())));
    return f;
}
void Frame::save(const Path& file)const{
    com_ptr<IWICStream> stream;com_ptr<IWICBitmapEncoder> enc;com_ptr<IWICBitmapFrameEncode> page;
    check_hresult(types().imaging->CreateStream(stream.put()));
    check_hresult(stream->InitializeFromFilename(file.c_str(),GENERIC_WRITE));
    check_hresult(types().imaging->CreateEncoder(GUID_ContainerFormatPng,nullptr,enc.put()));
    check_hresult(enc->Initialize(stream.get(),WICBitmapEncoderNoCache));
    check_hresult(enc->CreateNewFrame(page.put(),nullptr));check_hresult(page->Initialize(nullptr));
    check_hresult(page->SetSize(w,h));
    auto fmt=GUID_WICPixelFormat32bppBGRA;check_hresult(page->SetPixelFormat(&fmt));
    check_hresult(page->WritePixels(h,w*4,w*h*4,(BYTE*)data.data()));
    check_hresult(page->Commit());check_hresult(enc->Commit());
}
// Lease the thread's surface so nested canvases never alias. A failed
// draw discards its target. Apartment releases the idle slot before COM.
struct Canvas::Impl{
    Frame& f;
    std::unique_ptr<DrawingSurface> surface;
    ID2D1RenderTarget* target;
    bool active=false;
    Impl(Frame& frame):f(frame),surface(types().acquire(f.w,f.h)),target(surface->target.get()){
        surface->upload(f);
        target->BeginDraw();
        active=true;
    }
    auto ink(UINT32 c){
        surface->brush->SetColor(D2D1::ColorF(c&0xffffff,float(c>>24)/255));
        return surface->brush.get();
    }
};
Canvas::Canvas(Frame& f):p(std::make_unique<Impl>(f)){}
Canvas::~Canvas(){if(p->active)p->target->EndDraw();}
void Canvas::finish(){
    p->active=false;
    check_hresult(p->target->EndDraw());
    auto& f=p->f;
    check_hresult(p->surface->bitmap->CopyPixels(nullptr,f.w*4,UINT(f.data.size()*4),reinterpret_cast<BYTE*>(f.data.data())));
    types().idle=std::move(p->surface);
}
void Canvas::clip(Rect r){
    p->target->PushAxisAlignedClip(D2D1::RectF(float(r.x),float(r.y),float(r.right()),float(r.bottom())),D2D1_ANTIALIAS_MODE_ALIASED);
}
void Canvas::unclip(){p->target->PopAxisAlignedClip();}
void Canvas::panel(Rect r,UINT32 bg,UINT32 stroke,float radius){
    auto a=D2D1::RoundedRect(D2D1::RectF(float(r.x),float(r.y),float(r.right()),float(r.bottom())),radius,radius);
    p->target->FillRoundedRectangle(a,p->ink(bg));
    if(stroke)p->target->DrawRoundedRectangle(a,p->ink(stroke),1.25f);
}
float Canvas::textWidth(const Str& s,const Str& face,float em)const{
    com_ptr<IDWriteTextFormat> fmt;
    com_ptr<IDWriteTextLayout> layout;
    check_hresult(types().dw->CreateTextFormat(types().font(face).c_str(),nullptr,DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,em,L"ko-KR",fmt.put()));
    check_hresult(types().dw->CreateTextLayout(s.c_str(),UINT32(s.size()),fmt.get(),16384.f,2048.f,layout.put()));
    DWRITE_TEXT_METRICS metrics{};
    check_hresult(layout->GetMetrics(&metrics));
    return metrics.width;
}
bool Canvas::text(Rect r,const Str& s,const Str& face,float size,UINT32 color,TextStyle style){
    bool regular=style==TextStyle::Speaker || style==TextStyle::Dialogue || style==TextStyle::Centered;
    bool centerBlock=style==TextStyle::Dialogue;
    if(s.empty())return true;
    if(r.w<2 || r.h<2)return false;
    auto font=types().font(face);
    for(float em=size;em>=1.f;em*=.94f){
        com_ptr<IDWriteTextFormat> fmt;com_ptr<IDWriteTextLayout> layout;
        check_hresult(types().dw->CreateTextFormat(font.c_str(),nullptr,regular?DWRITE_FONT_WEIGHT_NORMAL:DWRITE_FONT_WEIGHT_SEMI_BOLD,
            DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,em,L"ko-KR",fmt.put()));
        if(style==TextStyle::Speaker || style==TextStyle::SingleLine)
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        fmt->SetTextAlignment(style!=TextStyle::Leading && !centerBlock?DWRITE_TEXT_ALIGNMENT_CENTER:DWRITE_TEXT_ALIGNMENT_LEADING);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        check_hresult(types().dw->CreateTextLayout(s.c_str(),UINT32(s.size()),fmt.get(),float(r.w),float(r.h),layout.put()));
        DWRITE_TEXT_METRICS m{};check_hresult(layout->GetMetrics(&m));
        if(m.height>float(r.h)+.01f || m.width>float(r.w)+.01f)continue;
        auto pt=D2D1::Point2F(float(r.x)+(centerBlock?(r.w-m.width)*.5f:0.f),float(r.y));
        if((color&0xff)>160){
            auto shadow=pt;shadow.y+=std::max(1.f,em*.052f);
            p->target->DrawTextLayout(shadow,layout.get(),p->ink(0x78000000));
        }
        p->target->DrawTextLayout(pt,layout.get(),p->ink(color));return true;
    }
    return false;
}
// Retain the middle third on each channel to reject strokes and sparkles.
static bool brightInterior(const Frame& f,Rect b){
    std::vector<int> lums;
    lums.reserve(96);
    auto pixels=f.pixels();
    for(int j=0;j<8;++j){
        int y=std::clamp(b.y+(2*j+1)*b.h/16,0,f.h-1);
        for(int i=0;i<12;++i){
            int x=std::clamp(b.x+(2*i+1)*b.w/24,0,f.w-1);
            lums.push_back(luminance(pixels[size_t(y)*f.w+x]));
        }
    }
    if(lums.empty())return false;
    auto mid=lums.begin()+lums.size()/2;
    std::nth_element(lums.begin(),mid,lums.end());
    return *mid>=195;
}
static UINT32 backdrop(const Frame& f,Rect b,bool guide=false,bool cardStrip=false){
    if(b.w<=0 || b.h<=0)return 0x191a21;
    std::array<std::vector<int>,3> samples,lateral;
    int vertLum=0,vertN=0,latLum=0,latN=0;
    auto add=[&](std::array<std::vector<int>,3>& dst,int& lumSum,int& lumCount,int x,int y){
        if(x<0 || y<0 || x>=f.w || y>=f.h)return;
        auto v=f.pixels()[y*f.w+x];
        if(guide && (x<b.x || luminance(v)>145))return;
        for(int c=0;c<3;++c)dst[c].push_back((v>>(c*8))&255);
        lumSum+=luminance(v);
        ++lumCount;
    };
    for(int d=2;d<=4;++d){
        for(int x=b.x;x<b.right();++x){
            add(samples,vertLum,vertN,x,b.y-d);
            add(samples,vertLum,vertN,x,b.bottom()+d-1);
        }
        // Give lateral margins comparable weight even for long, shallow labels.
        for(int i=0;i<std::clamp(b.w/b.h,1,12);++i)
            for(int y=b.y;y<b.bottom();++y){
                add(samples,latLum,latN,b.x-d,y);
                add(samples,latLum,latN,b.right()+d-1,y);
                if(i==0){
                    int dummyLum=0,dummyN=0;
                    add(lateral,dummyLum,dummyN,b.x-d,y);
                    add(lateral,dummyLum,dummyN,b.right()+d-1,y);
                }
            }
    }
    if(guide && samples[0].empty())return backdrop(f,b);
    // A multi-line card title can span the full height of a white strip while
    // dark artwork and a power bar sit immediately above and below it.
    const bool whiteStrip=cardStrip && !guide && b.w<f.w/2 && vertN>0 && latN>0 &&
                          latLum>=latN*195 && vertLum<vertN*150 && !lateral[0].empty() &&
                          brightInterior(f,b);
    auto& chosen=whiteStrip?lateral:samples;
    UINT32 rgb=0;
    for(int c=0;c<3;++c){
        auto& v=chosen[c];if(v.empty())return f.pixels()[size_t(b.y)*f.w+b.x]&0xffffff;
        std::sort(v.begin(),v.end());size_t n=v.size()/3;int sum=0;
        for(size_t i=n;i<v.size()-n;++i)sum+=v[i];
        rgb|=UINT32(sum/(v.size()-2*n))<<(8*c);
    }
    return rgb;
}
// Reconstruct gradients across the erased glyphs. Short strips on both sides of
// each column track changes in scenery underneath the translucent dialogue UI.
static UINT32 mixColor(UINT32 a,UINT32 b,int weight){
    UINT32 v=0;
    for(int k:{0,8,16})v|=((((a>>k)&255)*(256-weight)+((b>>k)&255)*weight+128)>>8)<<k;
    return v;
}
// A bright glyph mask leaves the original icon rim and textured scenery
// intact between strokes. Extend nearby unmasked colors inward in successive
// rings, then smooth inside the mask to avoid horizontal or vertical streaks.
static bool eraseLightInk(Frame& dst,const Frame& src,Rect b,UINT32 rgb,double opacity,bool guide,int limit,bool includeColor,bool fast=false){
    int pad=std::clamp(b.h/12,2,7),radius=pad+2;
    int left=std::max(0,b.x-radius),right=std::min(src.w,b.right()+radius);
    int top=std::max(0,b.y-radius),bottom=std::min(src.h,b.bottom()+radius);
    if(guide){left=b.x;right=b.right();top=b.y;bottom=b.bottom();}
    bottom=std::min(bottom,limit);
    int w=right-left,h=bottom-top,bright=0;
    if(w<=0 || h<=0)return false;
    auto pixels=src.pixels();
    std::vector<int> dist(size_t(w)*h,1000);
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        auto i=y*w+x;
        auto pixel=pixels[size_t(y+top)*src.w+x+left];
        if(x+left>=b.x && x+left<b.right() && y+top>=b.y && y+top<b.bottom() &&
           (luminance(pixel)>=199 || (includeColor && coloredInk(pixel)))){
            dist[i]=0;
            ++bright;
        }
        if(x)dist[i]=std::min(dist[i],dist[i-1]+1);
        if(y)dist[i]=std::min(dist[i],dist[i-w]+1);
    }
    if(bright*100<w*h || bright*2>w*h)return false;
    for(int y=h-1;y>=0;--y)for(int x=w-1;x>=0;--x){
        auto i=y*w+x;
        if(x+1<w)dist[i]=std::min(dist[i],dist[i+1]+1);
        if(y+1<h)dist[i]=std::min(dist[i],dist[i+w]+1);
    }
    if(fast){
        // For a live patch interpolate between the nearest clean pixels
        // on each scanline. This bounds the fill to two linear passes,
        // retaining exactly the same feathered glyph mask.
        for(int y=0;y<h;++y){
            auto offset=size_t(top+y)*src.w+left;
            auto edge=[&](int x){
                if(x<0 || x>=w || luminance(pixels[offset+x])>183)return rgb;
                return pixels[offset+x]&0xffffffu;
            };
            for(int x=0;x<w;){
                if(dist[y*w+x]>radius){++x;continue;}
                int start=x;
                while(x<w && dist[y*w+x]<=radius)++x;
                auto a=edge(start-1),beyond=edge(x);
                for(int j=start;j<x;++j){
                    auto color=mixColor(a,beyond,256*(j-start+1)/(x-start+1));
                    int alpha=int(255*opacity*(dist[y*w+j]==radius?.5:1.));
                    auto& d=dst.data[offset+j];
                    if(alpha==255){d=0xff000000u|color;continue;}
                    UINT32 v=(alpha+((d>>24)*(255-alpha)+127)/255)<<24;
                    for(int c:{0,8,16})v|=((((color>>c)&255)*alpha+((d>>c)&255)*(255-alpha)+127)/255)<<c;
                    d=v;
                }
            }
        }
        return true;
    }
    std::vector<UINT32> colors(size_t(w)*h);
    std::vector<int> wave;
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        int i=y*w+x;
        colors[i]=pixels[(y+top)*src.w+x+left]&0xffffff;
        if(dist[i]<=radius)continue;
        if((x && dist[i-1]<=radius) || (x+1<w && dist[i+1]<=radius) ||
           (y && dist[i-w]<=radius) || (y+1<h && dist[i+w]<=radius))wave.push_back(i);
    }
    std::vector<bool> known(dist.size());
    for(size_t i=0;i<dist.size();++i)known[i]=dist[i]>radius;
    auto neighbours=[&](int i,auto visit){
        if(i%w)visit(i-1);
        if(i%w+1<w)visit(i+1);
        if(i>=w)visit(i-w);
        if(i+w<w*h)visit(i+w);
    };
    auto average=[&](int i){
        int weight=0;std::array<int,3> sums{};
        neighbours(i,[&](int j){
            if(!known[j] || luminance(colors[j])>183)return;
            int wt=std::abs(j-i)==1?3:2;
            for(int k=0;k<3;++k)sums[k]+=wt*((colors[j]>>(8*k))&255);
            weight+=wt;
        });
        if(!weight)return rgb;
        UINT32 result=0;
        for(int k=0;k<3;++k)result|=UINT32((sums[k]+weight/2)/weight)<<(8*k);
        return result;
    };
    size_t firstMasked=wave.size();
    for(size_t i=0;i<wave.size();++i)neighbours(wave[i],[&](int j){
        if(known[j])return;
        colors[j]=average(j);known[j]=true;wave.push_back(j);
    });
    if(wave.size()==firstMasked)return false;
    for(int pass=0;pass<4;++pass){
        for(size_t i=firstMasked;i<wave.size();++i){
            int j=wave[i];colors[j]=average(j);
        }
        std::reverse(wave.begin()+firstMasked,wave.end());
    }
    for(size_t i=firstMasked;i<wave.size();++i){
        int j=wave[i],x=j%w,y=j/w;
        auto color=colors[j];
        int alpha=int(255*opacity*std::min(1.,(radius+1-dist[j])/2.));
        auto& d=dst.data[(y+top)*src.w+x+left];UINT32 v=(alpha+((d>>24)*(255-alpha)+127)/255)<<24;
        for(int c:{0,8,16})v|=((((color>>c)&255)*alpha+((d>>c)&255)*(255-alpha)+127)/255)<<c;
        d=v;
    }
    return true;
}
static void feather(Frame& dst,const Frame& src,Rect b,UINT32 rgb,bool dialogue,double opacity,bool guide,int limit,bool fast=false){
    if(b.w<=0 || b.h<=0)return;
    if(luminance(rgb)<145 && eraseLightInk(dst,src,b,rgb,opacity,guide,limit,dialogue && luminance(rgb)<55,fast))return;
    int fx=std::max(4,int(b.h*(dialogue?.95:.36))),fy=std::clamp(b.h/8,2,9);
    int left=std::max(0,b.x-fx-2),right=std::min(dst.w,b.right()+fx+2);
    if(guide){left=b.x;right=b.right();}
    std::vector<std::array<UINT32,2>> strips(right-left);
    int radius=std::clamp(b.h/10,2,12);
    for(int x=left;x<right;++x)for(int side:{0,1}){
        std::array<int,3> sum{};int count=0;
        for(int d=2;d<=4;++d){
            int y=side?b.bottom()+d-1:b.y-d;
            if(y<0 || y>=src.h)continue;
            for(int i=std::max(0,x-radius);i<=std::min(src.w-1,x+radius);++i){
                UINT32 p=src.pixels()[y*src.w+i];
                auto delta=[&](int shift){return int((p>>shift)&255)-int((rgb>>shift)&255);};
                int lum=(3*delta(16)+6*delta(8)+delta(0))/10;
                if(lum>55 || lum< -78 || std::max({delta(0),delta(8),delta(16)})>82)continue;
                for(int c=0;c<3;++c)sum[c]+=(p>>(c*8))&255;
                ++count;
            }
        }
        auto& v=strips[x-left][side];
        if(count)for(int c=0;c<3;++c)v|=UINT32(sum[c]/count)<<(c*8);
        else v=rgb;
    }
    int topY=guide?b.y:std::max(0,b.y-fy-2);
    int endY=std::min(limit,guide?b.bottom():b.bottom()+fy+2);
    for(int y=topY;y<endY;++y)
    for(int x=left;x<right;++x){
        double dx=double(std::max({b.x-x-2,x-b.right()-1,0}))/fx;
        double dy=double(std::max({b.y-y-1,y-b.bottom(),0}))/fy;
        double t=std::max(0.,1.-std::sqrt(dx*dx+dy*dy));
        int a=int(std::round(255*opacity*t*t*(3-2*t)));
        auto [top,bottom]=strips[x-left];
        int gradient=std::clamp((y-b.y+2)*256/(b.h+4),0,256);
        auto color=mixColor(rgb,mixColor(top,bottom,gradient),236);
        auto& d=dst.data[y*dst.w+x];UINT32 v=(a+((d>>24)*(255-a)+127)/255)<<24;
        for(int c:{0,8,16})v|=((((color>>c)&255)*a+((d>>c)&255)*(255-a)+127)/255)<<c;
        d=v;
    }
}
namespace {
CaptionInk sampleLabel(const Frame& f,Rect box,int background){
    if(background>145)return {0xff1c1e26};
    int gold=0,total=0,run=0,span=0;
    const int threshold=std::max(164,background+44);
    for(int y=std::max(0,box.y);y<std::min(f.h,box.bottom());++y){
        int count=0,warm=0;
        auto row=f.pixels().data()+size_t(y)*f.w;
        for(int x=std::max(0,box.x);x<std::min(f.w,box.right());++x){
            auto p=row[x];
            if(luminance(p)<threshold)continue;
            int r=p>>16&255,g=p>>8&255,b=p&255;
            warm+=r>=190 && g>=168 && r-b>=28 && g-b>=18 && r>=g;
            ++count;
        }
        // Thin outliers and the long progress rule below a name are not glyphs.
        if(count>=std::max(2,box.w/75) && count*4<box.w*3){
            gold+=warm;
            span=std::max(span,++run);
            total+=count;
        }else run=0;
    }
    CaptionInk ink;
    if(gold>=10 && gold*2>total)ink.color=0xfff2e0a8;
    if(span>=box.h/3)ink.span=span;
    return ink;
}
}

// OCR groups these pairs for text recovery. Translate each line separately
// so a reply without a line break cannot flatten the two original styles.
void splitResultLabels(const Frame& f,Rect v,Blocks& rows){
    std::optional<int> rosterX;
    for(size_t i=0;i<rows.size();++i){
        auto& b=rows[i];
        if(b.kind!=3 || b.lines.size()!=2 || !b.ko.empty() || b.box.x<v.x+v.w/2)continue;
        auto split=b.ja.find(L'\n');
        if(split==Str::npos || split==0 || split+1>=b.ja.size())continue;
        auto a=b.lines[0],z=b.lines[1];
        if(z.y<=a.y || abs(a.x-z.x)>a.h || z.y-a.bottom()>a.h/2)continue;
        if(sampleLabel(f,a,luminance(backdrop(f,a))).color!=0xfff2e0a8 ||
           sampleLabel(f,z,luminance(backdrop(f,z))).color!=0xfff6f7fb)continue;
        Block name{3,z,b.ja.substr(split+1),{},{z}};
        rosterX=a.x;
        b.leading=name.leading=true;
        b.ja.resize(split);
        b.box=a;
        b.lines={a};
        rows.insert(rows.begin()+i+1,std::move(name));
        ++i;
    }
    // A recognizer may return only standalone titles. Look for the repeated
    // left edge and regular row pitch independently of vertical grouping.
    if(!rosterX && !gachaMenu(f,v) && !foreground(f,v).close){
        std::vector<Rect> titles;
        for(const auto& row:rows){
            auto r=row.box;
            if(row.kind!=3 || row.lines.size()>1 || r.h*100>v.h*6 ||
               !inside(r,Roi{.59,.15,.34,.63}.pixels(v)))continue;
            if(sampleLabel(f,r,luminance(backdrop(f,r))).color!=0xfff2e0a8)continue;
            for(auto other:titles){
                int pitch=MulDiv(abs(r.y-other.y),1000,v.h);
                int steps=(pitch+63)/126;
                if(abs(r.x-other.x)<v.w/50 && steps>=1 && steps<=4 && abs(pitch-126*steps)<=18){
                    rosterX=r.x;
                    break;
                }
            }
            titles.push_back(r);
        }
    }
    if(!rosterX)return;
    // Recover independently detected name rows even when OCR emitted the
    // whole roster as standalone boxes in an arbitrary order.
    for(auto& row:rows){
        auto r=row.box;
        if(row.kind!=3 || row.lines.size()>1 || abs(r.x-*rosterX)>=v.w/50 ||
           !inside(r,Roi{.59,.15,.34,.63}.pixels(v)) ||
           sampleLabel(f,r,luminance(backdrop(f,r))).color!=0xfff2e0a8)continue;
        row.leading=true;
        Block* closest=nullptr;
        for(auto& name:rows){
            auto z=name.box;
            if(name.kind!=3 || name.lines.size()>1 || z.y<=r.y || abs(z.x-r.x)>v.w/50 ||
               z.y-r.y>v.h/16 || z.y-r.bottom()>r.h/2 || z.h>v.h/16 ||
               (closest && z.y>=closest->box.y))continue;
            if(sampleLabel(f,z,luminance(backdrop(f,z))).color==0xfff6f7fb)closest=&name;
        }
        if(closest)closest->leading=true;
    }
}

namespace {
struct EraseEnv {
    int strip{};
    bool reward=false;
    Rect speech{};
    unsigned pickups=0;
    Rect view{};
    Rect caption(const Frame& src,const Block& b,Rect r)const{
        return b.kind==0?speakerCaption(src,view,r,b.ja):safeCaption(r,b.kind,view,reward);
    }
    bool darkPickup(Rect r)const{
        if(!pickups || inside(r,speech) || !inside(r,pickupBand.pixels(view)))return false;
        int y=MulDiv(r.y+r.h/2-view.y,2160,view.h);
        for(int i=0;i<3;++i)if((pickups&(1u<<i)) && abs(y-300-155*i)<77)return true;
        return false;
    }
    bool tight(const Block& b,Rect r)const{
        // The battlefield ultimate caption sits directly beside its hotkey.
        return b.kind==3 && (b.clipped || guideRow(r,view) || b.ja==L"必殺技" || b.battleBanner ||
                             bookCaption(b.ja) || (inside(r,pickupBand.pixels(view)) && !inside(r,speech)) ||
                             b.ja.ends_with(L"へ向かう") || b.ja==L"キャンセル" ||
                             (reward && inside(r,stoneBand.pixels(view))));
    }
    Rect dirtyBounds(const Frame& src,const Block& b,const Config& cfg)const{
        bool guide=tight(b,caption(src,b,b.box)) || b.kind==0;
        Rect result{};
        auto add=[&](Rect r){
            r=caption(src,b,r);
            if(!r.w || !r.h)return;
            // Enclose both possible erase paths, including detached ruby.
            int radius=std::clamp(r.h/12,2,7)+2;
            int dx=guide?0:std::max(radius,std::max(4,int(r.h*(b.kind==1?.95:.36)))+2);
            int dy=guide?0:std::max(radius,std::clamp(r.h/8,2,9)+2);
            int x=std::max(0,r.x-dx),y=std::max(0,r.y-dy);
            int limit=b.kind==1 && !cfg.subtitles?strip:src.h;
            Rect area{x,y,std::min(src.w,r.right()+dx)-x,std::min(limit,r.bottom()+dy)-y};
            if(area.w>0 && area.h>0)result=result.w?united(result,area):area;
        };
        if(b.lines.empty())add(b.box);else for(auto line:b.lines)add(line);
        if(b.kind==1)for(auto ruby:b.ruby)add(ruby);
        return result;
    }
};
EraseEnv makeEraseEnv(const Frame& src,Rect view){
    return {
        view.y+view.h*dialogueLimit/1000,
        rewardToast(src,view),
        src.speechPanel(view),
        guideLayout(src,view)==GuideLayout::Corridor?src.pickupRows(view):0u,
        view
    };
}
// Compare against the last *painted* colors so small steps accumulate,
// while a one-bit crossing of a quantization boundary stays quiet.
static std::vector<UINT32> borderSamples(const Frame& f,const Block& b,const EraseEnv& env,
                                         const RefreshLayer::Patch& patch){
    std::vector<UINT32> result;
    auto add=[&](int x,int y){
        if(x>=0 && y>=0 && x<f.w && y<f.h)result.push_back(f.pixels()[size_t(y)*f.w+x]);
    };
    auto sample=[&](Rect box){
        if(!box.w || !box.h)return;
        for(int i=0;i<12;++i){
            int x=box.x+(2*i+1)*box.w/24;
            add(x,box.y-3);add(x,box.bottom()+2);add(x,box.y+box.h/2);
        }
        for(int i=0;i<6;++i){
            int y=box.y+(2*i+1)*box.h/12;
            add(box.x-3,y);add(box.right()+2,y);
        }
    };
    if(b.noErase)return result;
    size_t glyphCount=0;
    for(auto& line:patch.lines)glyphCount+=line.glyphs.size();
    result.reserve(glyphCount+48*(1+b.lines.size()+b.ruby.size()+patch.lines.size()));
    // Sample the very pixels used for the contrast decision. A small
    // reversal can lie entirely between border and midline samples.
    auto pixels=f.pixels();
    for(auto& line:patch.lines)for(auto offset:line.glyphs)result.push_back(pixels[offset]);
    sample(env.caption(f,b,b.box));
    if(b.lines.size()>1)for(auto r:b.lines)sample(env.caption(f,b,r));
    for(auto r:b.ruby)sample(env.caption(f,b,r));
    for(auto& line:patch.lines)sample(line.box);
    return result;
}
static bool colorsChanged(const RefreshLayer::Patch& patch,const std::vector<UINT32>& b){
    const auto& a=patch.samples;
    if(a.size()!=b.size())return true;
    size_t glyphCount=0;
    for(auto& line:patch.lines)glyphCount+=line.glyphs.size();
    int changes=0;
    for(size_t i=0;i<a.size();++i)for(int k:{0,8,16}){
        if(abs(int(a[i]>>k&255)-int(b[i]>>k&255))<=6)continue;
        if(++changes>=2 || (i<glyphCount && abs(luminance(a[i])-luminance(b[i]))>45))return true;
        break;
    }
    return false;
}
bool eraseBlock(Frame& dst,const Frame& src,const Block& b,const Blocks& all,const Config& cfg,
                const EraseEnv& env,CaptionInk& inkOut,const CaptionInk* cached=nullptr,bool fast=false){
    auto box=env.caption(src,b,b.box);
    if(box.w<=0 || box.h<=0)return false;
    if(b.noErase){
        inkOut={0xfff2e0a8u};
        return true;
    }
    // The pickup badge floats above the promo. Its exterior can be much
    // brighter than its fill, so reconstruct just the white letters using
    // the rose pixels inside the badge instead of sampling the video.
    if(b.kind==3 && b.clipped && b.ja.starts_with(L"PU率") && b.ja.size()>=5){
        int count=0;
        std::array<int,3> sum{};
        for(int j=0;j<8;++j)for(int i=0;i<16;++i){
            auto p=src.pixels()[size_t(box.y+(2*j+1)*box.h/16)*src.w+box.x+(2*i+1)*box.w/32];
            int red=p>>16&255,green=p>>8&255,blue=p&255;
            if(red<green+35 || blue<green+8)continue;
            ++count;
            for(int k=0;k<3;++k)sum[k]+=int(p>>(8*k)&255);
        }
        if(count>=32){
            UINT32 color=0;
            for(int k=0;k<3;++k)color|=UINT32(sum[k]/count)<<(8*k);
            if(eraseLightInk(dst,src,box,color,cfg.opacity,true,dst.h,false)){
                inkOut={0xfff6f7fbu};
                return true;
            }
        }
    }
    bool guide=env.tight(b,box);
    int limit=b.kind==1 && !cfg.subtitles?env.strip:dst.h;
    bool darkGuide=b.kind==3 && (guideRow(box,env.view) || env.darkPickup(box));
    bool cardStrip=b.kind==3 && b.lines.size()>1 && !darkGuide;
    auto rgb=backdrop(src,box,darkGuide,cardStrip);
    auto erase=[&](Rect r){
        r=env.caption(src,b,r);
        if(!r.w)return;
        feather(dst,src,r,r==box?rgb:backdrop(src,r,darkGuide,cardStrip),b.kind==1,cfg.opacity,guide || b.kind==0,limit,fast);
    };
    if(b.lines.empty())erase(b.box);else for(auto r:b.lines)erase(r);
    if(b.kind==1)for(auto ruby:b.ruby)erase(ruby);
    if(cached)return true;
    int lum=luminance(rgb);
    CaptionInk ink{lum>145?0xff1c1e26u:0xfff6f7fbu};
    if(b.kind==3 && lum<=145){
        ink=sampleLabel(src,box,lum);
        if(b.lines.size()<=1)for(const auto& other:all){
            auto a=other.box;
            if(other.kind!=3 || &other==&b || a.right()<=box.x || a.x>=box.right())continue;
            int gap=std::max(a.y-box.bottom(),box.y-a.bottom());
            if(gap>=-box.h/3 && gap<=box.h/2)ink.margin=std::min(ink.margin,std::max(0,gap/2));
        }
    }
    inkOut=ink;
    return true;
}
bool drawCaption(Canvas& c,Rect r,const Block& b,const Config& cfg,int height,float em,UINT32 ink,TextStyle style){
    bool ok=true;
    if(cfg.original && b.kind<2 && r.h>=8){
        int top=std::max(3,r.h/3);
        ok=c.text({r.x,r.y,r.w,top},b.ja,L"Yu Gothic UI",std::max(2.5f,height*.63f),
                  (ink&0xffffff)|0xd0000000,style);
        r.y+=top;r.h-=top;
    }
    return c.text(r,b.ko,cfg.font,em,ink,style) && ok;
}

bool drawTextBlocks(Frame& dst,const Frame& src,const Blocks& blocks,const Config& cfg,const EraseEnv& env,
                    const std::vector<CaptionInk>& inks,RefreshLayer* cache=nullptr){
    Canvas c(dst);bool ok=true;size_t i=0;
    bool banner=gachaMenu(src,env.view);
    Rect view=env.view;
    for(auto& b:blocks){
        auto r=env.caption(src,b,b.box);
        int height=b.lines.empty()?r.h:b.lines.front().h;
        bool guide=b.kind==3 && guideRow(r,view);
        if(guide)height=std::min(height,std::max(8,view.h/42));
        bool clipped=env.tight(b,r) || b.kind==0;
        bool description=banner && b.kind==3 && inside(r,bannerBody.pixels(view));
        const auto& sampled=inks[i++];
        if(b.noErase){
            // Measure the selected font, including the star and any Latin suffix.
            float em=float(r.h*cfg.scale*.58);
            int width=std::min(r.w,int(std::ceil(c.textWidth(b.ko,cfg.font,em)))+r.h);
            r.x+=(r.w-width)/2;r.w=width;
            c.panel(r,0x9e141624,0x44f2e0a8,float(std::max(6,r.h/3)));
            ok&=c.text(r,b.ko,cfg.font,em,sampled.color,TextStyle::SingleLine);
            continue;
        }
        int margin=std::max(2,height/4);
        bool centeredNarration=b.kind==1 && !cfg.subtitles && b.narration;
        if(b.kind==1){
            auto zone=centeredNarration ? narrationBand.pixels(view) : cfg.regions[1].pixels(view);
            r.x=zone.x;r.w=zone.w;
            int wanted=std::min(zone.h,std::max(r.h+height/2,int(b.lines.size())*height*3/2));
            if(cfg.original || (!b.ja.empty() && b.ko.size()>b.ja.size()*13/10))wanted=zone.h;
            r.y=std::clamp(r.y+(r.h-wanted)/2,zone.y,zone.bottom()-wanted);r.h=wanted;
        }else if(description){
            auto band=bannerBody.pixels(view);
            r.x=band.x;r.w=band.w;
        }else if(!clipped){
            r.x-=std::min(margin,r.x);r.w=std::min(src.w-r.x,r.w+margin*2);
            margin=std::min(margin,sampled.margin);
            r.y-=std::min(margin,r.y);r.h=std::min(src.h-r.y,r.h+margin*2);
        }
        auto ink=sampled.color;
        bool bounded=b.kind==1 && !cfg.subtitles;
        if(bounded)c.clip({0,0,dst.w,env.strip});
        if(clipped)c.clip(r);
        auto style=captionStyle(b,src,view,cfg,banner);
        if(guide && b.kind==3 && b.ja.size()<=4)style=TextStyle::SingleLine;
        const double ratio=b.kind==0 ? .80 : b.kind==1 ? .93 :
                           b.battleBanner ? .76 : 1.07;
        double em=height*cfg.scale*ratio;
        bool resultGold=ink==0xfff2e0a8 && b.kind==3 && b.lines.size()<=1 &&
                        b.box.x>=view.x+view.w/2 && b.box.h*100<=view.h*6;
        if(b.leading){
            style=TextStyle::Leading;
            r.w=r.right()-b.box.x;
            r.x=b.box.x;
        }
        if(sampled.span && (sampled.margin!=INT_MAX || resultGold))
            em=std::min(em,sampled.span*cfg.scale*(ink==0xfff2e0a8?1.10:1.0));
        if(cache)cache->patches[i-1].layout=r;
        // Preserve original vertical line spacing on centered multi-line narration.
        bool spacedNarration=false;
        if(centeredNarration && !cfg.original && b.lines.size()>=2 && b.ko.contains(L'\n')){
            std::vector<Str> koLines;
            for(size_t pos=0;pos<=b.ko.size();){
                auto nl=b.ko.find(L'\n',pos);
                auto seg=trim(b.ko.substr(pos,nl==Str::npos?Str::npos:nl-pos));
                if(!seg.empty())koLines.push_back(std::move(seg));
                if(nl==Str::npos)break;
                pos=nl+1;
            }
            if(koLines.size()==b.lines.size()){
                int pitch=INT_MAX;
                auto centerY=[](Rect line){return line.y+line.h/2;};
                for(size_t k=1;k<b.lines.size();++k)
                    pitch=std::min(pitch,centerY(b.lines[k])-centerY(b.lines[k-1]));
                if(pitch>=height*1.25){
                    spacedNarration=true;
                    int slotH=std::max(2,pitch-2);
                    auto zone=narrationBand.pixels(view);
                    for(size_t k=0;k<koLines.size();++k){
                        int cy=centerY(b.lines[k]);
                        int y0=std::clamp(cy-slotH/2,0,std::max(0,env.strip-slotH));
                        int h0=std::min(slotH,std::max(2,env.strip-y0));
                        Rect line{zone.x,y0,zone.w,h0};
                        if(cache)cache->patches[i-1].layout=united(cache->patches[i-1].layout,line);
                        ok&=c.text(line,koLines[k],cfg.font,float(em),ink,TextStyle::Centered);
                    }
                }
            }
        }
        if(!spacedNarration)ok&=drawCaption(c,r,b,cfg,height,float(em),ink,style);
        if(clipped || bounded)c.unclip();
    }
    c.finish();return ok;
}
// The translated raster can be wider than the detector box and can wrap
// differently. Recover the actual nontransparent runs, including shadows,
// once after drawing. Divide small gaps between adjacent lines equally.
static void measureLines(RefreshLayer::Patch& patch,const Frame& text,Rect erase){
    auto r=patch.layout;
    patch.bounds=erase;
    patch.lines.clear();
    if(!r.w || !r.h)return;
    // DirectWrite shadows and glyph overhangs can extend outside a
    // layout box. Restrict clipped plates to their true drawing area.
    int overhang=patch.layout==erase?0:std::clamp(r.h/16,2,8);
    int x0=std::max(0,r.x-overhang),y0=std::max(0,r.y-overhang);
    r={x0,y0,std::min(text.w,r.right()+overhang)-x0,std::min(text.h,r.bottom()+overhang)-y0};
    for(int y=r.y;y<r.bottom();++y){
        auto row=text.data.data()+size_t(y)*text.w;
        int left=r.right(),right=r.x;
        for(int x=r.x;x<r.right();++x)if(row[x]>>24){
            left=std::min(left,x);
            right=x+1;
        }
        if(right<=left)continue;
        Rect strip{left,y,right-left,1};
        if(!patch.lines.empty() && y<=patch.lines.back().box.bottom()+1)
            patch.lines.back().box=united(patch.lines.back().box,strip);
        else patch.lines.push_back({strip});
        auto& glyphs=patch.lines.back().glyphs;
        for(int x=left;x<right;++x)if((row[x]>>24)>=96)
            glyphs.push_back(uint32_t(size_t(y)*text.w+x));
    }
    for(size_t i=0;i<patch.lines.size();++i){
        auto& line=patch.lines[i].box;
        int pad=std::max(2,line.h/5);
        int x=std::max(r.x,line.x-pad);
        int y=std::max(r.y,line.y-pad);
        if(i)y=std::max(y,patch.lines[i-1].box.bottom());
        int bottom=std::min(r.bottom(),line.bottom()+pad);
        if(i+1<patch.lines.size())bottom=std::min(bottom,(line.bottom()+patch.lines[i+1].box.y)/2);
        line={x,y,std::min(r.right(),line.right()+pad)-x,bottom-y};
        patch.bounds=patch.bounds.w?united(patch.bounds,line):line;
    }
}

static void refitSpeaker(Frame& text,RefreshLayer::Patch& patch,Rect plate,const Block& b,const Config& cfg){
    auto old=patch.layout;
    for(int y=old.y;y<old.bottom();++y)
        std::fill_n(text.data.data()+size_t(y)*text.w+old.x,old.w,0u);
    patch.layout=plate;
    if(!plate.w || !plate.h)return;
    Frame local(plate.w,plate.h);
    Canvas c(local);
    int height=b.lines.empty()?plate.h:b.lines.front().h;
    drawCaption(c,local.rect(),b,cfg,height,float(height*cfg.scale*.80),patch.ink.color,TextStyle::Speaker);
    c.finish();
    for(int y=0;y<plate.h;++y)
        std::copy_n(local.data.data()+size_t(y)*plate.w,plate.w,text.data.data()+size_t(y+plate.y)*text.w+plate.x);
}

// Evaluate the visible background after erasure, not the source glyphs.
// Hysteresis is per rendered line. Only a material contrast loss warrants
// extra opacity, even if a low-opacity theme crosses a luma bucket.
static void protectText(Frame& dst,const Frame& src,RefreshLayer::Patch& patch,double opacity){
    int ink=luminance(patch.ink.color);
    bool light=ink>=145;
    auto px=src.pixels();
    for(auto& line:patch.lines){
        Rect r=line.box;
        auto gap=[&](size_t i){
            auto d=dst.data[i];
            int bg=luminance(d)+(luminance(px[i])*(255-int(d>>24))+127)/255;
            return light?ink-bg:bg-ink;
        };
        int threshold=line.protectedInk?108:82;
        line.protectedInk=std::ranges::any_of(line.glyphs,[&](uint32_t i){return gap(i)<threshold;});
        if(!line.protectedInk)continue;
        UINT32 tint=light?0x181922u:0xfffdf9u;
        int best=abs(ink-luminance(tint));
        int target=std::min(best-1,108+int(52*opacity));
        // A bright flank must not darken the already legible interior of
        // a card. Supply only the missing contrast at each covered pixel.
        for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x){
            size_t i=size_t(y)*src.w+x;
            int contrast=gap(i);
            if(contrast>=target)continue;
            int alpha=(255*(target-contrast)+best-contrast-1)/(best-contrast);
            auto& d=dst.data[i];
            UINT32 value=(alpha+((d>>24)*(255-alpha)+127)/255)<<24;
            for(int k:{0,8,16})value|=(((tint>>k&255)*alpha+(d>>k&255)*(255-alpha)+127)/255)<<k;
            d=value;
        }
    }
}

void compositeOverRect(Frame& dst,const Frame& over,Rect r){
    int x0=std::max(0,r.x),y0=std::max(0,r.y);
    int x1=std::min({dst.w,over.w,r.right()}),y1=std::min({dst.h,over.h,r.bottom()});
    for(int y=y0;y<y1;++y){
        auto* dRow=dst.data.data()+size_t(y)*dst.w;
        const auto* sRow=over.data.data()+size_t(y)*over.w;
        for(int x=x0;x<x1;++x){
            UINT32 s=sRow[x];
            UINT32 sa=s>>24;
            if(!sa)continue;
            if(sa==255){dRow[x]=s;continue;}
            UINT32 d=dRow[x];
            UINT32 inv=255u-sa;
            UINT32 oa=sa+((d>>24)*inv+127u)/255u;
            UINT32 out=std::min(255u,oa)<<24;
            for(int c:{0,8,16}){
                UINT32 sc=(s>>c)&255u,dc=(d>>c)&255u;
                out|=std::min(255u,sc+(dc*inv+127u)/255u)<<c;
            }
            dRow[x]=out;
        }
    }
}
}

// Use the same post-erasure, pre-composite contrast decision on the first
// presentation as on every subsequent refresh, including static previews.
static bool composeCaptions(Frame& dst,const Frame& src,const Blocks& blocks,const Config& cfg,Rect view,
                            RefreshLayer& cache,bool retain){
    auto env=makeEraseEnv(src,view);
    cache.textLayer=Frame(src.w,src.h);
    std::vector<CaptionInk> inks(blocks.size());
    cache.patches.resize(blocks.size());
    for(size_t i=0;i<blocks.size();++i){
        if(!eraseBlock(dst,src,blocks[i],blocks,cfg,env,inks[i]))return false;
        cache.patches[i].ink=inks[i];
    }
    if(!drawTextBlocks(cache.textLayer,src,blocks,cfg,env,inks,&cache))return false;
    for(size_t i=0;i<blocks.size();++i){
        auto& patch=cache.patches[i];
        measureLines(patch,cache.textLayer,env.dirtyBounds(src,blocks[i],cfg));
        if(retain)patch.samples=borderSamples(src,blocks[i],env,patch);
        protectText(dst,src,patch,cfg.opacity);
    }
    compositeOverRect(dst,cache.textLayer,dst.rect());
    return true;
}

bool draw(Frame& dst,const Frame& src,const Blocks& blocks,const Config& cfg,Rect view){
    if(blocks.empty())return true;
    if(!view.w)view=viewport(src.w,src.h);
    RefreshLayer temporary;
    return composeCaptions(dst,src,blocks,cfg,view,temporary,false);
}

bool drawCached(RefreshLayer& cache,const Frame& src,const Blocks& blocks,const Config& cfg,Rect view){
    cache.clear();
    if(blocks.empty())return true;
    if(!view.w)view=viewport(src.w,src.h);
    cache.composite=std::make_shared<Frame>(src.w,src.h);
    if(!composeCaptions(*cache.composite,src,blocks,cfg,view,cache,true))return false;
    cache.blocks=blocks;
    cache.cfg=cfg;
    cache.view=view;
    cache.lastRefresh=Clock::now();
    cache.valid=true;
    return true;
}

bool refreshBackground(RefreshLayer& cache,const Frame& src,Clock::time_point now,Clock::time_point deadline){
    if(!cache.valid || cache.cfg.bgRefresh<=0 || cache.blocks.empty() || cache.composite.use_count()!=1)return false;
    auto& dst=*cache.composite;
    if(dst.w!=src.w || dst.h!=src.h)return false;
    auto interval=cache.cfg.bgRefresh>=2?33ms:66ms;
    if(now-cache.lastRefresh<interval+cache.backoff)return false;
    auto began=Clock::now();
    const bool live=deadline!=Clock::time_point::max();
    if(live && began+2ms>=deadline)return false;
    auto until=live?std::min(began+cache.budget,deadline-1ms):deadline;
    cache.lastRefresh=now;
    auto env=makeEraseEnv(src,cache.view);
    const size_t n=cache.blocks.size();
    std::vector<Rect> current(n),bounds(n);
    std::vector<std::vector<UINT32>> samples(n);
    std::vector<bool> dirty(n);
    for(size_t i=0;i<n;++i){
        const auto& b=cache.blocks[i];
        if(b.noErase)continue;
        const auto& old=cache.patches[i];
        current[i]=env.dirtyBounds(src,b,cache.cfg);
        if(b.kind!=0)for(auto& line:old.lines)current[i]=current[i].w?united(current[i],line.box):line.box;
        bounds[i]=united(old.bounds,current[i]);
        samples[i]=borderSamples(src,b,env,old);
        dirty[i]=current[i]!=old.bounds || colorsChanged(old,samples[i]);
    }
    // Update an entire connected component atomically. Never blend a
    // shared edge twice, and never advance an unpainted patch's baseline.
    const size_t start=cache.cursor;
    bool painted=false;
    std::vector<bool> included(n);
    for(size_t step=0;step<n;++step){
        auto index=(start+step)%n;
        if(!dirty[index])continue;
        if((painted && Clock::now()>=until) || (live && Clock::now()+1ms>=deadline)){
            cache.cursor=index; // next unpainted component, not the next member of a large group
            break;
        }
        Rect area=bounds[index];
        std::fill(included.begin(),included.end(),false);
        for(size_t i=0;i<n;){
            auto r=bounds[i];
            if(!included[i] && r.w && r.x<area.right() && r.right()>area.x &&
               r.y<area.bottom() && r.bottom()>area.y){
                included[i]=true;
                area=united(area,r);
                i=0;
            }else ++i;
        }
        for(int y=area.y;y<area.bottom();++y)
            std::fill_n(dst.data.data()+size_t(y)*dst.w+area.x,area.w,0u);
        for(size_t i=0;i<n;++i)if(included[i]){
            auto& patch=cache.patches[i];
            CaptionInk ignored;
            eraseBlock(dst,src,cache.blocks[i],cache.blocks,cache.cfg,env,ignored,&patch.ink,live);
            if(cache.blocks[i].kind==0 && patch.layout!=current[i]){
                refitSpeaker(cache.textLayer,patch,current[i],cache.blocks[i],cache.cfg);
                measureLines(patch,cache.textLayer,current[i]);
                samples[i]=borderSamples(src,cache.blocks[i],env,patch);
            }
            patch.bounds=current[i];
            patch.samples=std::move(samples[i]);
            dirty[i]=false;
        }
        for(size_t i=0;i<n;++i)if(included[i])
            protectText(dst,src,cache.patches[i],cache.cfg.opacity);
        compositeOverRect(dst,cache.textLayer,area);
        painted=true;
    }
    if(live){
        auto elapsed=Clock::now()-began;
        if(elapsed>6ms)cache.backoff=std::min<Clock::duration>(100ms,2*elapsed);
        else cache.backoff/=2;
    }
    return painted;
}
void calibration(Frame& f,Rect view,const Config& cfg,int active){
    Canvas c(f);
    UINT32 colors[]={0xff93ead5,0xffc9baff,0xffffc890};
    for(int i=0;i<3;++i){
        if(i==2 && !cfg.choices)continue;
        Rect r=cfg.regions[i].pixels(view);
        c.panel(r,i==active?0xc0383152:0x68171b30,i==active?0xffffffff:colors[i],7);
        c.text(r,labels[i],cfg.font,float(view.h)/38,colors[i]);
        for(int x:{r.x,r.right()})for(int y:{r.y,r.bottom()})c.panel({x-6,y-6,12,12},colors[i],0,3);
    }
    Rect banner{view.x+view.w/5,view.y+view.h/20,view.w*3/5,view.h/14};
    c.panel(banner,0xed121526,0x66ffffff,16);
    c.text(banner,L"영역 조정 모드   ·   Tab 선택 · 드래그 조정 · Enter/Alt+R 저장, Esc 취소",cfg.font,float(view.h)/44,0xffffffff);
    c.finish();
}
}
