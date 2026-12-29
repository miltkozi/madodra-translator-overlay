#include "render.h"
#include "config.h"
#include "text_raster.h"

namespace md {
namespace {
void validateSize(int w,int h){
    require(w>0 && h>0 && w<=16384 && h<=16384 && int64_t(w)*h<=67000000,"Invalid frame size");
}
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
    IWICBitmap* image() const {return bitmap.get();}
    ID2D1SolidColorBrush* ink(UINT32 color){
        brush->SetColor(D2D1::ColorF(color&0xffffff,float(color>>24)/255));
        return brush.get();
    }
    void readback(Frame& f){
        check_hresult(bitmap->CopyPixels(nullptr,f.w*4,UINT(f.data.size()*4),reinterpret_cast<BYTE*>(f.data.data())));
    }
    DrawingSurface(int w,int h,IWICImagingFactory* factory,ID2D1Factory* d2d,HANDLE section=nullptr):width(w),height(h){
        if(section){
            check_hresult(WICCreateBitmapFromSectionEx(w,h,GUID_WICPixelFormat32bppPBGRA,section,
                          UINT(w)*4,0,WICSectionAccessLevelReadWrite,bitmap.put()));
        }else{
            check_hresult(factory->CreateBitmap(w,h,GUID_WICPixelFormat32bppPBGRA,WICBitmapCacheOnLoad,bitmap.put()));
        }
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
    // One full-size idle slot (conventional target or mapped storage) and
    // one independently bounded plate. Live layers never enter the pool.
    std::unique_ptr<DrawingSurface> main,plate;
    std::unique_ptr<TextSection> spare;
    Clock::time_point lastMain{},lastPlate{};
    void dropMain() noexcept{
        main.reset();
        spare.reset();
        lastMain={};
    }
    std::unique_ptr<DrawingSurface> acquire(int w,int h,bool isPlate){
        if(!isPlate)spare.reset();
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
    if(resources->lastMain!=Clock::time_point{} && now-resources->lastMain>=5s)resources->dropMain();
    if(resources->plate && now-resources->lastPlate>=5s)resources->plate.reset();
}
void releaseRenderScratch() noexcept {
    releaseEraseScratch();
    if(resources){resources->dropMain();resources->plate.reset();}
}
Frame::Frame(int width,int height):w(width),h(height){
    validateSize(w,h);
    data.resize(size_t(w)*h);
}
static Frame decodeFrame(IWICBitmapDecoder* dec){
    com_ptr<IWICBitmapFrameDecode> page;com_ptr<IWICFormatConverter> conv;
    check_hresult(dec->GetFrame(0,page.put()));UINT w0{},h0{};check_hresult(page->GetSize(&w0,&h0));
    Frame f(w0,h0);
    check_hresult(types().imaging->CreateFormatConverter(conv.put()));
    check_hresult(conv->Initialize(page.get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
    check_hresult(conv->CopyPixels(nullptr,w0*4,w0*h0*4,reinterpret_cast<BYTE*>(f.data.data())));
    return f;
}
Frame Frame::load(const Path& file){
    com_ptr<IWICBitmapDecoder> dec;
    check_hresult(types().imaging->CreateDecoderFromFilename(file.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,dec.put()));
    return decodeFrame(dec.get());
}
Frame Frame::loadPinned(const winrt::file_handle& pin){
    com_ptr<IWICBitmapDecoder> dec;
    check_hresult(types().imaging->CreateDecoderFromFileHandle(reinterpret_cast<ULONG_PTR>(pin.get()),
                                                               nullptr,WICDecodeMetadataCacheOnLoad,dec.put()));
    return decodeFrame(dec.get());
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
    check_hresult(page->WritePixels(h,w*4,w*h*4,(BYTE*)pixels().data()));
    check_hresult(page->Commit());check_hresult(enc->Commit());
}
thread_local bool ScopedWicReadback::forced=false;

struct TextSection {
    struct Unmap {
        void operator()(uint32_t* p)const noexcept{UnmapViewOfFile(p);}
    };
    // Reverse destruction releases the CPU view before its section handle.
    const std::thread::id owner=std::this_thread::get_id();
    winrt::handle handle;
    std::unique_ptr<uint32_t,Unmap> bits;
    RasterView raster;
    com_ptr<IWICBitmapLock> initialRead;
    TextSection(int w,int h){
        const DWORD bytes=DWORD(w)*h*4; // bounded by validateSize
        handle.attach(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,bytes,nullptr));
        if(!handle)winrt::throw_last_error();
        bits.reset(static_cast<uint32_t*>(MapViewOfFile(handle.get(),FILE_MAP_ALL_ACCESS,0,0,bytes)));
        if(!bits)winrt::throw_last_error();
        raster={w,h,{bits.get(),size_t(w)*h}};
    }
    void beginRead(IWICBitmap* image) noexcept{
        // Prefer the section alias that D2D just populated, avoiding a
        // second set of page faults on the first full raster traversal.
        // Some apartments cannot expose the lock pointer. The independent
        // MapViewOfFile view is always ready, including on any lock failure.
        com_ptr<IWICBitmapLock> lock;
        UINT stride{},bytes{};
        BYTE* address{};
        if(FAILED(image->Lock(nullptr,WICBitmapLockRead,lock.put())) ||
           FAILED(lock->GetStride(&stride)) || stride!=UINT(raster.w)*4 ||
           FAILED(lock->GetDataPointer(&bytes,&address)) || !address ||
           bytes<raster.buffer.size_bytes() || uintptr_t(address)%alignof(uint32_t))return;
        initialRead=std::move(lock);
        raster.buffer={reinterpret_cast<const uint32_t*>(address),raster.buffer.size()};
    }
    void endRead() noexcept{
        raster.buffer={bits.get(),raster.buffer.size()};
        initialRead=nullptr;
    }
};
TextRaster::TextRaster() noexcept=default;
void TextRaster::recycle() noexcept{
    endInitialRead();
    if(section && resources && section->owner==std::this_thread::get_id() &&
       !resources->main && !resources->spare && resources->lastMain!=Clock::time_point{} &&
       Clock::now()-resources->lastMain<5s)resources->spare=std::move(section);
}
TextRaster::~TextRaster(){recycle();}
TextRaster::TextRaster(TextRaster&&) noexcept=default;
TextRaster& TextRaster::operator=(TextRaster&& other) noexcept{
    if(this!=&other){
        recycle();
        section=std::move(other.section);
        fallback=std::move(other.fallback);
    }
    return *this;
}
RasterView TextRaster::view()const & noexcept{
    if(section)return section->raster;
    if(fallback.data.empty())return {};
    return {fallback.w,fallback.h,fallback.data};
}
void TextRaster::endInitialRead() noexcept{
    if(section && section->initialRead)section->endRead();
}
std::span<uint32_t> TextRaster::writable() noexcept{
    endInitialRead();
    if(section)return {section->bits.get(),section->raster.buffer.size()};
    return fallback.data;
}

// Lease the thread's surface so nested canvases never alias. A failed
// draw discards its target. Apartment releases the idle slot before COM.
struct Canvas::Impl{
    Frame* output=nullptr;
    TextRaster* raster=nullptr;
    Frame fallback;
    // A failed or abandoned surface dies before its mapped storage.
    std::unique_ptr<TextSection> mapping;
    std::unique_ptr<DrawingSurface> surface;
    ID2D1RenderTarget* target;
    bool active=false;
    bool isPlate=false;
    Impl(Frame& f,Base base):output(&f),isPlate(base==Base::SpeakerPlate){
        surface=types().acquire(f.w,f.h,isPlate);
        if(base==Base::Preserve)surface->upload(f);
        begin(base);
    }
    Impl(TextRaster& text,int w,int h):raster(&text){
        validateSize(w,h);
        auto& t=types();
        if(!ScopedWicReadback::active()){
            try{
                t.main.reset();
                if(t.spare && t.spare->raster.w==w && t.spare->raster.h==h)
                    mapping=std::move(t.spare);
                else{
                    t.spare.reset();
                    mapping=std::make_unique<TextSection>(w,h);
                }
                surface=std::make_unique<DrawingSurface>(w,h,t.imaging.get(),t.d2d.get(),mapping->handle.get());
            }catch(const winrt::hresult_error&){
                // The section or its WIC/D2D target was unavailable.
                mapping.reset();
            }catch(const std::bad_alloc&){
                // Some WinRT wrappers translate E_OUTOFMEMORY to bad_alloc.
                mapping.reset();
            }
        }
        if(!mapping){
            fallback=Frame(w,h);
            output=&fallback;
            surface=t.acquire(w,h,false);
        }
        begin(Base::Transparent);
    }
    void begin(Base base){
        target=surface->context();
        target->BeginDraw();
        if(base!=Base::Preserve)target->Clear(D2D1::ColorF(0u,0.f));
        active=true;
    }
    auto ink(UINT32 c){
        return surface->ink(c);
    }
};
Canvas::Canvas(Frame& f,Base base):p(std::make_unique<Impl>(f,base)){}
Canvas::Canvas(TextRaster& text,int w,int h):p(std::make_unique<Impl>(text,w,h)){}
Canvas::~Canvas(){if(p->active)p->target->EndDraw();}
void Canvas::finish(){
    require(p->active,"Canvas already finished");
    p->active=false;
    check_hresult(p->target->EndDraw());
    if(p->mapping){
        // No CPU read or transfer of ownership before a successful EndDraw.
        p->mapping->beginRead(p->surface->image());
        p->surface.reset();
        types().lastMain=Clock::now();
        p->raster->fallback={};
        p->raster->section=std::move(p->mapping);
        return;
    }
    auto& f=*p->output;
    p->surface->readback(f);
    if(p->raster){
        p->raster->section.reset();
        p->raster->fallback=std::move(p->fallback);
    }
    if(!p->isPlate){
        types().spare.reset();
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
