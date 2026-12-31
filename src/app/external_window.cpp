#include "external_window.h"
#include "settings_window.h"
#include "window_painter.h"
#include "translation.h"
#include "core/log.h"

namespace md {
namespace {
using namespace ui;
using enum TranslateProvider;
constexpr int width=596,height=496;
enum Id {localId=101,openId,deepId,azureId,googleId,remoteId,pfnId,urlId,modelId,keyId,freeId,proId,deleteId,testId};
// Unconfigured has no button. Keep provider ordinals independent of control IDs.
constexpr std::array providers{Local,OpenAiCompat,DeepL,AzureTranslator,GoogleTranslate,RemotePlamo,PfnPlamo};
int providerId(TranslateProvider provider){
    auto it=std::ranges::find(providers,provider);
    return it==providers.end()?0:localId+int(it-providers.begin());
}
struct Control {int id;Rect box;const wchar_t* label;};
constexpr Control controls[]={
    {localId,{24,54,130,34},L"로컬 서버"},{remoteId,{163,54,130,34},L"원격 PLaMo-3"},
    {pfnId,{302,54,130,34},L"PFN PLaMo API"},{openId,{441,54,131,34},L"OpenAI 호환"},
    {azureId,{24,96,176,34},L"Azure 번역"},{googleId,{210,96,176,34},L"Google 번역"},
    {deepId,{396,96,176,34},L"DeepL API"},
    {freeId,{278,140,153,28},L"Developer / Free"},{proId,{439,140,133,28},L"Growth / Pro"},
    {urlId,{24,174,548,34},nullptr},{modelId,{24,238,548,34},nullptr},
    {keyId,{24,302,446,34},nullptr},{deleteId,{478,302,94,34},L"키 삭제"},
    {testId,{24,436,140,38},L"연결 테스트"},{IDCANCEL,{313,436,102,38},L"취소"},
    {IDOK,{423,436,149,38},L"저장 및 적용"}
};
int fieldShift(TranslateProvider provider){
    return provider==GoogleTranslate?128:provider==AzureTranslator?64:0;
}
bool shown(int id,TranslateProvider provider){
    if(id==freeId || id==proId)return provider==DeepL;
    if(id==urlId)return !fieldShift(provider);
    if(id==modelId)return provider!=GoogleTranslate;
    return true;
}
Rect position(const Control& c,TranslateProvider provider){
    auto box=c.box;
    if(box.y>=174)box.y-=fieldShift(provider);
    return box;
}
void clearInput(HWND input){
    SetWindowTextW(input,L"");
    SendMessageW(input,EM_EMPTYUNDOBUFFER,0,0);
}
Str readInput(HWND input){
    int n=GetWindowTextLengthW(input);
    Str value(size_t(n)+1,0);
    require(GetWindowTextW(input,value.data(),n+1)==n,"입력 내용을 확인하세요.");
    value.resize(n);
    return value;
}
}
ExternalWindow::~ExternalWindow(){close();}
void ExternalWindow::stopTest(){
    if(window)KillTimer(window,1);
    worker.request_stop();
    if(worker.joinable())worker.join();
    testing=false;
}
void ExternalWindow::cleanupControls(){
    stopTest();
    settingFields=true;
    if(auto input=GetDlgItem(window,keyId))clearInput(input);
    settingFields=false;
}
void ExternalWindow::close(){
    if(window)DestroyWindow(window); // WM_DESTROY also handles owner-driven teardown.
    else stopTest();
    if(field)DeleteObject(std::exchange(field,nullptr));
    if(font)DeleteObject(std::exchange(font,nullptr));
}
void ExternalWindow::createHidden(HINSTANCE instance,HWND owner,const Config& cfg,Apply callback){
    close();
    apply=std::move(callback);
    saved=draft=cfg;pendingRelayout=testing=deleted=done=false;status.clear();
    storedKeyValid=cfg.provider!=Local && cfg.provider!=Unconfigured && !cfg.apiKeyDpapi.empty() &&
        unprotectApiKey(cfg.apiKeyDpapi,cfg.provider,cfg.apiKeyOrigin).has_value();
    WNDCLASSW cls{};
    cls.hInstance=instance;cls.lpfnWndProc=proc;cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    cls.lpszClassName=L"Madodra.External";cls.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(1));
    if(!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)winrt::throw_last_error();
    window=CreateWindowExW(0,cls.lpszClassName,L"마도라 번역 · 외부 API / 서버",
        WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,width,height,owner,nullptr,instance,nullptr);
    winrt::check_pointer(window);
    try{
        require(diag::excludeFromCapture(window,L"external"),"캡처 제외 설정에 실패했습니다.");
        BOOL dark=TRUE;DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
        field=CreateSolidBrush(sub);winrt::check_pointer(field);
        for(auto& c:controls){
            DWORD style=c.label?BS_OWNERDRAW:ES_AUTOHSCROLL;
            if(c.id==keyId)style|=ES_PASSWORD;
            auto control=CreateWindowExW(0,c.label?L"BUTTON":L"EDIT",c.label?c.label:L"",
                WS_CHILD|WS_TABSTOP|WS_VISIBLE|style,0,0,1,1,window,reinterpret_cast<HMENU>(INT_PTR(c.id)),instance,nullptr);
            winrt::check_pointer(control);
            if(!c.label){
                require(protectEdit(control),"입력란을 보호하지 못했습니다.");
                SendMessageW(control,EM_SETLIMITTEXT,c.id==keyId?4096:c.id==urlId?2048:256,0);
            }
        }
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        select(cfg.provider);
        RECT anchor{};
        layout(GetDpiForWindow(window),owner && GetWindowRect(owner,&anchor)?&anchor:nullptr);
    }catch(...){close();window=nullptr;throw;}
}
void ExternalWindow::show(HINSTANCE instance,HWND owner,const Config& cfg,Apply callback){
    if(!window)createHidden(instance,owner,cfg,std::move(callback));
    ShowWindow(window,SW_RESTORE);SetForegroundWindow(window);
    SetFocus(GetDlgItem(window,draft.provider==Unconfigured?localId:providerId(draft.provider)));
}
void ExternalWindow::displayEvent(UINT message,WPARAM reason,bool minimized,unsigned dpi){
    if(message==WM_SETTINGCHANGE && reason!=SPI_SETWORKAREA)return;
    if(message==WM_SIZE){
        if(!pendingRelayout || (reason!=SIZE_RESTORED && reason!=SIZE_MAXIMIZED))return;
    }else if(minimized){
        pendingRelayout=true;
        return;
    }
    // Clear before SetWindowPos can synchronously send WM_SIZE.
    pendingRelayout=false;
    layout(dpi);
}
void ExternalWindow::layout(unsigned dpi,const RECT* anchor,const RECT* previewWork){
    RECT rect{},border{};GetWindowRect(window,&rect);
    if(anchor)rect=*anchor;
    MONITORINFO mi{sizeof(mi)};
    winrt::check_bool(GetMonitorInfoW(MonitorFromRect(&rect,MONITOR_DEFAULTTONEAREST),&mi));
    auto work=previewWork?*previewWork:mi.rcWork;
    winrt::check_bool(AdjustWindowRectExForDpi(&border,DWORD(GetWindowLongPtrW(window,GWL_STYLE)),FALSE,0,GetDpiForWindow(window)));
    auto bw=border.right-border.left,bh=border.bottom-border.top;
    const int contentHeight=height-fieldShift(draft.provider);
    scale=unsigned(std::max(1L,std::min({LONG(dpi),(work.right-work.left-bw)*96/width,(work.bottom-work.top-bh)*96/contentHeight})));
    Painter p{nullptr,scale};
    auto old=font;
    font=CreateFontW(-p.px(14),0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Malgun Gothic");
    for(auto& c:controls){
        auto child=GetDlgItem(window,c.id);
        auto r=position(c,draft.provider);
        if(!c.label){r.x+=8;r.y+=6;r.w-=16;r.h-=10;}
        auto a=p.area(r);
        SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(font),FALSE);
        SetWindowPos(child,nullptr,a.left,a.top,a.right-a.left,a.bottom-a.top,SWP_NOZORDER|SWP_NOACTIVATE);
    }
    if(old)DeleteObject(old);
    auto w=p.px(width)+bw,h=p.px(contentHeight)+bh;
    auto x=std::clamp(rect.left,work.left,std::max(work.left,work.right-w));
    auto y=std::clamp(rect.top,work.top,std::max(work.top,work.bottom-h));
    SetWindowPos(window,nullptr,x,y,w,h,SWP_NOZORDER|SWP_NOACTIVATE);
    InvalidateRect(window,nullptr,FALSE);
}
bool ExternalWindow::matchesStoredKey()const{
    if(!storedKeyValid || draft.provider!=saved.provider)return false;
    auto ep=attempt([&]{return parseEndpoint(draft.provider,readInput(GetDlgItem(window,urlId)));});
    return ep && ep->origin==saved.apiKeyOrigin;
}
void ExternalWindow::refresh(){
    bool custom=editableChat(draft.provider);
    for(auto& c:controls){
        auto child=GetDlgItem(window,c.id);
        if(c.id==freeId || c.id==proId || c.id==urlId || c.id==modelId)
            ShowWindow(child,shown(c.id,draft.provider)?SW_SHOWNA:SW_HIDE);
        bool enabled=true;
        if(c.id==urlId)enabled=custom;
        if(c.id==modelId)enabled=custom || draft.provider==AzureTranslator;
        if(c.id==keyId)enabled=draft.provider!=Local && draft.provider!=Unconfigured;
        if(c.id==deleteId)enabled=!deleted && matchesStoredKey();
        if(c.id==testId || c.id==IDOK)enabled=draft.provider!=Unconfigured;
        EnableWindow(child,c.id==IDCANCEL || (enabled && !testing));
        InvalidateRect(child,nullptr,FALSE);
    }
    InvalidateRect(window,nullptr,FALSE);
}
void ExternalWindow::select(TranslateProvider provider){
    settingFields=true;
    auto old=draft.provider;
    if(draft.provider!=provider && saved.provider==provider){
        draft=saved;deleted=false;
    }else if(draft.provider!=provider){
        draft.provider=provider;
        draft.translationIssue.clear();
        draft.apiKeyDpapi.clear();draft.apiKeyOrigin.clear();deleted=false;
        draft.externalEndpoint.clear();draft.externalModel.clear();draft.azureRegion.clear();
    }
    if(provider==Unconfigured){
        draft.externalEndpoint.clear();draft.externalModel.clear();
        draft.apiKeyDpapi.clear();draft.apiKeyOrigin.clear();
    }
    applyChatDefaults(draft);
    if(provider==AzureTranslator)draft.externalEndpoint=azureUrl;
    if(provider==GoogleTranslate)draft.externalEndpoint=googleUrl;
    if(provider==DeepL)draft.externalEndpoint=deepLUrl(draft.deepLPro);
    SetDlgItemTextW(window,urlId,provider==Local?localUrl:draft.externalEndpoint.c_str());
    SendDlgItemMessageW(window,modelId,EM_SETLIMITTEXT,provider==AzureTranslator?32:256,0);
    SetDlgItemTextW(window,modelId,provider==AzureTranslator?draft.azureRegion.c_str():
        editableChat(provider)?draft.externalModel.c_str():L"");
    clearInput(GetDlgItem(window,keyId));
    status.clear();
    if(!draft.translationIssue.empty())status=draft.translationIssue;
    else if(saved.provider!=provider && !saved.apiKeyDpapi.empty())
        status=L"서비스를 변경해 저장하면 기존 API 키가 삭제됩니다.";
    else if(provider==DeepL && !draft.apiKeyDpapi.empty() && draft.deepLPro!=saved.deepLPro)
        status=L"요금제를 변경하려면 해당 서버의 API 키를 새로 입력하세요.";
    settingFields=false;
    if(fieldShift(old)!=fieldShift(provider))layout(GetDpiForWindow(window));
    refresh();
}
Config ExternalWindow::collect(bool save){
    Config next=draft;
    require(next.provider!=Unconfigured,"번역 서비스를 선택하세요.");
    next.translationIssue.clear();
    if(next.provider==Local)return next;
    next.externalEndpoint=readInput(GetDlgItem(window,urlId));
    if(next.provider==AzureTranslator){
        next.azureRegion=readInput(GetDlgItem(window,modelId));
        for(auto& ch:next.azureRegion)if(ch>=L'A' && ch<=L'Z')ch=wchar_t(ch-L'A'+L'a');
    }else if(editableChat(next.provider))
        next.externalModel=trim(readInput(GetDlgItem(window,modelId)));
    if(next.provider==PfnPlamo)applyChatDefaults(next);
    auto ep=translationEndpoint(next);
    if(next.provider==OpenAiCompat)require(!next.externalModel.empty(),"모델 이름을 입력하세요.");
    auto input=GetDlgItem(window,keyId);
    int n=GetWindowTextLengthW(input);
    if(n){
        SecretString key{size_t(n)};
        require(GetWindowTextW(input,key.data(),n+1)==n,"API 키를 다시 입력하세요.");
        next.apiKeyDpapi=protectApiKey(key.view(),next.provider,ep.origin);
        next.apiKeyOrigin=ep.origin;
    }else if(!requiresKey(next.provider,ep) && (next.provider!=saved.provider || next.apiKeyOrigin!=ep.origin)){
        // Test and save anonymously without losing the saved key if the user
        // returns to the original address before applying the change.
        next.apiKeyDpapi.clear();
        next.apiKeyOrigin.clear();
    }else if(!next.apiKeyDpapi.empty()){
        require(next.apiKeyOrigin==ep.origin && unprotectApiKey(next.apiKeyDpapi,next.provider,ep.origin).has_value(),
                "저장된 키를 사용할 수 없습니다. 키를 다시 입력하거나 원래 Windows 계정에서 복구하세요.");
    }else if(requiresKey(next.provider,ep))
        require(save && deleted && matchesStoredKey() && ep.origin==saved.apiKeyOrigin,"API 키를 입력하세요.");
    return next;
}
void ExternalWindow::click(int id){
    if(!IsWindowEnabled(window))return;
    if(id==IDCANCEL){close();return;}
    if(testing)return;
    if(id>=localId && id<=pfnId){
        auto provider=providers[id-localId];
        if(provider!=draft.provider)select(provider);
    }else if(id==freeId || id==proId){
        if(draft.provider!=DeepL)return;
        if(draft.deepLPro!=(id==proId)){
            draft.deepLPro=id==proId;
            select(DeepL);
        }
    }else if(id==deleteId){
        if(deleted || !matchesStoredKey())return;
        clearInput(GetDlgItem(window,keyId));deleted=true;
        draft.apiKeyDpapi.clear();draft.apiKeyOrigin.clear();
        status=L"저장하면 API 키가 삭제됩니다.";refresh();
    }else if(id==IDOK){
        auto next=collect(true);
        // Compare the final selection so switching away and back is a no-op.
        if(apply && (!saved.localOverride || !saved.sameTranslation(next)))apply(next);
        close();
    }else if(id==testId){
        auto next=collect(false);
        done=false;
        worker=std::jthread([this,next=std::move(next)](std::stop_token stop){
            auto reply=attempt([&]{
                Apartment apartment;
                Server server(next);
                return server.testConnection([&]{return stop.stop_requested();});
            });
            result=reply?*reply:reply.error().message;
            done=true;
        });
        if(!SetTimer(window,1,60,nullptr)){
            worker.request_stop();worker.join();
            throw std::runtime_error("연결 테스트를 시작할 수 없습니다.");
        }
        testing=true;status=L"연결 확인 중…";refresh();
    }
}
bool ExternalWindow::dispatch(MSG& msg){
    if(!window || !IsWindowEnabled(window) || (msg.hwnd!=window && !IsChild(window,msg.hwnd)))return false;
    if(msg.message==WM_KEYDOWN){
        if(composing(msg.hwnd))return false;
        if(msg.wParam==VK_ESCAPE){close();return true;}
        if(msg.wParam==VK_RETURN){
            auto id=GetDlgCtrlID(msg.hwnd);
            if(msg.hwnd==window || id==urlId || id==modelId || id==keyId)id=IDOK;
            SendMessageW(GetDlgItem(window,id),BM_CLICK,0,0);return true;
        }
    }
    return IsDialogMessageW(window,&msg)!=FALSE;
}
void ExternalWindow::draw(const DRAWITEMSTRUCT& item){
    auto id=int(item.CtlID);
    auto control=std::ranges::find(controls,id,&Control::id);
    if(control==std::end(controls) || !control->label)return;
    Painter p{item.hDC,scale};
    Rect r{0,0,control->box.w,control->box.h};
    bool primary=!(item.itemState&ODS_DISABLED) && (id==IDOK || id==providerId(draft.provider) || id==(draft.deepLPro?proId:freeId));
    p.panel(r,bg,0);p.panel(r,primary?accent:(item.itemState&ODS_SELECTED)?line:sub,8);
    p.text(r,control->label,13,primary?bg:(item.itemState&ODS_DISABLED)?muted:ink,true,primary);
    if(item.itemState&ODS_FOCUS){auto border=item.rcItem;InflateRect(&border,-4,-4);DrawFocusRect(item.hDC,&border);}
}
void ExternalWindow::paint(HDC dc){
    Painter p{dc,scale};
    const auto shift=fieldShift(draft.provider);
    p.panel({0,0,width,height-shift},bg,0);
    p.text({24,12,548,36},L"번역 서비스",21,ink,false,true);
    if(shown(urlId,draft.provider))p.text({24,140,246,28},L"기본 URL",14);
    if(shown(modelId,draft.provider))p.text({24,209-shift,548,27},draft.provider==AzureTranslator?L"리전 (선택 · 예: koreacentral)":
        draft.provider==RemotePlamo?L"모델 이름  ·  비우면 plamo-3-translate":
        draft.provider==PfnPlamo?L"모델 이름  ·  비우면 plamo-3.0-translate-trial":
        draft.provider==OpenAiCompat?L"모델 이름":L"모델 이름  ·  사용 안 함",14);
    Str keyLabel=!deleted && matchesStoredKey()?L"API 키 저장됨 (변경 시 새로 입력)":L"API 키  ·  미설정";
    if(!deleted && !storedKeyValid && !saved.apiKeyDpapi.empty() && draft.provider==saved.provider)
        keyLabel=L"저장된 키 사용 불가 · 다시 입력하거나 원래 Windows 계정에서 복구하세요.";
    else if(draft.provider==AzureTranslator)keyLabel+=L"  ·  Ocp-Apim-Subscription-Key";
    else if(draft.provider==GoogleTranslate)keyLabel+=L"  ·  X-Goog-Api-Key";
    p.text({24,273-shift,548,27},keyLabel,14);
    for(auto& c:controls)if(!c.label && shown(c.id,draft.provider))p.panel(position(c,draft.provider),sub,7);
    p.text({24,344-shift,548,24},draft.provider==Local?L"로컬 서버는 이 PC에서만 사용합니다.":
        L"외부 서비스에 번역할 내용이 전송됩니다. HTTP 연결은 암호화되지 않습니다.",13,muted);
    if(draft.provider==DeepL)
        p.text({24,368,548,24},L":fx 키(신규 Developer 총 100만 자 · 기존 Free 월 50만 자)는 Developer / Free 선택",13,muted);
    else if(editableChat(draft.provider))
        p.text({24,368,548,24},L"스토리 번역에는 최근 대사 문맥과 일치하는 용어도 함께 보냅니다.",13,muted);
    else if(draft.provider==AzureTranslator || draft.provider==GoogleTranslate)
        p.text({24,368-shift,548,24},L"이 PC에서 화자와 원문이 정확히 일치하는 UI 문구에만 용어집을 적용합니다.",13,muted);
    p.text({24,394-shift,548,32},status,14,mint);
}
LRESULT CALLBACK ExternalWindow::proc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    auto self=reinterpret_cast<ExternalWindow*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(!self)return DefWindowProcW(h,msg,wp,lp);
    try{
        if(suppressMenu(msg,wp))return 0;
        switch(msg){
        case WM_COMMAND:
            if(HIWORD(wp)==BN_CLICKED)self->click(LOWORD(wp));
            if(HIWORD(wp)==EN_CHANGE && !self->settingFields){
                if(LOWORD(wp)==urlId){
                    clearInput(GetDlgItem(h,keyId));
                    self->refresh();
                }
                self->status.clear();InvalidateRect(h,nullptr,FALSE);
            }
            return 0;
        case WM_TIMER:
            if(self->testing && self->done){
                KillTimer(h,1);self->testing=false;self->status=self->result;self->refresh();
            }
            return 0;
        case WM_CTLCOLORSTATIC:case WM_CTLCOLOREDIT:{
            auto dc=reinterpret_cast<HDC>(wp);SetTextColor(dc,ink);SetBkColor(dc,sub);
            return reinterpret_cast<LRESULT>(self->field);}
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:{
            ui::Paint paint(h);self->paint(paint.dc);return 0;}
        case WM_DRAWITEM:self->draw(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));return TRUE;
        case WM_DPICHANGED:self->layout(HIWORD(wp),reinterpret_cast<RECT*>(lp));return 0;
        case WM_SETTINGCHANGE:case WM_DISPLAYCHANGE:case WM_EXITSIZEMOVE:case WM_SIZE:
            self->displayEvent(msg,wp,IsIconic(h)!=FALSE,GetDpiForWindow(h));break;
        case WM_CLOSE:self->close();return 0;
        case WM_DESTROY:
            // The owner can destroy us directly without sending WM_CLOSE.
            self->cleanupControls();
            return 0;
        case WM_NCDESTROY:self->window=nullptr;SetWindowLongPtrW(h,GWLP_USERDATA,0);break;
        }
    }catch(...){
        if(ui::handlePaintFailure(h,msg))return msg==WM_DRAWITEM?TRUE:0;
        self->status=errorText();InvalidateRect(h,nullptr,FALSE);
    }
    return DefWindowProcW(h,msg,wp,lp);
}
}
