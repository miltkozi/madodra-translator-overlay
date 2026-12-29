#include "render.h"

namespace md {
namespace {
com_ptr<IWICImagingFactory> wic(){
    com_ptr<IWICImagingFactory> factory;
    check_hresult(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(factory.put())));
    return factory;
}
class DrawingSurface{
    int width,height;
    com_ptr<IWICBitmap> bitmap;
    com_ptr<ID2D1RenderTarget> target;
    com_ptr<ID2D1SolidColorBrush> brush;

public:
    bool fits(int w,int h)const{return width==w && height==h;}
    ID2D1RenderTarget* context() const {return target.get();}
    ID2D1SolidColorBrush* ink(UINT32 color){
        brush->SetColor(D2D1::ColorF(color&0xffffff,float(color>>24)/255));
        return brush.get();
    }
    void readback(Frame& f){
        check_hresult(bitmap->CopyPixels(nullptr,f.w*4,UINT(f.data.size()*4),reinterpret_cast<BYTE*>(f.data.data())));
    }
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
    // A plate refit must not evict the full-frame target. Bound the second slot.
    std::unique_ptr<DrawingSurface> main,plate;
    Clock::time_point lastMain{},lastPlate{};
    std::unique_ptr<DrawingSurface> acquire(int w,int h,bool isPlate){
        auto& idle=isPlate?plate:main;
        if(idle && idle->fits(w,h))return std::move(idle);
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
void releaseEraseScratch() noexcept;
void trimIdleCanvases(Clock::time_point now) noexcept {
    if(!resources)return;
    if(resources->main && now-resources->lastMain>=5s)resources->main.reset();
    if(resources->plate && now-resources->lastPlate>=5s)resources->plate.reset();
}
void releaseRenderScratch() noexcept {
    releaseEraseScratch();
    if(resources){resources->main.reset();resources->plate.reset();}
}
Frame::Frame(int width,int height):w(width),h(height){
    require(w>0 && h>0 && w<=16384 && h<=16384 && int64_t(w)*h<=67000000,"Invalid frame size");
    data.resize(size_t(w)*h);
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
    const bool isPlate;
    Impl(Frame& frame,Base base):f(frame),surface(types().acquire(f.w,f.h,base==Base::SpeakerPlate)),
                                target(surface->context()),isPlate(base==Base::SpeakerPlate){
        if(base==Base::Preserve)surface->upload(f);
        target->BeginDraw();
        if(base!=Base::Preserve)target->Clear(D2D1::ColorF(0u,0.f));
        active=true;
    }
    auto ink(UINT32 c){
        return surface->ink(c);
    }
};
Canvas::Canvas(Frame& f,Base base):p(std::make_unique<Impl>(f,base)){}
Canvas::~Canvas(){if(p->active)p->target->EndDraw();}
void Canvas::finish(){
    p->active=false;
    check_hresult(p->target->EndDraw());
    auto& f=p->f;
    p->surface->readback(f);
    if(!p->isPlate){
        types().main=std::move(p->surface);
        types().lastMain=Clock::now();
    }else if(f.data.size()<=512*1024){
        types().plate=std::move(p->surface);
        types().lastPlate=Clock::now();
    }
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
