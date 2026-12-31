#include "setup_window.h"
#include "core/log.h"
#include "settings_window.h"
#include "window_painter.h"
#include "frame.h"
#include <format>

namespace md {
namespace {
using namespace ui;
constexpr int width=640,height=566;
enum { fastId=101,vulkanId,eightId,twoId,smallId,runtimeId,draftId,hfId,licenseId };
struct Control {int id;Rect rect;const wchar_t* label;};
constexpr Control controls[]{
    {fastId,{36,125,280,36},L"PLaMo-3 Fast (CUDA)"},{vulkanId,{324,125,280,36},L"llama.cpp (Vulkan)"},
    {eightId,{36,216,184,62},L"PLaMo-3 8B"},{twoId,{228,216,184,62},L"PLaMo-3 2B"},
    {smallId,{420,216,184,62},L"PLaMo-3 0.8B"},
    {runtimeId,{36,285,340,32},L"런타임 설치"},{draftId,{380,285,224,32},L"0.8B 드래프트 함께 설치"},
    {hfId,{36,355,176,28},L"공식 Hugging Face  ↗"},{licenseId,{222,355,224,28},L"PLaMo Community License  ↗"},
    {SetupWindow::consentId,{36,388,568,34},L"공식 배포처 다운로드 및 라이선스 확인 동의"},
    {IDCANCEL,{359,508,103,38},L"취소"},{SetupWindow::installId,{472,508,146,38},L"설치 및 적용"}
};
const Control& control(int id){
    auto it=std::ranges::find(controls,id,&Control::id);
    require(it!=std::end(controls),"Unknown setup control");return *it;
}
}
SetupWindow::~SetupWindow(){
    // The transfer thread observes stop during every async wait and owns handle closure.
    stop=true;
    if(worker.joinable())worker.join();
    if(window)DestroyWindow(window);
    if(errorFont)DeleteObject(errorFont);
    if(icon)DestroyIcon(icon);
}
void SetupWindow::createHidden(HINSTANCE instance,HWND owner,const HardwareProbe& hardware){
    require(!window,"설치 창이 이미 열려 있습니다.");
    hw=hardware;rec=recommendSetup(hw);model=rec.model;
    vulkan=!canFast();
    consent=draft=completed=false;runtimeChecked=needsRuntime();progress={};
    WNDCLASSW cls{};cls.hInstance=instance;cls.lpfnWndProc=proc;cls.lpszClassName=L"Madodra.Setup";
    cls.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(1));cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    winrt::check_pointer(cls.hIcon);
    if(!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)winrt::throw_last_error();
    window=CreateWindowExW(0,cls.lpszClassName,L"마도라 번역  ·  모델·런타임 원클릭 설치",
        WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,width,height,owner,nullptr,instance,nullptr);
    winrt::check_pointer(window);
    try{
        require(diag::excludeFromCapture(window,L"setup"),"캡처 제외 설정 실패");
        BOOL dark=TRUE;DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        for(auto& c:controls){
            auto child=CreateWindowExW(0,L"BUTTON",c.label,WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,0,0,1,1,
                window,reinterpret_cast<HMENU>(INT_PTR(c.id)),instance,nullptr);
            winrt::check_pointer(child);
        }
        // Recovery paths may exceed the painted status line. Keep them
        // scrollable and selectable inside the capture-excluded window.
        errorField=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_TABSTOP|WS_VSCROLL|ES_MULTILINE|
            ES_AUTOVSCROLL|ES_READONLY,0,0,1,1,window,nullptr,instance,nullptr);
        require(protectEdit(errorField),"설치 오류 표시 창을 만들 수 없습니다.");
        layout(GetDpiForWindow(window));refresh();
    }catch(...){DestroyWindow(window);window=nullptr;throw;}
}
void SetupWindow::show(HINSTANCE instance,HWND owner,Apply callback,std::function<void()> refreshAfterCommit){
    if(!window){
        saveSettings=std::move(callback);
        afterCommit=std::move(refreshAfterCommit);
        createHidden(instance,owner,probeHardware(root));
        RECT r{};GetWindowRect(owner,&r);layout(GetDpiForWindow(window),&r);
    }
    ShowWindow(window,SW_RESTORE);SetForegroundWindow(window);
    SetFocus(GetDlgItem(window,eightId+int(model)));
}
bool SetupWindow::dispatch(MSG& msg){
    if(!window || !IsWindowEnabled(window) || (msg.hwnd!=window && !IsChild(window,msg.hwnd)))return false;
    if(msg.message==WM_KEYDOWN){
        if(msg.wParam==VK_ESCAPE){SendMessageW(window,WM_CLOSE,0,0);return true;}
        if(msg.wParam==VK_RETURN && msg.hwnd!=window){SendMessageW(msg.hwnd,BM_CLICK,0,0);return true;}
    }
    return IsDialogMessageW(window,&msg)!=FALSE;
}
void SetupWindow::layout(unsigned requested,const RECT* suggested,const RECT* previewArea){
    RECT anchor{};GetWindowRect(window,&anchor);
    if(suggested)anchor=*suggested;
    auto monitor=suggested?MonitorFromRect(&anchor,MONITOR_DEFAULTTONEAREST):
                           MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};mi.cbSize=sizeof(mi);
    winrt::check_bool(GetMonitorInfoW(monitor,&mi));
    auto work=previewArea?*previewArea:mi.rcWork;
    RECT frame{};
    // Reserve physical non-client pixels first. All controls and fonts then
    // use one common scale, including the action row on short displays.
    winrt::check_bool(AdjustWindowRectExForDpi(&frame,DWORD(GetWindowLongPtrW(window,GWL_STYLE)),FALSE,0,
                                              GetDpiForWindow(window)));
    LONG borderW=frame.right-frame.left,borderH=frame.bottom-frame.top;
    auto fitW=(work.right-work.left-borderW)*96/width;
    auto fitH=(work.bottom-work.top-borderH)*96/height;
    dpi=unsigned(std::max(1L,std::min({LONG(requested),fitW,fitH})));
    auto px=[&](int x){return MulDiv(x,dpi,96);};
    int iconSize=MulDiv(16,requested,96);
    auto next=static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1),IMAGE_ICON,iconSize,iconSize,0));
    winrt::check_pointer(next);
    SendMessageW(window,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(next));
    if(icon)DestroyIcon(icon);
    icon=next;
    LONG w=px(width)+borderW,h=px(height)+borderH;
    auto x=std::clamp((anchor.left+anchor.right-w)/2,work.left,std::max(work.left,work.right-w));
    auto y=std::clamp((anchor.top+anchor.bottom-h)/2,work.top,std::max(work.top,work.bottom-h));
    // As in SettingsWindow, only explicit preview sizes may exceed the
    // current display's track limits. Real windows keep normal messages.
    const UINT flags=SWP_NOACTIVATE|SWP_NOZORDER|(previewArea?SWP_NOSENDCHANGING:0);
    winrt::check_bool(SetWindowPos(window,nullptr,x,y,w,h,flags));
    for(auto& c:controls){
        auto box=Painter{nullptr,dpi}.area(c.rect);
        SetWindowPos(GetDlgItem(window,c.id),nullptr,box.left,box.top,box.right-box.left,box.bottom-box.top,SWP_NOZORDER);
    }
    auto font=CreateFontW(-px(13),0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Malgun Gothic");
    if(font){
        SendMessageW(errorField,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
        if(errorFont)DeleteObject(errorFont);
        errorFont=font;
    }
    SetWindowPos(errorField,nullptr,px(22),px(441),px(596),px(57),SWP_NOZORDER|SWP_NOACTIVATE);
}
void SetupWindow::refresh(){
    for(auto& c:controls){
        bool enable=!active && !completed;
        switch(c.id){
        case fastId:enable&=canFast();break;
        case draftId:enable&=canDraft();break;
        case installId:enable=canInstall();break;
        case IDCANCEL:enable=true;break;
        }
        EnableWindow(GetDlgItem(window,c.id),enable);
    }
    RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
void SetupWindow::paint(HDC dc){
    Painter p{dc,dpi};p.panel({0,0,width,height},bg,0);
    p.text({22,10,340,42},L"모델·런타임 원클릭 설치",22,ink,false,true);
    p.text({438,16,180,30},L"MADODRA   /   SETUP",12,accent,true,true);
    p.panel({20,57,600,116},card,14);
    p.text({36,64,568,29},std::format(L"{}   ·   VRAM {:.1f} GiB",hw.gpu,double(hw.vramBytes)/1073741824),15,ink,false,true);
    Str detail=hw.nvidia?std::format(L"sm_{}{}   ·   CUDA 13 {}   ·   DLL {}",hw.major,hw.minor,
        hw.cuDriverVersion>=13000?L"지원":L"미지원",hw.hasAllThreeCuda13Dlls?L"확인":L"미설치"):L"범용 GPU";
    auto fast=rec.backend==SetupBackend::Plamo3Fast;
    detail+=fast?(rec.blackwell?L"   ·   Blackwell":L"   ·   멀티 아키텍처"):L"   ·   Vulkan 권장";
    if(fast && !hw.hasFastServer)detail=L"CUDA 권장 · Fast 서버가 없어 Vulkan을 선택했습니다.   /   "+detail;
    else if(fast && !canFast())detail=L"기존 Fast 서버는 8B 전용입니다.   /   "+detail;
    p.text({36,91,568,27},detail,13,muted);
    p.panel({20,184,600,145},card,14);
    p.text({36,186,360,29},L"번역 모델   /   Q4_K_M",14,ink,false,true);
    p.text({405,186,199,29},L"권장  "+Str(control(eightId+int(rec.model)).label),13,mint,true);
    p.panel({20,340,600,92},card,14);
    p.panel({22,450,596,6},line,3);
    if(progress.bytesTotal){
        auto fraction=std::min(1.,double(progress.bytesDone)/double(progress.bytesTotal));
        p.panel({22,450,int(596*fraction),6},mint,3);
        p.text({385,463,235,31},std::format(L"{:.0f} / {:.0f} MB   ·   {:.1f} MB/s",
            double(progress.bytesDone)/1e6,double(progress.bytesTotal)/1e6,progress.speedBps/1e6),12,muted,true);
    }
    Str label=progress.status.empty()?L"동의 후 설치하면 다음 서버 시작부터 적용됩니다.":progress.status;
    p.text({22,463,progress.bytesTotal?355:596,31},label,13,completed?mint:muted);
    p.text({22,510,325,32},active?L"설치 중에는 이 창을 열어 두세요.":L"공식 파일의 SHA-256을 검증합니다.",13,muted);
}
void SetupWindow::drawControl(HDC dc,int id,bool focus,bool pressed){
    auto& c=control(id);
    Rect r{0,0,c.rect.w,c.rect.h};
    Painter p{dc,dpi};bool enabled=IsWindowEnabled(GetDlgItem(window,id))!=FALSE;
    p.panel(r,id==installId || id==IDCANCEL?bg:card,0);
    auto color=enabled?ink:muted;
    if(id>=fastId && id<=smallId){
        bool backend=id<=vulkanId;
        bool selected=backend?(vulkan?id==vulkanId:id==fastId):id==eightId+int(model);
        p.panel(r,selected?accent:pressed?line:sub,8);
        Str title=c.label;
        if(backend && (id==fastId)==canFast())title+=L"   권장";
        p.text({0,backend?0:4,r.w,backend?36:27},title,14,selected?bg:color,true,true);
        if(!backend){
            auto note=id==eightId?L"권장 10GB+  ·  5.28 GB":id==twoId?L"6~9GB  ·  1.81 GB":L"경량  ·  0.57 GB";
            p.text({0,30,r.w,24},note,12,selected?card:muted,true);
        }
    }else if(id==runtimeId || id==draftId || id==consentId){
        bool checked=id==runtimeId?runtimeChecked:id==draftId?draft:consent;
        p.panel({2,8,18,18},checked?accent:line,4);
        if(checked)p.text({2,7,18,19},L"✓",14,bg,true,true,L"Segoe UI Symbol");
        Str name=c.label;
        if(id==runtimeId){
            name=vulkan?L"Vulkan llama-server 설치 (AMD/범용)":L"CUDA 13 런타임 DLL 설치 (미설치 시)";
            if(!needsRuntime()){
                name=vulkan?L"Vulkan 서버 복구 설치":L"CUDA 13 DLL 복구 설치";
                name+=checked?L" · 다시 받기":L" · 미선택 시 0 MB";
            }
        }
        p.text({29,0,r.w-29,r.h},name,id==consentId?14:13,color);
    }else if(id==hfId || id==licenseId){
        p.panel(r,pressed?line:sub,6);p.text(r,c.label,13,accent,true);
    }else{
        bool primary=id==installId && enabled;
        p.panel(r,primary?accent:pressed?line:sub,9);
        p.text(r,id==IDCANCEL && completed?L"닫기":c.label,14,primary?bg:color,true,true);
    }
    if(focus){auto box=p.area({3,3,r.w-6,r.h-6});DrawFocusRect(dc,&box);}
}
void SetupWindow::begin(){
    if(!canInstall())return;
    SetupRequest request{{vulkan?SetupBackend::LlamaCppVulkan:SetupBackend::Plamo3Fast,model,
                         !vulkan && rec.blackwell,canDraft() && draft},runtimeChecked,consent};
    stop=false;done=false;pending={L"공식 배포 정보 확인 중"};
    ShowWindow(errorField,SW_HIDE);
    require(SetTimer(window,1,100,nullptr)!=0,"타이머를 시작할 수 없습니다.");
    try{
        worker=std::jthread([this,request,base=root]{
            workerResult=attempt([&]{
                Apartment apartment;
                modelUpdates=installSetup(base,request,stop,[&](const SetupProgress& info){
                    std::lock_guard lock(guard);pending=info;
                });
            });
            done=true;
        });
        active=true;SetFocus(GetDlgItem(window,IDCANCEL));
    }catch(...){KillTimer(window,1);throw;}
}
Result<void> setup::finishSetup(Result<void> transfer,bool cancelled,const std::function<void()>& commit,
                               const std::function<void()>& afterCommit,Str* warning){
    // A rollback failure carries the retained backup path, even when Stop
    // was the original cause. Never replace a worker error with cancellation.
    if(!transfer)return transfer;
    if(cancelled)return std::unexpected(Error{L"설치를 취소했습니다. 설정은 그대로 유지됩니다."});
    auto result=attempt(commit);
    if(result && afterCommit){
        // Commit has already returned and the new config is on disk.
        // Refresh failures cannot undo a successfully installed model.
        auto refreshed=attempt(afterCommit);
        if(!refreshed){
            diag::warn(L"setup",L"Post-install refresh failed: {}",diag::detail(refreshed.error().message));
            if(warning)*warning=L"설치 완료 · 화면 갱신 실패. 앱을 다시 시작하세요. "+refreshed.error().message;
        }
    }
    return result;
}
void SetupWindow::poll(){
    if(!active)return;
    if(!done){
        std::lock_guard lock(guard);
        progress=stop?SetupProgress{L"설치 취소 중…"}:pending;
        InvalidateRect(window,nullptr,FALSE);return;
    }
    KillTimer(window,1);worker.join();active=false;
    Str warning;
    auto result=setup::finishSetup(std::move(workerResult),stop.load(),[&]{
        modelUpdates->apply([&]{
            saveSettings({vulkan?SetupBackend::LlamaCppVulkan:SetupBackend::Plamo3Fast,model,!vulkan && rec.blackwell,draft});
        });
    },afterCommit,&warning);
    modelUpdates.reset();
    completed=result.has_value();
    if(completed)diag::info(L"setup",L"Installation complete");
    else if(stop)diag::warn(L"setup",L"Installation cancelled");
    else diag::error(L"setup",L"Installation or apply failed: {}",diag::detail(result.error().message));
    progress={completed?L"설치 완료 · 다음 서버 시작부터 적용됩니다.":result.error().message};
    if(!completed || !warning.empty()){
        if(completed)progress.status=std::move(warning);
        SetWindowTextW(errorField,progress.status.c_str());
        SendMessageW(errorField,EM_SETSEL,0,0);
        ShowWindow(errorField,SW_SHOWNA);
    }
    consent=false;
    if(auto current=attempt([]{return probeHardware(root);})){
        hw.hasLocalLlamaServer=current->hasLocalLlamaServer;
        hw.hasAllThreeCuda13Dlls=current->hasAllThreeCuda13Dlls;
    }
    runtimeChecked=needsRuntime();refresh();
}
void SetupWindow::click(int id){
    if(id==IDCANCEL){
        if(active){stop=true;poll();return;}
        DestroyWindow(window);return;
    }
    if(active || completed || !IsWindowEnabled(GetDlgItem(window,id)))return;
    if(id==fastId || id==vulkanId){
        vulkan=id==vulkanId;runtimeChecked=needsRuntime();consent=draft=false;
    }else if(id>=eightId && id<=smallId){
        model=SetupModel(id-eightId);consent=draft=false;
        if(!canFast()){vulkan=true;runtimeChecked=needsRuntime();}
    }else if(id==runtimeId){runtimeChecked=!runtimeChecked;consent=false;}
    else if(id==draftId){draft=!draft;consent=false;}
    else if(id==consentId)consent=!consent;
    else if(id==hfId || id==licenseId){
        Str url=L"https://huggingface.co/"+modelRepository(model);
        if(id==licenseId)url+=L"/blob/main/LICENSE/en";
        // Only an explicit link click opens a fixed HTTPS URL. No shell is involved in installation.
        SHELLEXECUTEINFOW open{};open.cbSize=sizeof(open);open.hwnd=window;
        open.fMask=SEE_MASK_FLAG_NO_UI;open.lpVerb=L"open";open.lpFile=url.c_str();open.nShow=SW_SHOWNORMAL;
        winrt::check_bool(ShellExecuteExW(&open));
    }else if(id==installId)begin();
    if(!active)progress={};
    refresh();
}
LRESULT CALLBACK SetupWindow::proc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    auto self=reinterpret_cast<SetupWindow*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(!self)return DefWindowProcW(h,msg,wp,lp);
    try{
        if(suppressMenu(msg,wp))return 0;
        switch(msg){
        case WM_ERASEBKGND:return 1;
        case WM_CTLCOLORSTATIC:{
            auto dc=reinterpret_cast<HDC>(wp);
            SetTextColor(dc,ink);SetBkColor(dc,card);SetDCBrushColor(dc,card);
            return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
        }
        case WM_PAINT:{
            Paint target(h);
            self->paint(target.dc);return 0;
        }
        case WM_DRAWITEM:{
            auto draw=reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if(draw && draw->CtlType==ODT_BUTTON){
                self->drawControl(draw->hDC,int(draw->CtlID),(draw->itemState&ODS_FOCUS)!=0,(draw->itemState&ODS_SELECTED)!=0);
                return TRUE;
            }
            break;
        }
        case WM_DPICHANGED:
            self->layout(HIWORD(wp),reinterpret_cast<RECT*>(lp));self->refresh();return 0;
        case WM_EXITSIZEMOVE:case WM_DISPLAYCHANGE:case WM_SETTINGCHANGE:
            self->layout(GetDpiForWindow(h));self->refresh();break;
        case WM_COMMAND:
            if(HIWORD(wp)==BN_CLICKED)self->click(LOWORD(wp));
            return 0;
        case WM_TIMER:if(wp==1)self->poll();return 0;
        case WM_CLOSE:self->click(IDCANCEL);return 0;
        case WM_NCDESTROY:self->window=nullptr;SetWindowLongPtrW(h,GWLP_USERDATA,0);break;
        }
    }catch(...){
        if(ui::handlePaintFailure(h,msg))return msg==WM_DRAWITEM?TRUE:0;
        self->progress={errorText()};self->refresh();
    }
    return DefWindowProcW(h,msg,wp,lp);
}
void SetupWindow::preview(const Path& file,unsigned scale,const RECT* workArea){
    require(window && !IsWindowVisible(window),"Hidden setup preview only");
    layout(scale,nullptr,workArea);
    RECT client{};GetClientRect(window,&client);
    OwnedFrame f(client.right,client.bottom);
    MemoryDC buffer;
    auto dc=buffer.dc;
    BITMAPINFO bi{};bi.bmiHeader={sizeof(BITMAPINFOHEADER),f.w,-f.h,1,32,BI_RGB};
    void* data{};auto bmp=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&data,nullptr,0);
    GdiObject bitmap(bmp);
    winrt::check_pointer(data);
    Selection selected(dc,bmp);
    paint(dc);
    bool valid=true;
    std::vector<RECT> rects;
    for(auto& c:controls){
        RECT r{};GetWindowRect(GetDlgItem(window,c.id),&r);
        MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&r),2);
        valid&=r.left>=0 && r.top>=0 && r.right<=f.w && r.bottom<=f.h && r.right>r.left && r.bottom>r.top;
        RECT intersection{};
        for(auto& other:rects)valid&=!IntersectRect(&intersection,&r,&other);
        rects.push_back(r);
        SavedDC state(dc);
        IntersectClipRect(dc,r.left,r.top,r.right,r.bottom);SetViewportOrgEx(dc,r.left,r.top,nullptr);
        drawControl(dc,c.id);
    }
    GdiFlush();memcpy(f.data.data(),data,4*f.data.size());
    require(valid,"Setup control overlap or overflow");
    for(auto& pixel:f.data)pixel|=0xff000000;
    f.save(file);
}
}
