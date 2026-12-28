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
static bool eraseLightInk(Frame& dst,const Frame& src,Rect b,UINT32 rgb,double opacity,bool guide,int limit,bool includeColor){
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
static void feather(Frame& dst,const Frame& src,Rect b,UINT32 rgb,bool dialogue,double opacity,bool guide,int limit){
    if(b.w<=0 || b.h<=0)return;
    if(luminance(rgb)<145 && eraseLightInk(dst,src,b,rgb,opacity,guide,limit,dialogue && luminance(rgb)<55))return;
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
struct CaptionInk{
    UINT32 color=0xfff6f7fb;
    int span=0;
    int margin=INT_MAX;
};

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
        b.ja.resize(split);
        b.box=a;
        b.lines={a};
        rows.insert(rows.begin()+i+1,std::move(name));
        ++i;
    }
}

bool draw(Frame& dst,const Frame& src,const Blocks& blocks,const Config& cfg,Rect view){
    if(blocks.empty())return true;
    if(!view.w)view=viewport(src.w,src.h);
    std::vector<CaptionInk> inks;
    inks.reserve(blocks.size());
    int strip=view.y+view.h*dialogueLimit/1000;
    bool reward=rewardToast(src,view);
    auto caption=[&](const Block& b,Rect r){
        return b.kind==0?speakerCaption(src,view,r,b.ja):safeCaption(r,b.kind,view,reward);
    };
    auto speech=src.speechPanel(view);
    unsigned pickups=guideLayout(src,view)==GuideLayout::Corridor?src.pickupRows(view):0;
    auto darkPickup=[&](Rect r){
        if(!pickups || inside(r,speech) || !inside(r,pickupBand.pixels(view)))return false;
        int y=MulDiv(r.y+r.h/2-view.y,2160,view.h);
        for(int i=0;i<3;++i)if((pickups&(1u<<i)) && abs(y-300-155*i)<77)return true;
        return false;
    };
    auto tight=[&](const Block& b,Rect r) {
        // The battlefield ultimate caption sits directly beside its hotkey.
        return b.kind==3 && (b.clipped || guideRow(r,view) || b.ja==L"必殺技" || b.battleBanner ||
                             bookCaption(b.ja) || (inside(r,pickupBand.pixels(view)) && !inside(r,speech)) ||
                             b.ja.ends_with(L"へ向かう") || b.ja==L"キャンセル" ||
                             (reward && inside(r,stoneBand.pixels(view))));
    };
    for(auto& b:blocks){
        auto box=caption(b,b.box);
        if(box.w<=0 || box.h<=0)return false;
        bool guide=tight(b,box);
        int limit=b.kind==1 && !cfg.subtitles?strip:dst.h;
        bool darkGuide=b.kind==3 && (guideRow(box,view) || darkPickup(box));
        bool cardStrip=b.kind==3 && b.lines.size()>1 && !darkGuide;
        auto rgb=backdrop(src,box,darkGuide,cardStrip);
        auto erase=[&](Rect r){
            r=caption(b,r);
            if(!r.w)return;
            feather(dst,src,r,r==box?rgb:backdrop(src,r,darkGuide,cardStrip),b.kind==1,cfg.opacity,guide || b.kind==0,limit);
        };
        if(b.lines.empty())erase(b.box);else for(auto r:b.lines)erase(r);
        if(b.kind==1)for(auto ruby:b.ruby)erase(ruby);
        int lum=luminance(rgb);
        CaptionInk ink{lum>145?0xff1c1e26u:0xfff6f7fbu};
        if(b.kind==3 && lum<=145){
            ink=sampleLabel(src,box,lum);
            if(b.lines.size()<=1)for(const auto& other:blocks){
                auto a=other.box;
                if(other.kind!=3 || &other==&b || a.right()<=box.x || a.x>=box.right())continue;
                int gap=std::max(a.y-box.bottom(),box.y-a.bottom());
                if(gap>=-box.h/3 && gap<=box.h/2)ink.margin=std::min(ink.margin,std::max(0,gap/2));
            }
        }
        inks.push_back(ink);
    }
    Canvas c(dst);bool ok=true;size_t i=0;
    bool banner=gachaMenu(src,view);
    for(auto& b:blocks){
        auto r=caption(b,b.box);bool story=b.kind<2;
        int height=b.lines.empty()?r.h:b.lines.front().h;
        bool guide=b.kind==3 && guideRow(r,view);
        if(guide)height=std::min(height,std::max(8,view.h/42));
        bool clipped=tight(b,r) || b.kind==0;
        bool description=banner && b.kind==3 && inside(r,bannerBody.pixels(view));
        const auto& sampled=inks[i++];
        int margin=std::max(2,height/4);
        if(b.kind==1){
            auto zone=inside(b.box,narrationBand.pixels(view)) ? narrationBand.pixels(view) : cfg.regions[1].pixels(view);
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
        if(bounded)c.clip({0,0,dst.w,strip});
        if(clipped)c.clip(r);
        auto style=captionStyle(b,src,view,cfg,banner);
        if(guide && b.kind==3 && b.ja.size()<=4)style=TextStyle::SingleLine;
        if(cfg.original && story && r.h>=8){
            int top=std::max(3,r.h/3);
            ok&=c.text({r.x,r.y,r.w,top},b.ja,L"Yu Gothic UI",std::max(2.5f,height*.63f),
                       (ink&0xffffff)|0xd0000000,style);
            r.y+=top;r.h-=top;
        }
        const double ratio=b.kind==0 ? .80 : b.kind==1 ? .93 :
                           b.battleBanner ? .76 : 1.07;
        double em=height*cfg.scale*ratio;
        bool resultGold=ink==0xfff2e0a8 && b.kind==3 && b.lines.size()<=1 &&
                        b.box.x>=view.x+view.w/2 && b.box.h*100<=view.h*6;
        if(sampled.span && (sampled.margin!=INT_MAX || resultGold))
            em=std::min(em,sampled.span*cfg.scale*(ink==0xfff2e0a8?1.10:1.0));
        ok&=c.text(r,b.ko,cfg.font,float(em),ink,style);
        if(clipped || bounded)c.unclip();
    }
    c.finish();return ok;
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
