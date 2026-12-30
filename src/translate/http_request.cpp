#include "translation.h"
#include "core/http_state.h"
#include "core/log.h"

namespace md {
namespace {
struct ActiveRequest{
    std::atomic<HINTERNET> value;
    void close(){if(auto r=value.exchange(nullptr))WinHttpCloseHandle(r);}
    ~ActiveRequest(){close();}
};
}
void Server::setSecureProtocols(){
    DWORD protocols=WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2|WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if(!WinHttpSetOption(session,WINHTTP_OPTION_SECURE_PROTOCOLS,&protocols,sizeof(protocols))){
        protocols=WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        winrt::check_bool(WinHttpSetOption(session,WINHTTP_OPTION_SECURE_PROTOCOLS,&protocols,sizeof(protocols)));
    }
}
static FailureKind googleError(const JsonObject& error){
    using enum FailureKind;
    auto classify=[](std::wstring_view value){
        if(value==L"rateLimitExceeded" || value==L"userRateLimitExceeded" ||
           value==L"Rate Limit Exceeded" || value==L"User Rate Limit Exceeded" ||
           value==L"RATE_LIMIT_EXCEEDED" || value==L"USER_RATE_LIMIT_EXCEEDED")return RateLimit;
        if(value==L"dailyLimitExceeded" || value==L"quotaExceeded" || value==L"billingNotEnabled" ||
           value==L"Daily Limit Exceeded" || value==L"Quota Exceeded" || value==L"Billing Not Enabled" ||
           value==L"DAILY_LIMIT_EXCEEDED" || value==L"QUOTA_EXCEEDED" || value==L"BILLING_NOT_ENABLED" ||
           value==L"RESOURCE_EXHAUSTED")return Quota;
        if(value==L"keyInvalid" || value==L"API_KEY_INVALID" || value==L"forbidden" ||
           value==L"accessNotConfigured" || value==L"badRequest" || value==L"SERVICE_DISABLED")return Auth;
        return None;
    };
    for(auto field:{L"errors",L"details"}){
        for(auto item:error.GetNamedArray(field,JsonArray{})){
            if(item.ValueType()!=JsonValueType::Object)continue;
            auto kind=classify(str(item.GetObject(),L"reason"));
            if(kind!=None)return kind;
        }
    }
    auto kind=classify(str(error,L"message"));
    return kind!=None?kind:classify(str(error,L"status"));
}
static FailureKind cloudError(TranslateProvider provider,std::string_view data)try{
    using enum FailureKind;
    if(data.empty() || data.contains('\0'))return None;
    auto error=JsonObject::Parse(decodeUtf8(data)).GetNamedObject(L"error");
    if(provider==TranslateProvider::GoogleTranslate)return googleError(error);
    auto code=error.GetNamedNumber(L"code");
    if(code!=std::floor(code))return None;
    if(code>=403001 && code<=403003)return Quota;
    if(code>=429000 && code<=429002)return RateLimit;
    if(code==401000 || code==401001 || code==401015 || code==403000)return Auth;
    return None;
}catch(...){return FailureKind::None;}
static TranslationFailure httpError(TranslateProvider provider,DWORD code,bool openRouter,std::string_view data){
    using enum FailureKind;
    if(openRouter && code==402)return {Quota,"OpenRouter 크레딧이 부족합니다. 잔액을 확인하세요."};
    if(provider==TranslateProvider::PfnPlamo && code==400)
        return {Input,"PFN PLaMo 번역 모델과 입력 내용을 확인하세요."};
    if((provider==TranslateProvider::AzureTranslator || provider==TranslateProvider::GoogleTranslate) &&
       (code==400 || code==401 || code==403)){
        auto kind=cloudError(provider,data);
        if(kind==RateLimit)return {RateLimit,"분당 요청 한도 초과"};
        if(provider==TranslateProvider::GoogleTranslate){
            if(kind==Quota)return {Quota,"Google 번역 할당량 또는 결제 설정을 확인하세요."};
            return {Auth,"인증 실패 또는 API 설정 오류: API 키·Translation API 활성화를 확인하세요"};
        }
        if(kind==Quota)return {Quota,"Azure 번역 한도 초과 · 할당량을 확인하세요."};
        if(code==400 && kind!=Auth)return {Input,"Azure에서 번역할 수 없는 입력입니다."};
        return {Auth,"인증 실패: API 키·리전을 확인하세요"};
    }
    switch(code){
    case 401:case 403:return {Auth,"인증 실패: API 키를 확인하세요"};
    case 404:return {Endpoint,"엔드포인트 또는 모델 경로를 확인하세요"};
    case 429:return {RateLimit,"요청 한도 초과"};
    case 456:return {Quota,"DeepL 번역 한도 초과"};
    default:return {Transient,code>=500 && code<600?"외부 서버 오류":"서버 요청 실패"};
    }
}
std::string Server::request(const Str& route,std::string_view body,const Cancel& stop,bool* missing,Clock::time_point until){
    if(!isConfiguredReady())throw std::runtime_error(utf(configurationError));
    const bool external=provider!=TranslateProvider::Local;
    const size_t limit=external?512*1024:4*1024*1024;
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
        auto r=WinHttpOpenRequest(connection,body.empty()?L"GET":L"POST",route.c_str(),nullptr,nullptr,nullptr,endpoint.secure?WINHTTP_FLAG_SECURE:0);
        if(!r)winrt::throw_last_error();
        ActiveRequest owner{r};
        auto pending=std::make_unique<HttpState>();
        auto state=pending.get();
        winrt::check_bool(bool(state->event));
        state->post=body;
        DWORD policy=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        winrt::check_bool(WinHttpSetOption(r,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof(policy)));
        winrt::check_bool(external?WinHttpSetTimeouts(r,3000,5000,5000,15000):WinHttpSetTimeouts(r,500,500,1000,10000));
        DWORD disabled=WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION;
        winrt::check_bool(WinHttpSetOption(r,WINHTTP_OPTION_DISABLE_FEATURE,&disabled,sizeof(disabled)));
        auto context=reinterpret_cast<DWORD_PTR>(state);
        winrt::check_bool(WinHttpSetOption(r,WINHTTP_OPTION_CONTEXT_VALUE,&context,sizeof(context)));
        constexpr DWORD flags=WINHTTP_CALLBACK_FLAG_HANDLES|WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE|
            WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE|WINHTTP_CALLBACK_FLAG_READ_COMPLETE|WINHTTP_CALLBACK_FLAG_REQUEST_ERROR;
        if(WinHttpSetStatusCallback(r,HttpState::callback,flags,0)==WINHTTP_INVALID_STATUS_CALLBACK)winrt::throw_last_error();
        pending.release();
        auto wait=[&](DWORD stage){
            state->wait(stage,stop,deadline);
            if(Clock::now()>=deadline)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_WINHTTP_TIMEOUT));
        };
        if(!body.empty()){
            auto type=provider==TranslateProvider::PfnPlamo?L"Content-Type: application/json\r\n":
                                                          L"Content-Type: application/json; charset=utf-8\r\n";
            winrt::check_bool(WinHttpAddRequestHeaders(r,type,DWORD(-1),WINHTTP_ADDREQ_FLAG_ADD));
        }
        auto auth=headers();
        require(!stop(),"Request cancelled");
        if(Clock::now()>=deadline)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_WINHTTP_TIMEOUT));
        if(external && !body.empty())gate.check();
        auto sent=WinHttpSendRequest(r,auth.view().empty()?nullptr:auth.data(),DWORD(auth.view().size()),
            body.empty()?nullptr:state->post.data(),DWORD(body.size()),DWORD(body.size()),context);
        auth.clear();
        winrt::check_bool(sent);
        wait(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE);
        winrt::check_bool(WinHttpReceiveResponse(r,nullptr));
        wait(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE);
        DWORD code=0,n=sizeof(code);
        winrt::check_bool(WinHttpQueryHeaders(r,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&code,&n,nullptr));
        std::string data;
        auto readBounded=[&](size_t cap){
            for(;;){
                auto size=std::min(state->buffer.size(),cap-data.size()+1);
                winrt::check_bool(WinHttpReadData(r,state->buffer.data(),DWORD(size),nullptr));
                wait(WINHTTP_CALLBACK_STATUS_READ_COMPLETE);
                DWORD got=state->count;
                if(!got)return true;
                if(got>cap-data.size())return false;
                data.append(state->buffer.data(),got);
            }
        };
        if(code!=200){
            if(missing && code==404){*missing=true;return {};}
            if(external || !body.empty())diag::warn(L"http",L"{} {} {} HTTP={} {:.0f}ms",
                providerKey(provider),endpoint.origin,operation,code,ms(start));
            if(!external)throw std::runtime_error("서버 요청 실패");
            if((provider==TranslateProvider::AzureTranslator || provider==TranslateProvider::GoogleTranslate) &&
               (code==400 || code==401 || code==403)){
                // Only classify complete, small error envelopes. Never log their contents.
                try{if(!readBounded(16*1024))data.clear();}
                catch(const winrt::hresult_error&){data.clear();}
            }
            throw httpError(provider,code,endpoint.openRouter,data);
        }
        if(!readBounded(limit)){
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
