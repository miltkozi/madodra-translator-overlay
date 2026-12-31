#include "ocr.h"
#include "translation.h"
#include "settings_window.h"
#include "updater.h"
#include "core/log.h"
#include "window_painter.h"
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
constexpr int baseW=824,baseH=622;
using namespace ui;
constexpr const wchar_t* fontNames[]={L"Pretendard",L"Noto Sans KR",L"맑은 고딕"};
constexpr const wchar_t* bgRefreshNames[]={L"끔",L"보통",L"부드럽게"};
constexpr Rect fields[]={{45,487,190,34},{259,487,190,34}};
struct Action {int id;Rect box;const wchar_t* label;};
constexpr Action actions[]={
    {addTerm,{459,487,62,34},L"추가"},
    {openTerms,{531,487,125,34},L"용어집 파일 열기"},
    {openLogs,{666,487,114,34},L"로그 폴더 열기"}
};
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
static Str backendName(SetupBackend backend){
    return backend==SetupBackend::LlamaCppVulkan?L"llama.cpp":L"plamo3-madoka";
}
Str Status::serverName(const Config& cfg)const{
    if(!cfg.translationIssue.empty())return L"번역 설정 확인 필요";
    if(cfg.provider==TranslateProvider::AzureTranslator)return L"Azure 번역";
    if(cfg.provider==TranslateProvider::GoogleTranslate)return L"Google 번역";
    if(cfg.provider!=TranslateProvider::Local){
        auto ep=attempt([&]{return translationEndpoint(cfg);});
        Str name=cfg.provider==TranslateProvider::DeepL?L"DeepL":cfg.provider==TranslateProvider::RemotePlamo?L"원격 PLaMo":
                 cfg.provider==TranslateProvider::PfnPlamo?L"PFN PLaMo API":L"OpenAI";
        if(cfg.provider==TranslateProvider::PfnPlamo && ep && ep->origin==L"https://api.platform.preferredai.jp:443")
            return name;
        return name+L" · "+(ep?ep->displayHost:L"주소 확인");
    }
    if(online && !activeServer)return L"외부 서버";
    return backendName(activeServer.value_or(cfg.configuredBackend()));
}
const wchar_t* Status::glossaryNotice(const Config& cfg)const{
    using enum TranslateProvider;
    if(cfg.provider==DeepL || cfg.provider==AzureTranslator || cfg.provider==GoogleTranslate)
        return L"이 PC에서 화자와 원문이 정확히 일치하는 UI 문구에만 적용됩니다.";
    if(editableChat(cfg.provider))
        return L"다음 번역부터 일치하는 용어를 프롬프트에도 보냅니다.";
    if(online && !activeServer)return L"직접 실행한 로컬 서버의 용어집은 서버에서 관리하세요.";
    return activeServer.value_or(cfg.configuredBackend())==SetupBackend::LlamaCppVulkan?
        L"Vulkan은 다음 번역부터 일치하는 용어를 프롬프트에도 보냅니다.":L"Fast 서버를 재시작하면 새 번역부터 적용됩니다.";
}
Str Status::pendingNotice(const Config& cfg)const{
    if(cfg.provider!=TranslateProvider::Local || !activeServer || *activeServer==cfg.configuredBackend())return {};
    return backendName(cfg.configuredBackend())+L" (다음 시작 시 변경 예정)";
}
void SettingsWindow::paint(HDC dc){
    Painter p{dc,dpi};buttons.clear();
    auto label=[&](int x,int y,int w,const Str& s){p.text({x,y,w,26},s,13,muted);};
    auto button=[&](int id,Rect r,const Str& s,bool primary=false){
        bool hot=hoverId==id;
        p.panel(r,primary?(hot?RGB(214,204,255):accent):(hot?RGB(66,72,95):sub),8);
        p.text(r,s,13,primary?bg:ink,true,primary);buttons.emplace_back(id,r);
    };
    auto toggle=[&](int id,Rect r,std::wstring_view name,bool on){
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
    const bool local=cfg.provider==TranslateProvider::Local;
    if(local || info.hasManagedJob()){
        auto colon=cfg.host.rfind(L':');
        auto port=colon==Str::npos?Str{}:cfg.host.substr(colon);
        Str serverLabel=info.serverName(cfg)+L" "+port+(info.online?L" 연결됨":info.activeServer?L" 시작 중":L" 중지됨");
        if(info.issue==ManagedIssue::unknown)serverLabel=L"관리 서버 상태 확인 불가";
        if(info.issue==ManagedIssue::unmatched)serverLabel=L"관리 서버 응답 미확인";
        if(info.issue==ManagedIssue::stopFailed)serverLabel=L"관리 서버 중지 실패";
        badge(578,221,serverLabel,info.online);
    }else badge(578,221,info.serverName(cfg),info.online);
    p.panel({24,64,382,348},card,15);p.panel({418,64,382,348},card,15);
    p.text({44,76,130,34},L"빠른 제어",17,ink,false,true);
    bool external=!managedEndpoint(cfg) || (info.online && !info.activeServer);
    if(!local && !info.hasManagedJob())p.text({252,78,134,31},L"외부 번역 모드",12,accent,true);
    else if(external && !info.hasManagedJob())p.text({252,78,134,31},L"외부 서버 · 연결 전용",12,muted,true);
    else button(serverToggle,{271,78,115,31},info.serverButton(),!info.online);
    auto key=[&](int id,Str title){return title+L"   Alt+"+cfg.keys[id-1];};
    if(local)toggle(launchAuto,{40,115,349,32},L"앱 실행 시 서버 자동 시작",cfg.autostart);
    else label(44,118,342,info.online?L"외부 번역 준비됨":L"외부 API / 서버 설정을 확인하세요.");
    toggle(story,{40,147,349,32},key(story,L"스토리 자동 번역"),cfg.story);
    toggle(episode,{40,179,349,32},L"좌상단 에피소드 제목 포함",cfg.episode);
    toggle(choices,{40,211,349,32},L"선택지 번역",cfg.choices);
    toggle(autoScan,{40,243,349,32},key(autoScan,L"자동 UI 스캔"),cfg.autoUi);
    toggle(original,{40,275,349,32},key(original,L"원문 함께 보기"),cfg.original);
    button(openSetup,{44,312,169,35},L"로컬 원클릭 설치...");
    button(openExternal,{221,312,165,35},L"외부 API / 서버...");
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
    step(modelPrev,141,info.ocrTier.empty()?L"OCR 모델":L"OCR 모델 · "+info.ocrTier,
         Str(ocrModelChoice(cfg.ocrModel).label));
    step(fontPrev,170,L"글꼴",cfg.font==L"Malgun Gothic"?fontNames[2]:cfg.font);
    step(sizeDown,199,L"글자 크기",std::to_wstring(int(std::round(cfg.scale*100)))+L"%");
    step(opacityDown,228,L"배경 불투명도",std::to_wstring(int(std::round(cfg.opacity*100)))+L"%");
    step(bgRefreshPrev,257,L"배경 갱신",bgRefreshNames[std::clamp(cfg.bgRefresh,0,2)]);
    int shade=int((1-cfg.opacity)*62);
    p.panel(fontPreview,RGB(17+shade,20+shade,32+shade),9);
    p.text({fontPreview.x+4,fontPreview.y,fontPreview.w-8,fontPreview.h},L"우리, 내일도 함께하자.",int(17*cfg.scale),ink,true,true,cfg.font.c_str());
    toggle(cinema,{434,328,349,26},L"시네마틱 검은 띠 자동 보정",cfg.cinematic);
    toggle(visible,{434,354,349,26},key(visible,L"오버레이 숨기기"),info.hidden);
    toggle(obsOutput,{434,380,349,26},L"OBS 녹화 출력",cfg.obsOverlay);
    wchar_t url[32]{};
    swprintf_s(url,L"http://127.0.0.1:%u/",cfg.obsPort);
    p.text({557,380,181,26},url,12,muted);
    p.panel({24,424,776,142},card,15);
    p.text({44,434,165,32},L"용어집과 캐시",17,ink,false,true);
    label(45,460,190,L"일본어 원문");label(259,460,190,L"한국어 번역");
    for(auto r:fields)p.panel(r,bg,7);
    p.text({235,487,24,34},L"→",16,muted,true);
    for(auto& action:actions)button(action.id,action.box,action.label,action.id==addTerm);
    button(clearCache,{579,433,201,34},armed?L"다시 눌러 삭제 확인":L"번역 캐시 비우기  ·  "+std::to_wstring(info.count)+L"건");
    auto tip=info.glossaryNotice(cfg);
    p.text({45,527,730,30},info.note.empty()?(info.ocrStatus.empty()?tip:info.ocrStatus):info.note,13,
        info.note.empty()?muted:mint);
    if(local)label(26,570,424,cfg.host+L"    ·    8080 / 8081 사용 차단");
    else{
        auto ep=attempt([&]{return translationEndpoint(cfg);});
        label(26,570,424,!cfg.translationIssue.empty()?L"외부 API / 서버에서 번역 설정을 수정하세요.":
              ep?ep->origin:L"외부 서버 주소를 확인하세요.");
    }
    auto pending=info.pendingNotice(cfg);
    p.text({26,596,424,20},pending.empty()?L"창을 닫아도 트레이에서 번역을 계속합니다.":pending,12,pending.empty()?muted:accent);
    button(openUpdate,{464,577,206,35},info.updateAvailable?L"v"+info.latestVersion+L" 업데이트 가능":
           L"v"+Str(appVersion)+L"  ·  업데이트 확인",info.updateAvailable);
    button(quit,{680,577,118,35},L"완전 종료");
}
int SettingsWindow::hit(int x,int y)const{
    x=MulDiv(x,96,dpi);y=MulDiv(y,96,dpi);
    for(auto& [id,r]:buttons)if(x>=r.x && y>=r.y && x<r.right() && y<r.bottom())return id;
    return 0;
}
void SettingsWindow::layout(unsigned requested,const RECT* previewWork){
    MONITORINFO monitor{sizeof(MONITORINFO)};
    RECT anchor{},border{};
    winrt::check_bool(GetWindowRect(window,&anchor));
    winrt::check_bool(GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor));
    auto work=previewWork?*previewWork:monitor.rcWork;
    // The title bar uses the monitor's DPI even if the content must fit a short display.
    winrt::check_bool(AdjustWindowRectExForDpi(&border,DWORD(GetWindowLongPtrW(window,GWL_STYLE)),
                                             FALSE,0,GetDpiForWindow(window)));
    LONG borderW=border.right-border.left,borderH=border.bottom-border.top;
    auto fitW=(work.right-work.left-borderW)*96/baseW;
    auto fitH=(work.bottom-work.top-borderH)*96/baseH;
    dpi=unsigned(std::max(1L,std::min({LONG(requested),fitW,fitH})));
    auto px=[&](int d){return MulDiv(d,dpi,96);};
    // Keep the class icon shared. Each DPI-specific small icon belongs to this window.
    auto icon=static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1),
                                           IMAGE_ICON,MulDiv(16,requested,96),MulDiv(16,requested,96),0));
    if(icon){
        SendMessageW(window,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(icon));
        if(smallIcon)DestroyIcon(smallIcon);
        smallIcon=icon;
    }
    auto next=CreateFontW(-px(14),0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Malgun Gothic");
    winrt::check_pointer(next);
    auto old=std::exchange(editFont,next);
    int i=0;
    for(auto child:{src,dst}){
        auto r=fields[i++];
        SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(editFont),TRUE);
        SetWindowPos(child,nullptr,px(r.x+7),px(r.y+7),px(r.w-14),px(22),SWP_NOZORDER);
    }
    if(old)DeleteObject(old);
    LONG w=px(baseW)+borderW,h=px(baseH)+borderH;
    auto x=std::clamp(anchor.left,work.left,std::max(work.left,work.right-w));
    auto y=std::clamp(anchor.top,work.top,std::max(work.top,work.bottom-h));
    // A hidden preview can target a taller work area than the host monitor.
    // Keep DefWindowProc from clamping it to the host's maximum track size.
    const UINT flags=SWP_NOACTIVATE|SWP_NOZORDER|(previewWork?SWP_NOSENDCHANGING:0);
    winrt::check_bool(SetWindowPos(window,nullptr,x,y,w,h,flags));
    InvalidateRect(window,nullptr,TRUE);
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
        if(!diag::excludeFromCapture(window,L"settings")){
            DestroyWindow(window);window=nullptr;throw std::runtime_error("캡처 제외 실패로 설정 창을 열지 않았습니다.");
        }
        BOOL dark=TRUE;DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        field=CreateSolidBrush(bg);
        if(!field){DestroyWindow(window);window=nullptr;throw std::runtime_error("Settings brush allocation failed");}
        for(HWND* child:{&src,&dst}){
            *child=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,
                0,0,1,1,window,nullptr,instance,nullptr);
            if(!protectEdit(*child)){
                DestroyWindow(window);window=src=dst=nullptr;DeleteObject(field);field=nullptr;
                throw std::runtime_error("입력란을 보호하지 못했습니다.");
            }
        }
        layout(GetDpiForWindow(window));
    }
}
void SettingsWindow::show(HINSTANCE instance,bool glossaryFocus){
    createHidden(instance);
    ShowWindow(window,SW_RESTORE);
    layout(GetDpiForWindow(window));
    SetForegroundWindow(window);refresh();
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
void SettingsWindow::displayEvent(UINT message,WPARAM reason,bool minimized,unsigned requested,const RECT* work){
    if(message==WM_SETTINGCHANGE && reason!=SPI_SETWORKAREA)return;
    if(message==WM_SIZE){
        if(!pendingRelayout || (reason!=SIZE_RESTORED && reason!=SIZE_MAXIMIZED))return;
    }else if(minimized){
        pendingRelayout=true;
        return;
    }
    // SetWindowPos in layout can synchronously send another WM_SIZE.
    pendingRelayout=false;
    layout(requested,work);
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
            Paint target(h);
            RECT r{};winrt::check_bool(GetClientRect(h,&r));
            MemoryDC buffer(target.dc);
            GdiObject bitmap(CreateCompatibleBitmap(target.dc,r.right,r.bottom));
            Selection selected(buffer.dc,bitmap.handle);
            s->paint(buffer.dc);BitBlt(target.dc,0,0,r.right,r.bottom,buffer.dc,0,0,SRCCOPY);
            return 0;}
        case WM_DPICHANGED:{
            auto pos=reinterpret_cast<RECT*>(lp);
            SetWindowPos(h,nullptr,pos->left,pos->top,0,0,SWP_NOSIZE|SWP_NOZORDER);
            s->layout(HIWORD(wp));return 0;}
        case WM_SETTINGCHANGE:
        case WM_EXITSIZEMOVE:
        case WM_DISPLAYCHANGE:
        case WM_SIZE:
            s->displayEvent(msg,wp,IsIconic(h)!=FALSE,GetDpiForWindow(h));
            break;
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
void SettingsWindow::preview(const Path& path,unsigned scale,const RECT* work){
    if(work)layout(scale,work);
    else dpi=scale;
    OwnedFrame f(MulDiv(baseW,dpi,96),MulDiv(baseH,dpi,96));
    MemoryDC buffer;
    auto dc=buffer.dc;
    BITMAPINFO bi{};bi.bmiHeader={sizeof(BITMAPINFOHEADER),f.w,-f.h,1,32,BI_RGB};
    void* data{};auto bmp=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&data,nullptr,0);
    GdiObject bitmap(bmp);
    winrt::check_pointer(data);
    Selection selected(dc,bmp);
    paint(dc);GdiFlush();memcpy(f.data.data(),data,4*f.data.size());
    for(auto& c:f.data)c|=0xff000000;
    Painter p{nullptr,dpi};
    RECT client{0,0,f.w,f.h};
    if(work)winrt::check_bool(GetClientRect(window,&client));
    for(auto [id,r]:buttons){
        auto rect=p.area(r);
        RECT overlap{};
        auto sample=p.area(fontPreview);
        require(!IntersectRect(&overlap,&rect,&sample),"Settings preview overlap");
        require(id && rect.left>=0 && rect.top>=0 && rect.right<=client.right && rect.bottom<=client.bottom,
                "Settings layout overflow");
    }
    for(size_t i=0;i<buttons.size();++i)for(size_t j=0;j<i;++j){
        auto a=nativeRect(buttons[i].second),b=nativeRect(buttons[j].second);RECT hitBox{};
        require(!IntersectRect(&hitBox,&a,&b),"Settings controls overlap");
    }
    auto font=CreateFontW(-p.px(13),0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Malgun Gothic");
    GdiObject face(font);
    MemoryDC measure;
    Selection measuring(measure.dc,font);
    bool fits=true;
    for(auto& action:actions){
        auto r=p.area(action.box);
        SIZE text{};
        fits&=GetTextExtentPoint32W(measure.dc,action.label,lstrlenW(action.label),&text) &&
              text.cx+4<=r.right-r.left && text.cy<=r.bottom-r.top && action.box.x>=fields[1].right();
    }
    require(fits,"Settings action text overflow");
    f.save(path);
}
}
