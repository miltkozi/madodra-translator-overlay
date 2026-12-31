#include "translation.h"
#include "portable/translation_protocol.h"
#include "core/winhttp_util.h"
#include "core/log.h"

namespace md::translation_detail {
void HttpTransport::disconnect(){
    if(connection)WinHttpCloseHandle(std::exchange(connection,nullptr));
    if(session)WinHttpCloseHandle(std::exchange(session,nullptr));
}
SecretString HttpTransport::headers()const{
    if(encryptedKey.empty())return SecretString{};
    auto key=unprotectApiKey(encryptedKey,provider,endpoint.origin);
    if(!key)throw std::runtime_error(utf(key.error().message));
    return authorization(provider,key->view(),azureRegion);
}
void HttpTransport::connect(){
    session=WinHttpOpen(L"MadodraOverlay/1.0",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,WINHTTP_FLAG_ASYNC);
    require(session!=nullptr,"WinHTTP 초기화 실패");
    if(endpoint.secure)http::secureProtocols(session);
    connection=WinHttpConnect(session,endpoint.host.c_str(),endpoint.port,0);
    require(connection!=nullptr,"서버 연결 초기화 실패");
}

static TranslationFailure httpError(TranslateProvider provider,int code,bool openRouter,std::string_view data){
    auto kind=protocol::classify(provider,code,data);
    switch(kind){
    case FailureKind::Auth:
        if(provider==TranslateProvider::GoogleTranslate)
            return {kind,"인증 실패 또는 API 설정 오류: API 키·Translation API 활성화를 확인하세요"};
        if(provider==TranslateProvider::AzureTranslator)return {kind,"인증 실패: API 키·리전을 확인하세요"};
        return {kind,"인증 실패: API 키를 확인하세요"};
    case FailureKind::Quota:
        if(openRouter && code==402)return {kind,"OpenRouter 크레딧이 부족합니다. 잔액을 확인하세요."};
        if(code==456)return {kind,"DeepL 번역 한도 초과"};
        return {kind,"번역 할당량 또는 결제 설정을 확인하세요."};
    case FailureKind::RateLimit:return {kind,"요청 한도 초과"};
    case FailureKind::Endpoint:return {kind,"엔드포인트 또는 모델 경로를 확인하세요"};
    case FailureKind::Input:return {kind,"번역할 수 없는 입력입니다."};
    default:return {kind,code>=500 && code<600?"외부 서버 오류":"서버 요청 실패"};
    }
}
std::string HttpTransport::send(const TranslationGate& gate,const protocol::Request& spec,
                                const Cancel& stop,bool* missing,Clock::time_point until,bool managedFast){
    const auto& route=spec.route;
    const auto& body=spec.body;
    if(!connection)throw std::runtime_error(utf(configurationError));
    const bool external=provider!=TranslateProvider::Local;
    auto start=Clock::now();
    auto deadline=std::min(until,start+(external?(body.empty()?6s:18s):(body.empty()?2s:12s)));
    // Never include a user-supplied path prefix in diagnostics.
    const auto operation=provider==TranslateProvider::AzureTranslator?L"/translate":
        provider==TranslateProvider::GoogleTranslate?(body.empty()?L"/language/translate/v2/languages":L"/language/translate/v2"):
        provider==TranslateProvider::DeepL?(body.empty()?L"/v2/usage":L"/v2/translate"):
        !body.empty()?L"/chat/completions":endpoint.openRouter?(route==endpoint.testRoute?L"/key":L"/model"):
        route==endpoint.modelsRoute?L"/models":L"/health";
    try{
        require(!stop(),"Request cancelled");
        auto r=WinHttpOpenRequest(connection,wide(spec.method()).c_str(),route.c_str(),nullptr,nullptr,nullptr,endpoint.secure?WINHTTP_FLAG_SECURE:0);
        if(!r)winrt::throw_last_error();
        http::Handle owner{r};
        auto pending=std::make_unique<HttpState>();
        auto state=pending.get();
        winrt::check_bool(bool(state->event));
        state->post=body;
        DWORD policy=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        winrt::check_bool(WinHttpSetOption(r,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof(policy)));
        winrt::check_bool(external?WinHttpSetTimeouts(r,3000,5000,5000,15000):WinHttpSetTimeouts(r,500,500,1000,10000));
        DWORD disabled=WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION;
        winrt::check_bool(WinHttpSetOption(r,WINHTTP_OPTION_DISABLE_FEATURE,&disabled,sizeof(disabled)));
        auto context=HttpState::attach(r,std::move(pending));
        auto wait=[&](HttpState& pendingState,DWORD stage){
            pendingState.wait(stage,stop,deadline);
            if(Clock::now()>=deadline)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_WINHTTP_TIMEOUT));
        };
        if(!body.empty()){
            auto type=L"Content-Type: "+wide(spec.contentType)+L"\r\n";
            winrt::check_bool(WinHttpAddRequestHeaders(r,type.c_str(),DWORD(-1),WINHTTP_ADDREQ_FLAG_ADD));
        }
        // Leave room for transport and response parsing inside the local
        // 10s receive / 12s overall deadline.
        if(managedFast)winrt::check_bool(WinHttpAddRequestHeaders(r,L"X-Madodra-Budget-Ms: 8000\r\n",
                                                                   DWORD(-1),WINHTTP_ADDREQ_FLAG_ADD));
        auto auth=headers();
        require(!stop(),"Request cancelled");
        if(Clock::now()>=deadline)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_WINHTTP_TIMEOUT));
        if(external && !body.empty())gate.check();
        auto sent=WinHttpSendRequest(r,auth.view().empty()?nullptr:auth.data(),DWORD(auth.view().size()),
            body.empty()?nullptr:state->post.data(),DWORD(body.size()),DWORD(body.size()),context);
        auth.clear();
        winrt::check_bool(sent);
        wait(*state,WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE);
        winrt::check_bool(WinHttpReceiveResponse(r,nullptr));
        wait(*state,WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE);
        auto code=http::status(r);
        std::string data;
        auto readBounded=[&](size_t cap){
            for(;;){
                auto chunk=state->read(r,wait,cap-data.size()+1);
                if(chunk.empty())return true;
                if(chunk.size()>cap-data.size())return false;
                data.append(state->buffer.data(),chunk.size());
            }
        };
        if(code<200 || code>=300){
            if(missing && code==404){*missing=true;return {};}
            if(external || !body.empty())diag::warn(L"http",L"{} {} {} HTTP={} {:.0f}ms",
                providerKey(provider),endpoint.origin,operation,code,ms(start));
            if(!external)throw std::runtime_error("서버 요청 실패");
            if(protocol::usesErrorDetail(provider,int(code))){
                // Only classify complete, small error envelopes. Never log their contents.
                try{if(!readBounded(protocol::errorLimit))data.clear();}
                catch(const winrt::hresult_error&){data.clear();}
            }
            auto error=httpError(provider,int(code),endpoint.openRouter,data);
            if(provider==TranslateProvider::RemotePlamo && body.empty() && error.kind==FailureKind::Input)
                throw TranslationFailure(FailureKind::Transient,"서버 상태 확인 실패");
            throw error;
        }
        if(!readBounded(protocol::successLimit)){
            constexpr auto oversized="서버 응답 크기 제한 초과";
            if(external)throw TranslationFailure(FailureKind::Protocol,oversized);
            throw std::runtime_error(oversized);
        }
        if(external && (!body.empty() || provider!=TranslateProvider::RemotePlamo))
            diag::info(L"http",L"{} {} {} HTTP={} {:.0f}ms",providerKey(provider),endpoint.origin,operation,code,ms(start));
        return data;
    }catch(const winrt::hresult_error& e){
        if(external || !body.empty())diag::warn(L"http",L"{} {} {} WinHTTP={} {:.0f}ms",
            providerKey(provider),endpoint.origin,operation,HRESULT_CODE(e.code().value),ms(start));
        if(external)throw TranslationFailure(FailureKind::Transient,"서버 연결 실패 · 주소와 네트워크를 확인하세요.");
        throw std::runtime_error("서버 연결 실패 · 주소와 네트워크를 확인하세요.");
    }
}
}
