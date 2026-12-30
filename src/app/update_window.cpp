#include "update_window.h"
#include "settings_window.h"
#include "core/log.h"
#include "window_painter.h"

namespace md {
namespace {
using namespace ui;
constexpr int width=584,height=420;
enum { checkId=101,githubId,installId,notesId };
struct Control {int id;Rect rect;const wchar_t* label;};
constexpr Control controls[]{
    {checkId,{24,360,108,36},L"다시 확인"},{githubId,{142,360,134,36},L"GitHub 보기 ↗"},
    {IDCANCEL,{316,360,86,36},L"취소"},{installId,{412,360,148,36},L"지금 업데이트"}
};
}
UpdateWindow::~UpdateWindow(){
    cancel();
    if(window)DestroyWindow(window);
    if(font)DeleteObject(font);
}
void UpdateWindow::createHidden(HINSTANCE instance){
    WNDCLASSW cls{};
    cls.hInstance=instance;cls.lpfnWndProc=proc;cls.lpszClassName=L"Madodra.Update";
    cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);cls.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(1));
    if(!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)winrt::throw_last_error();
    window=CreateWindowExW(0,cls.lpszClassName,L"마도라 번역  ·  업데이트",WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN,
                           CW_USEDEFAULT,CW_USEDEFAULT,width,height,nullptr,nullptr,instance,nullptr);
    winrt::check_pointer(window);
    try{
        require(diag::excludeFromCapture(window,L"update"),"업데이트 창 캡처 제외 실패");
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        BOOL dark=TRUE;DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
        notes=CreateWindowExW(0,L"EDIT",L"",WS_VISIBLE|WS_CHILD|WS_TABSTOP|WS_VSCROLL|ES_READONLY|ES_MULTILINE|
            ES_AUTOVSCROLL,0,0,1,1,window,reinterpret_cast<HMENU>(INT_PTR(notesId)),instance,nullptr);
        require(protectEdit(notes),"업데이트 내용 표시 실패");
        for(auto& c:controls){
            auto child=CreateWindowExW(0,L"BUTTON",c.label,WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,0,0,1,1,
                window,reinterpret_cast<HMENU>(INT_PTR(c.id)),instance,nullptr);
            winrt::check_pointer(child);
        }
        layout(GetDpiForWindow(window));refresh();
    }catch(...){
        DestroyWindow(window);
        window=notes=nullptr;
        if(font)DeleteObject(std::exchange(font,nullptr));
        throw;
    }
}
void UpdateWindow::show(HINSTANCE instance){
    if(!window)createHidden(instance);
    ShowWindow(window,SW_RESTORE);SetForegroundWindow(window);
    if(!worker.joinable())begin(false);
    refresh();
}
void UpdateWindow::startup(){
    if(!started)begin(false);
}
void UpdateWindow::begin(bool download){
    if(worker.joinable())return;
    started=true;installing=download;done=false;stop=false;
    pending=progress={download?L"다운로드 준비 중…":L"GitHub에서 정식 버전 확인 중…"};
    worker=std::jthread([this,download]{
        result=attempt([&]{
            Apartment apartment;
            if(!download)return checkForUpdate([this]{return stop.load();});
            downloadUpdate(root,*release,stop,[this](const SetupProgress& info){
                std::lock_guard lock(guard);pending=info;
            });
            return *release;
        });
        done=true;
    });
    refresh();
}
void UpdateWindow::cancel(){
    stop=true;
    if(worker.joinable())worker.join();
    if(installing)cleanupUpdate(root);
    installing=false;progress={};
}
void UpdateWindow::poll(){
    if(!worker.joinable())return;
    if(!done){
        if(installing){
            std::lock_guard lock(guard);
            progress=pending;
            if(window)InvalidateRect(window,nullptr,FALSE);
        }
        return;
    }
    worker.join();
    bool download=std::exchange(installing,false);
    if(!result){
        diag::warn(L"update",L"{} failed",download?L"Download":L"Release check");
        if(!download){
            release.reset();
            if(checked)checked({});
        }
        progress={L"실패 · "+result.error().message};
    }else if(download){
        auto launched=attempt([&]{apply();});
        if(!launched)progress={L"업데이트 실행 실패 · "+launched.error().message};
    }else{
        release=std::move(*result);
        if(checked)checked(*release);
        progress={release->available?L"새 버전을 설치하면 앱이 자동으로 다시 시작됩니다.":L"최신 버전입니다."};
    }
    refresh();
}
void UpdateWindow::refresh(){
    if(!window)return;
    EnableWindow(GetDlgItem(window,checkId),!worker.joinable());
    EnableWindow(GetDlgItem(window,installId),!worker.joinable() && release && release->available &&
                 release->zip.sha256.size()==64);
    SetWindowTextW(notes,release?release->notes.c_str():L"");
    for(auto& c:controls)InvalidateRect(GetDlgItem(window,c.id),nullptr,TRUE);
    InvalidateRect(window,nullptr,FALSE);
}
void UpdateWindow::click(int id){
    if(id==IDCANCEL){cancel();DestroyWindow(window);return;}
    if(!IsWindowEnabled(GetDlgItem(window,id)))return;
    if(id==checkId)begin(false);
    else if(id==installId)begin(true);
    else if(id==githubId){
        auto page=release?release->page:Str(releasePage)+L"latest";
        SHELLEXECUTEINFOW open{sizeof(SHELLEXECUTEINFOW)};
        open.fMask=SEE_MASK_FLAG_NO_UI;open.hwnd=window;open.lpVerb=L"open";open.lpFile=page.c_str();open.nShow=SW_SHOWNORMAL;
        winrt::check_bool(ShellExecuteExW(&open));
    }
}
void UpdateWindow::layout(unsigned requested,const RECT* work){
    RECT anchor{},border{};
    GetWindowRect(window,&anchor);
    MONITORINFO mi{sizeof(MONITORINFO)};
    winrt::check_bool(GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&mi));
    auto area=work?*work:mi.rcWork;
    winrt::check_bool(AdjustWindowRectExForDpi(&border,DWORD(GetWindowLongPtrW(window,GWL_STYLE)),FALSE,0,GetDpiForWindow(window)));
    auto bw=border.right-border.left,bh=border.bottom-border.top;
    dpi=unsigned(std::max(1L,std::min({LONG(requested),(area.right-area.left-bw)*96/width,(area.bottom-area.top-bh)*96/height})));
    Painter p{nullptr,dpi};
    auto w=p.px(width)+bw,h=p.px(height)+bh;
    auto x=std::clamp(anchor.left,area.left,std::max(area.left,area.right-w));
    auto y=std::clamp(anchor.top,area.top,std::max(area.top,area.bottom-h));
    SetWindowPos(window,nullptr,x,y,w,h,SWP_NOACTIVATE|SWP_NOZORDER|(work?SWP_NOSENDCHANGING:0));
    auto place=[&](HWND child,Rect rect){
        auto r=p.area(rect);
        SetWindowPos(child,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
    };
    for(auto& c:controls)place(GetDlgItem(window,c.id),c.rect);
    place(notes,{38,98,508,137});
    auto next=CreateFontW(-p.px(14),0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Malgun Gothic");
    winrt::check_pointer(next);
    SendMessageW(notes,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
    if(font)DeleteObject(font);
    font=next;InvalidateRect(window,nullptr,TRUE);
}
void UpdateWindow::paint(HDC dc){
    Painter p{dc,dpi};
    p.panel({0,0,width,height},bg,0);
    p.text({24,12,240,34},L"앱 업데이트",22,ink,false,true);
    p.text({24,49,530,25},L"현재 버전  v"+Str(appVersion)+(release?L"      최신 버전  v"+release->latestVersion:L""),14,accent);
    p.panel({24,84,536,165},card);
    p.text({24,257,536,24},L"설정·캐시·모델·CUDA/Vulkan·추가 용어집은 그대로 유지됩니다.",13,mint);
    auto status=progress.status;
    if(progress.speedBps>0)
        status=std::format(L"다운로드 중   {:.1f} / {:.1f} MiB    ·    {:.1f} MiB/s",
            double(progress.bytesDone)/1048576,double(progress.bytesTotal)/1048576,progress.speedBps/1048576);
    p.text({24,289,536,26},status,13);
    p.panel({24,322,536,7},sub,4);
    if(progress.bytesTotal)p.panel({24,322,int(progress.bytesDone*536/progress.bytesTotal),7},accent,4);
}
bool UpdateWindow::dispatch(MSG& msg){
    if(!window || !IsWindowEnabled(window) || (msg.hwnd!=window && !IsChild(window,msg.hwnd)))return false;
    if(msg.message==WM_KEYDOWN){
        if(msg.wParam==VK_ESCAPE){click(IDCANCEL);return true;}
        if(msg.wParam==VK_RETURN && msg.hwnd!=notes && msg.hwnd!=window){SendMessageW(msg.hwnd,BM_CLICK,0,0);return true;}
    }
    return IsDialogMessageW(window,&msg)!=FALSE;
}
LRESULT CALLBACK UpdateWindow::proc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    auto self=reinterpret_cast<UpdateWindow*>(GetWindowLongPtrW(h,GWLP_USERDATA));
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
            Paint target(h);self->paint(target.dc);return 0;
        }
        case WM_DRAWITEM:{
            auto& item=*reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            Painter p{item.hDC,self->dpi};
            auto found=std::ranges::find(controls,int(item.CtlID),&Control::id);
            if(found==std::end(controls))break;
            auto& c=*found;
            Rect r{0,0,c.rect.w,c.rect.h};
            bool enabled=!(item.itemState&ODS_DISABLED),primary=enabled && c.id==installId;
            p.panel(r,bg,0);
            p.panel(r,primary?accent:(item.itemState&ODS_SELECTED)?line:sub,8);
            p.text(r,c.label,14,primary?bg:enabled?ink:muted,true,primary);
            if(item.itemState&ODS_FOCUS){auto box=item.rcItem;InflateRect(&box,-4,-4);DrawFocusRect(item.hDC,&box);}
            return TRUE;
        }
        case WM_DPICHANGED:{
            auto pos=reinterpret_cast<RECT*>(lp);
            SetWindowPos(h,nullptr,pos->left,pos->top,0,0,SWP_NOSIZE|SWP_NOZORDER);
            self->layout(HIWORD(wp));return 0;
        }
        case WM_SETTINGCHANGE:case WM_DISPLAYCHANGE:case WM_EXITSIZEMOVE:
            self->layout(GetDpiForWindow(h));break;
        case WM_COMMAND:if(HIWORD(wp)==BN_CLICKED)self->click(LOWORD(wp));return 0;
        case WM_CLOSE:self->click(IDCANCEL);return 0;
        case WM_NCDESTROY:
            self->cancel();self->window=self->notes=nullptr;SetWindowLongPtrW(h,GWLP_USERDATA,0);break;
        }
    }catch(...){
        if(ui::handlePaintFailure(h,msg))return msg==WM_DRAWITEM?TRUE:0;
        self->progress={errorText()};self->refresh();
    }
    return DefWindowProcW(h,msg,wp,lp);
}
}
