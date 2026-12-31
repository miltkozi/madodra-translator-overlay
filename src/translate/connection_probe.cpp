#include "translation.h"
#include "portable/translation_protocol.h"
#include <format>

namespace md {
Str translation_detail::ProviderConnection::testConnection(Cancel stop,Clock::time_point limit)try{
    if(endpoint.openRouter || provider==TranslateProvider::AzureTranslator || provider==TranslateProvider::GoogleTranslate ||
       provider==TranslateProvider::PfnPlamo)
        gate.check();
    bool missing=false;
    limit=std::min(limit,Clock::now()+6s);
    auto check=protocol::probe(provider,endpoint,model);
    auto data=request(check,stop,check.fallbackOn404?&missing:nullptr,limit);
    if(missing)data=request(protocol::probe(provider,endpoint,model,true),stop,nullptr,limit);
    auto result=protocol::parseProbe(provider,endpoint,model,data,missing);
    using enum TranslateProvider;
    switch(provider){
    case AzureTranslator:return L"연결 성공 · Azure 번역 확인됨";
    case PfnPlamo:return L"연결 성공 · PFN PLaMo 번역 확인됨";
    case GoogleTranslate:return L"연결 성공 · Google 번역 확인됨";
    case DeepL:return std::format(L"연결 성공 · 사용량 {:.0f} / {:.0f}자",result.used,result.limit);
    case OpenAiCompat:{
        if(!endpoint.openRouter)return result.matched?L"연결 성공 · 모델 확인됨":L"연결 성공 · 모델 목록에서 미확인";
        // The desktop also displays an optional model confirmation after key validation.
        auto route=openRouterModelRoute(model);
        constexpr auto unverified=L"연결 성공 · API 키 확인됨 · 모델 미확인";
        if(route.empty())return unverified;
        auto entry=request({route,{},{}},stop,&missing,limit);
        return !missing && protocol::routerModelMatches(entry,model)?L"연결 성공 · API 키와 모델 확인됨":unverified;
    }
    default:return L"연결 성공";
    }
}catch(const TranslationFailure& error){
    if((endpoint.openRouter || provider==TranslateProvider::AzureTranslator || provider==TranslateProvider::GoogleTranslate ||
        provider==TranslateProvider::PfnPlamo) &&
       error.kind!=FailureKind::Protocol && error.kind!=FailureKind::Input)gate.failed(error);
    throw;
}
bool translation_detail::ProviderConnection::healthy(Cancel stop){
    if(provider!=TranslateProvider::Local && gate.snapshot().blocked(gate.current()))return false;
    if(provider!=TranslateProvider::Local && provider!=TranslateProvider::RemotePlamo)return isConfiguredReady();
    try{testConnection(std::move(stop));return true;}catch(...){return false;}
}

// Each probe owns its session. It never reads the scan worker or posts a
// result into a window that might have gone away while WinHTTP was waiting.
HealthModel ConnectionProbe::testServer(const Config& config,Cancel stop,Clock::time_point deadline){
    Apartment apartment;
    Server client(config);
    if(config.provider==TranslateProvider::Local && config.installed)
        return client.probeModel(config.installed->backend,std::move(stop),deadline);
    client.testConnection(std::move(stop),deadline);
    return {};
}
void ConnectionProbe::start(const Config& config,unsigned generation,unsigned launch,
                            std::function<void()> wake,Clock::time_point limit){
    dispatch(config.provider,generation,launch,std::move(wake),limit,[this,config,check=connect](Cancel stop,Clock::time_point deadline){
        result.identity=check(config,std::move(stop),deadline);
    });
}
void ConnectionProbe::dispatch(TranslateProvider provider,unsigned generation,unsigned launch,
                               std::function<void()> wake,Clock::time_point limit,Check check){
    const bool local=provider==TranslateProvider::Local;
    require((local || provider==TranslateProvider::RemotePlamo) && !running(),"Invalid connection probe");
    result={generation,launch};
    complete=false;
    auto deadline=std::min(limit,Clock::now()+(local?2000ms:2500ms));
    thread=std::jthread([this,check=std::move(check),deadline,wake=std::move(wake)](std::stop_token stop){
        try{
            check([&]{return stop.stop_requested();},deadline);
            result.online=true;
        }catch(const TranslationFailure& error){result.failure=error;}
        catch(...){result.online=false;}
        complete=true;
        if(wake)wake();
    });
}
void ConnectionProbe::cancel(){
    if(thread.joinable()){thread.request_stop();thread.join();}
    complete=false;
}
std::optional<ConnectionProbe::Outcome> ConnectionProbe::take(unsigned generation,unsigned launch){
    if(!complete.exchange(false))return {};
    thread.join();
    if(result.generation!=generation || result.launch!=launch)return {};
    return result;
}
}
