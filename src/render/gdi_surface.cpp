#include "render.h"
#include "overlay_window.h"
#include "frame_observations.h"
#include "core/log.h"

namespace md {
size_t PresentationHistory::stage(std::span<uint32_t> bits,const Frame& frame,HWND wnd,
                                  Rect dest,unsigned id,const Damage& change){
    // A failed copy or presentation invalidates the baseline until success.
    const auto previous=std::exchange(revision,0);
    const auto pixels=frame.pixels();
    require(frame.w>0 && frame.h>0 && pixels.size()==size_t(frame.w)*frame.h &&
            bits.size()==pixels.size(),"Invalid presentation surface");
    bool partial=previous && previous==change.baseline && change.revision>previous &&
                 wnd==window && generation==id && rect==dest && dest.w==frame.w && dest.h==frame.h &&
                 change.count && change.count<=change.areas.size();
    if(partial)for(size_t i=0;i<change.count;++i){
        auto r=change.areas[i];
        if(r.x<0 || r.y<0 || r.w<=0 || r.h<=0 || r.w>frame.w-r.x || r.h>frame.h-r.y){
            partial=false;
            break;
        }
    }
    if(!partial){
        memcpy(bits.data(),pixels.data(),pixels.size_bytes());
        return pixels.size_bytes();
    }
    size_t bytes=0;
    for(size_t i=0;i<change.count;++i){
        auto r=change.areas[i];
        for(int y=r.y;y<r.bottom();++y){
            const auto offset=size_t(y)*frame.w+r.x;
            memcpy(bits.data()+offset,pixels.data()+offset,size_t(r.w)*4);
        }
        bytes+=size_t(r.w)*r.h*4;
    }
    return bytes;
}

namespace {
class Surface {
    int width,height;
    HDC screen=GetDC(nullptr),dc=CreateCompatibleDC(screen);
    HBITMAP dib{};
    HGDIOBJ prev{};
    void* bits{};
    void release(){
        if(prev)SelectObject(dc,prev);
        if(dib)DeleteObject(dib);
        if(dc)DeleteDC(dc);
        if(screen)ReleaseDC(nullptr,screen);
    }
public:
    OwnedFrame snapshot()const{
        OwnedFrame frame;
        frame.w=width;
        frame.h=height;
        frame.data.assign_range(pixels());
        return frame;
    }
    bool fits(int w,int h)const{return width==w && height==h;}
    std::span<uint32_t> pixels()const{return {static_cast<uint32_t*>(bits),size_t(width)*height};}
    bool capture(Rect r)const{return BitBlt(dc,0,0,r.w,r.h,screen,r.x,r.y,SRCCOPY)!=0;}
    bool show(HWND wnd,Rect r)const{
        POINT dest{r.x,r.y},src{};SIZE sz{width,height};
        BLENDFUNCTION alpha{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        return UpdateLayeredWindow(wnd,screen,&dest,&sz,dc,&src,0,&alpha,ULW_ALPHA)!=0;
    }
    Surface(const Surface&)=delete;
    Surface& operator=(const Surface&)=delete;
    Surface(int w,int h):width(w),height(h){
        BITMAPINFO bi{};bi.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
        dib=CreateDIBSection(screen,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
        if(dib && dc)prev=SelectObject(dc,dib);
        if(!screen || !prev || !bits){release();throw std::runtime_error("DIB allocation failed");}
    }
    ~Surface(){release();}
};

thread_local std::unique_ptr<Surface> captureDib,displayDib;
thread_local PresentationHistory history;
thread_local HWND presentedWindow{};
thread_local uint64_t dibEpoch{};
}
std::optional<OwnedFrame> OverlayWindow::snapshot()const{
    if(!displayDib || presentedWindow!=window || editing || !IsWindowVisible(window))return {};
    return displayDib->snapshot();
}
void invalidatePresentation() noexcept {presentedWindow=nullptr;history.invalidate();}
void releaseCaptureSurface() noexcept {++dibEpoch;captureDib.reset();}
void releaseDisplaySurface() noexcept {invalidatePresentation();displayDib.reset();}

Result<BorrowedFrame> FrameAnalysis::capture(Rect r){
    invalidate();
    ++dibEpoch;
    try{
        require(r.w>0 && r.h>0,"Invalid capture size");
        if(!captureDib || !captureDib->fits(r.w,r.h))
            captureDib=std::make_unique<Surface>(r.w,r.h);
        require(captureDib->capture(r),"Desktop capture failed");
        GdiFlush();
        BorrowedFrame f(r.w,r.h,captureDib->pixels(),&dibEpoch);
        attach(f);
        return f;
    }catch(...){
        auto message=errorText();
        diag::error(L"capture",L"Capture failed ({}x{}): {}",r.w,r.h,diag::detail(message));
        return std::unexpected(Error{std::move(message)});
    }
}
void present(HWND wnd,Rect r,const Frame& f,unsigned generation,const Damage& change){
    presentedWindow=nullptr;
    if(!displayDib || !displayDib->fits(f.w,f.h)){
        history.invalidate();
        displayDib=std::make_unique<Surface>(f.w,f.h);
    }
    history.stage(displayDib->pixels(),f,wnd,r,generation,change);
    require(retryPresent([&]{return displayDib->show(wnd,r);}),"Overlay update failed");
    history.accepted(wnd,r,generation,change.revision);
    presentedWindow=wnd;
}
bool compositeDisplayOver(OwnedFrame& bg) noexcept {
    if(!displayDib || !displayDib->fits(bg.w,bg.h) || bg.data.size()!=size_t(bg.w)*bg.h){
        for(auto& pixel:bg.data)pixel|=0xff000000u;
        return false;
    }
    const auto over=displayDib->pixels();
    for(size_t i=0;i<bg.data.size();++i){
        const UINT32 s=over[i];
        const UINT32 sa=s>>24;
        if(!sa){bg.data[i]|=0xff000000u;continue;}
        if(sa==255){bg.data[i]=0xff000000u|(s&0xffffffu);continue;}
        const UINT32 d=bg.data[i],inv=255u-sa;
        UINT32 out=0xff000000u;
        for(int c:{0,8,16}){
            const UINT32 sc=(s>>c)&255u,dc=(d>>c)&255u;
            out|=std::min(255u,sc+(dc*inv+127u)/255u)<<c;
        }
        bg.data[i]=out;
    }
    return true;
}
}
