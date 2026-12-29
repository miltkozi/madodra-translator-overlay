#include "ocr.h"
#include "translation.h"
#include "settings_window.h"
#include <commctrl.h>
#include <imm.h>
namespace md {
static constexpr auto composingKey=L"Madodra.Composing";
bool composing(HWND h){
    if(!h)return false;
    if(GetPropW(h,composingKey))return true;
    HIMC im=ImmGetContext(h);
    if(!im)return false;
    auto len=ImmGetCompositionStringW(im,GCS_COMPSTR,nullptr,0);
    ImmReleaseContext(h,im);
    return len>0;
}
static LRESULT CALLBACK editProc(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR){
    if(suppressMenu(msg,wp))return 0;
    if(msg==WM_IME_STARTCOMPOSITION)SetPropW(h,composingKey,reinterpret_cast<HANDLE>(1));
    if(msg==WM_IME_ENDCOMPOSITION || msg==WM_KILLFOCUS || msg==WM_NCDESTROY)RemovePropW(h,composingKey);
    if(msg==WM_GETDLGCODE && composing(h))return DefSubclassProc(h,msg,wp,lp)|DLGC_WANTALLKEYS;
    if(msg==WM_NCDESTROY)RemoveWindowSubclass(h,editProc,id);
    return DefSubclassProc(h,msg,wp,lp);
}
bool protectEdit(HWND h){return h && SetWindowSubclass(h,editProc,1,0);}

namespace {
constexpr int baseW=824,baseH=638;
constexpr auto bg=RGB(17,19,27),card=RGB(26,29,41),sub=RGB(36,40,55),line=RGB(50,55,73);
constexpr auto ink=RGB(239,241,251),muted=RGB(170,178,203),accent=RGB(193,177,255),mint=RGB(128,223,191);
struct Painter{
    HDC dc;unsigned dpi;
    int px(int x)const{return MulDiv(x,dpi,96);}
    RECT area(Rect r)const{return {px(r.x),px(r.y),px(r.right()),px(r.bottom())};}
    void panel(Rect r,COLORREF color,int radius=10)const{
        auto a=area(r);
        auto old=SelectObject(dc,GetStockObject(DC_BRUSH));auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
        SetDCBrushColor(dc,color);
        RoundRect(dc,a.left,a.top,a.right+1,a.bottom+1,px(radius*2),px(radius*2));
        SelectObject(dc,old);SelectObject(dc,pen);
    }
    void text(Rect r,const Str& s,int size=14,COLORREF col=ink,bool center=false,bool bold=false,
              const wchar_t* font=L"Malgun Gothic")const{
        auto rect=area(r);
        auto face=CreateFontW(-px(size),0,0,0,bold?FW_BOLD:FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,font);
        auto prev=SelectObject(dc,face);
        SetBkMode(dc,TRANSPARENT);SetTextColor(dc,col);
        DrawTextW(dc,s.c_str(),-1,&rect,DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS|(center?DT_CENTER:DT_LEFT));
        SelectObject(dc,prev);DeleteObject(face);
    }
};
constexpr const wchar_t* fontNames[]={L"Pretendard",L"Noto Sans KR",L"맑은 고딕"};
constexpr const wchar_t* bgRefreshNames[]={L"끔",L"보통",L"부드럽게"};
constexpr Rect fields[]={{45,487,250,34},{319,487,250,34}};
}
Str fieldText(HWND control){
    int n=GetWindowTextLengthW(control);
    require(n>0 && n<=511,"원문과 번역을 각각 1~511자로 입력해 주세요.");
    Str text(size_t(n)+1,0);
    require(GetWindowTextW(control,text.data(),n+1)==n,"입력 내용을 확인해 주세요.");
    text.resize(n);return text;
}
SettingsWindow::~SettingsWindow(){
    if(IsWindow(window))DestroyWindow(window);
    if(smallIcon)DestroyIcon(smallIcon);
    if(editFont)DeleteObject(editFont);
    if(field)DeleteObject(field);
}
void SettingsWindow::paint(HDC dc){
    Painter p{dc,dpi};buttons.clear();
    auto label=[&](int x,int y,int w,const Str& s){p.text({x,y,w,26},s,13,muted);};
    auto button=[&](int id,Rect r,const Str& s,bool primary=false){
        bool hot=hoverId==id;
        p.panel(r,primary?(hot?RGB(214,204,255):accent):(hot?RGB(66,72,95):sub),8);
        p.text(r,s,13,primary?bg:ink,true,primary);buttons.emplace_back(id,r);
    };
    auto toggle=[&](int id,Rect r,const Str& name,bool on){
        if(hoverId==id)p.panel(r,sub,6);
        p.text({r.x+4,r.y,r.w-49,r.h},name,14);
        p.panel({r.right()-39,r.y+(r.h-19)/2,35,19},on?accent:RGB(68,73,92),10);
        p.panel({r.right()-(on?20:36),r.y+(r.h-13)/2,13,13},on?bg:ink,7);
        buttons.emplace_back(id,r);
    };
    p.panel({0,0,baseW,baseH},bg,0);
    p.text({26,14,190,38},L"마도라 번역",23,ink,false,true);
    p.text({171,19,225,32},L"MADODRA   /   EXEDRA",12,accent,false,true);
    auto badge=[&](int x,int width,Str text,bool good){
        p.panel({x,18,width,30},good?RGB(28,53,52):sub,15);
        p.panel({x+12,29,8,8},good?mint:muted,5);
        p.text({x+26,18,width-30,30},text,12,good?mint:muted);
    };
    badge(406,162,info.linked?L"MadokaExedra 연결됨":L"게임 대기 중",info.linked);
    auto port=cfg.host.substr(cfg.host.rfind(L':'));
    badge(578,221,L"plamo3-madoka "+port+(info.online?L" 연결됨":info.owned?L" 시작 중":L" 중지됨"),info.online);
    p.panel({24,64,382,348},card,15);p.panel({418,64,382,348},card,15);
    p.text({44,76,130,34},L"빠른 제어",17,ink,false,true);
    bool external=!managedEndpoint(cfg) || (info.online && !info.owned);
    if(external)p.text({252,78,134,31},L"외부 서버 · 연결 전용",12,muted,true);
    else button(serverToggle,{271,78,115,31},info.busy?L"처리 중…":info.owned?L"서버 중지":L"서버 시작",!info.online);
    auto key=[&](int id,Str title){return title+L"   Alt+"+cfg.keys[id-1];};
    toggle(launchAuto,{40,115,349,32},L"앱 실행 시 서버 자동 시작",cfg.autostart);
    toggle(story,{40,147,349,32},key(story,L"스토리 자동 번역"),cfg.story);
    toggle(episode,{40,179,349,32},L"좌상단 에피소드 제목 포함",cfg.episode);
    toggle(choices,{40,211,349,32},L"선택지 번역",cfg.choices);
    toggle(autoScan,{40,243,349,32},key(autoScan,L"자동 UI 스캔"),cfg.autoUi);
    toggle(original,{40,275,349,32},key(original,L"원문 함께 보기"),cfg.original);
    button(scan,{44,356,169,38},key(scan,info.scanning?L"스캔 닫기":L"UI 1회 스캔"),true);
    button(edit,{221,356,165,38},key(edit,L"영역 드래그 조정"));
    p.text({438,76,180,34},L"외관과 동작",17,ink,false,true);
    button(defaults,{670,78,110,31},L"기본값 복원");
    auto step=[&](int id,int y,Str name,Str value){
        label(438,y,119,name);button(id,{563,y,30,28},L"−");button(id+1,{750,y,30,28},L"+");
        p.text({595,y,153,28},value,id==ocrPrev?13:14,ink,true);
    };
    // Keep the device name's entire column free, even at fractional DPI.
    step(ocrPrev,112,L"OCR 엔진",ocrChoice(cfg.ocrBackend).label);
    step(modelPrev,143,info.ocrTier.empty()?L"OCR 모델":L"OCR 모델 · "+info.ocrTier,
         Str(ocrModelChoice(cfg.ocrModel).label));
    step(fontPrev,174,L"글꼴",cfg.font==L"Malgun Gothic"?fontNames[2]:cfg.font);
    step(sizeDown,205,L"글자 크기",std::to_wstring(int(std::round(cfg.scale*100)))+L"%");
    step(opacityDown,236,L"배경 불투명도",std::to_wstring(int(std::round(cfg.opacity*100)))+L"%");
    step(bgRefreshPrev,267,L"배경 갱신",bgRefreshNames[std::clamp(cfg.bgRefresh,0,2)]);
    int shade=int((1-cfg.opacity)*62);
    p.panel({438,300,342,36},RGB(17+shade,20+shade,32+shade),9);
    p.text({442,300,334,36},L"우리, 내일도 함께하자.",int(17*cfg.scale),ink,true,true,cfg.font.c_str());
    toggle(cinema,{434,340,349,29},L"시네마틱 검은 띠 자동 보정",cfg.cinematic);
    toggle(visible,{434,370,349,29},key(visible,L"오버레이 숨기기"),info.hidden);
    p.panel({24,424,776,142},card,15);
    p.text({44,434,165,32},L"용어집과 캐시",17,ink,false,true);
    label(45,460,190,L"일본어 원문");label(319,460,194,L"한국어 번역");
    for(auto r:fields)p.panel(r,bg,7);
    p.text({295,487,24,34},L"→",16,muted,true);
    button(addTerm,{579,487,62,34},L"추가",true);
    button(openTerms,{650,487,130,34},L"용어집 파일 열기");
    button(clearCache,{579,433,201,34},armed?L"다시 눌러 삭제 확인":L"번역 캐시 비우기  ·  "+std::to_wstring(info.count)+L"건");
    p.text({45,527,730,30},info.note.empty()?(info.ocrStatus.empty()?L"새 용어는 서버를 다시 시작한 뒤 새 번역부터 적용됩니다.":info.ocrStatus):info.note,13,
        info.note.empty()?muted:mint);
    label(26,581,510,cfg.host+L"    ·    8080 / 8081 사용 차단");
    p.text({26,605,537,20},L"창을 닫아도 트레이에서 번역을 계속합니다.",12,muted);
    button(quit,{680,583,118,35},L"완전 종료");
}
int SettingsWindow::hit(int x,int y)const{
    x=MulDiv(x,96,dpi);y=MulDiv(y,96,dpi);
    for(auto& [id,r]:buttons)if(x>=r.x && y>=r.y && x<r.right() && y<r.bottom())return id;
    return 0;
}
void SettingsWindow::layout(){
    auto px=[&](int d){return MulDiv(d,dpi,96);};
    // Keep the class icon shared. Each DPI-specific small icon belongs to this window.
    auto icon=static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1),
                                           IMAGE_ICON,px(16),px(16),0));
    if(icon){
        SendMessageW(window,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(icon));
        if(smallIcon)DestroyIcon(smallIcon);
        smallIcon=icon;
    }
    auto old=editFont;
    editFont=CreateFontW(-px(14),0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Malgun Gothic");
    int i=0;
    for(auto child:{src,dst}){
        auto r=fields[i++];
        SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(editFont),TRUE);
        SetWindowPos(child,nullptr,px(r.x+7),px(r.y+7),px(r.w-14),px(22),SWP_NOZORDER);
    }
    if(old)DeleteObject(old);
    RECT r{0,0,px(baseW),px(baseH)};
    AdjustWindowRectExForDpi(&r,DWORD(GetWindowLongPtrW(window,GWL_STYLE)),FALSE,0,dpi);
    SetWindowPos(window,nullptr,0,0,r.right-r.left,r.bottom-r.top,SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOZORDER);
}
void SettingsWindow::createHidden(HINSTANCE instance){
    if(!window){
        WNDCLASSW cls{};cls.hInstance=instance;cls.lpfnWndProc=proc;
        cls.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(1));
        winrt::check_pointer(cls.hIcon);
        cls.lpszClassName=L"Madodra.Settings";cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        if(!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)winrt::throw_last_error();
        window=CreateWindowExW(0,cls.lpszClassName,L"마도라 번역  ·  설정",WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_CLIPCHILDREN,
            CW_USEDEFAULT,CW_USEDEFAULT,baseW,baseH,nullptr,nullptr,instance,nullptr);
        winrt::check_pointer(window);
        if(!SetWindowDisplayAffinity(window,WDA_EXCLUDEFROMCAPTURE)){
            DestroyWindow(window);window=nullptr;throw std::runtime_error("캡처 제외 실패로 설정 창을 열지 않았습니다.");
        }
        BOOL dark=TRUE;DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        field=CreateSolidBrush(bg);
        for(HWND* child:{&src,&dst}){
            *child=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,
                0,0,1,1,window,nullptr,instance,nullptr);
            if(!protectEdit(*child)){
                DestroyWindow(window);window=src=dst=nullptr;DeleteObject(field);field=nullptr;
                throw std::runtime_error("입력란을 보호하지 못했습니다.");
            }
        }
        dpi=GetDpiForWindow(window);layout();
    }
}
static void clampToWorkArea(HWND h){
    RECT rect{};MONITORINFO monitor{};monitor.cbSize=sizeof(monitor);
    if(!GetWindowRect(h,&rect) || !GetMonitorInfoW(MonitorFromRect(&rect,MONITOR_DEFAULTTONEAREST),&monitor))return;
    auto work=monitor.rcWork;
    int x=std::clamp(rect.left,work.left,std::max(work.left,work.right-(rect.right-rect.left)));
    int y=std::clamp(rect.top,work.top,std::max(work.top,work.bottom-(rect.bottom-rect.top)));
    if(x!=rect.left || y!=rect.top)SetWindowPos(h,nullptr,x,y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
}
void SettingsWindow::show(HINSTANCE instance,bool glossaryFocus){
    createHidden(instance);
    clampToWorkArea(window);
    ShowWindow(window,SW_RESTORE);SetForegroundWindow(window);refresh();
    if(glossaryFocus)SetFocus(src);
}
void SettingsWindow::hide(){if(window){disarm();ShowWindow(window,SW_HIDE);}}
void SettingsWindow::refresh(){if(window && IsWindowVisible(window))InvalidateRect(window,nullptr,FALSE);}
void SettingsWindow::disarm(){
    if(!armed)return;
    armed.reset();KillTimer(window,2);refresh();
}
void SettingsWindow::click(int id){
    if(id==clearCache){
        auto now=Clock::now();
        if(!armed || now-*armed>=4s){
            SetFocus(window);
            if(SetTimer(window,2,4000,nullptr))armed=now;
            refresh();return;
        }
        if(!confirmDelay(now-*armed))return;
    }
    disarm();if(id)command(id);refresh();
}
LRESULT CALLBACK SettingsWindow::proc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    auto s=reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(!s)return DefWindowProcW(h,msg,wp,lp);
    try{
        if(suppressMenu(msg,wp))return 0;
        if(s->onFocus && ((msg==WM_ACTIVATE && LOWORD(wp)!=WA_INACTIVE) ||
            (msg==WM_COMMAND && HIWORD(wp)==EN_SETFOCUS)))s->onFocus();
        if((msg==WM_ACTIVATE && LOWORD(wp)==WA_INACTIVE) || msg==WM_KILLFOCUS ||
           (msg==WM_COMMAND && HIWORD(wp)==EN_SETFOCUS))s->disarm();
        switch(msg){
        case WM_TIMER:if(wp==2)s->disarm();return 0;
        case WM_CLOSE:s->hide();return 0;
        case WM_ERASEBKGND:return 1;
        case WM_CTLCOLOREDIT:{
            auto dc=reinterpret_cast<HDC>(wp);SetTextColor(dc,ink);SetBkColor(dc,bg);
            return reinterpret_cast<LRESULT>(s->field);}
        case WM_PAINT:{
            PAINTSTRUCT ps{};auto dc=BeginPaint(h,&ps);
            RECT r{};GetClientRect(h,&r);auto mem=CreateCompatibleDC(dc);
            auto bmp=CreateCompatibleBitmap(dc,r.right,r.bottom);auto old=SelectObject(mem,bmp);
            s->paint(mem);BitBlt(dc,0,0,r.right,r.bottom,mem,0,0,SRCCOPY);
            SelectObject(mem,old);DeleteObject(bmp);DeleteDC(mem);EndPaint(h,&ps);return 0;}
        case WM_DPICHANGED:{
            s->dpi=HIWORD(wp);auto pos=reinterpret_cast<RECT*>(lp);
            SetWindowPos(h,nullptr,pos->left,pos->top,0,0,SWP_NOSIZE|SWP_NOZORDER);s->layout();clampToWorkArea(h);return 0;}
        case WM_LBUTTONUP:s->click(s->hit(GET_X_LPARAM(lp),GET_Y_LPARAM(lp)));return 0;
        case WM_MOUSEMOVE:{
            int id=s->hit(GET_X_LPARAM(lp),GET_Y_LPARAM(lp));
            if(id!=s->hoverId){s->hoverId=id;s->refresh();}
            if(id)SetCursor(LoadCursorW(nullptr,IDC_HAND));
            return 0;}
        }
    }catch(...){OutputDebugStringW(errorText().c_str());}
    return DefWindowProcW(h,msg,wp,lp);
}
void SettingsWindow::preview(const Path& path,unsigned scale){
    dpi=scale;
    Frame f(MulDiv(baseW,dpi,96),MulDiv(baseH,dpi,96));
    auto dc=CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};bi.bmiHeader={sizeof(BITMAPINFOHEADER),f.w,-f.h,1,32,BI_RGB};
    void* data{};auto bmp=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&data,nullptr,0);
    if(!bmp){DeleteDC(dc);throw std::runtime_error("Preview allocation failed");}
    auto old=SelectObject(dc,bmp);paint(dc);GdiFlush();memcpy(f.data.data(),data,4*f.data.size());
    SelectObject(dc,old);DeleteObject(bmp);DeleteDC(dc);
    for(auto& c:f.data)c|=0xff000000;
    for(auto [id,r]:buttons)require(id && r.x>=0 && r.y>=0 && r.right()<=baseW && r.bottom()<=baseH,"Settings layout overflow");
    for(size_t i=0;i<buttons.size();++i)for(size_t j=0;j<i;++j){
        auto a=buttons[i].second.native(),b=buttons[j].second.native();RECT hitBox{};
        require(!IntersectRect(&hitBox,&a,&b),"Settings controls overlap");
    }
    f.save(path);
}
}
