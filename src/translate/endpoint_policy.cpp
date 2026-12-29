#include "endpoint_policy.h"
#include <ws2tcpip.h>

namespace md {
std::wstring_view providerKey(TranslateProvider provider){
    using enum TranslateProvider;
    switch(provider){
    case Local:return L"local";
    case OpenAiCompat:return L"openai_compat";
    case DeepL:return L"deepl";
    case AzureTranslator:return L"azure_translator";
    case GoogleTranslate:return L"google_translate";
    case RemotePlamo:return L"remote_plamo";
    case Unconfigured:break;
    }
    throw std::runtime_error("Unknown translation provider");
}
void validateAzureRegion(std::wstring_view region){
    require(region.size()<=32 && region.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789-")==region.npos,
            "리전은 영문 소문자, 숫자, 하이픈으로 32자 이내로 입력하세요.");
}
void validateEndpoint(const Str& s){
    require(s==localUrl,"Only http://127.0.0.1:18082 is allowed");
}
bool managedEndpoint(const Config& cfg){
    return cfg.translationIssue.empty() && cfg.provider==TranslateProvider::Local && cfg.host==localUrl && cfg.managedPort==18082;
}
namespace {
constexpr auto invalid="서버 주소를 확인하세요.";
bool privateOrLoopback(Str& host){
    if(host==L"localhost")return true;
    if(host.starts_with(L'[')){
        IN6_ADDR a{};
        require(host.back()==L']' && InetPtonW(AF_INET6,host.substr(1,host.size()-2).c_str(),&a)==1,invalid);
        wchar_t literal[INET6_ADDRSTRLEN]{};
        require(InetNtopW(AF_INET6,&a,literal,std::size(literal))!=nullptr,invalid);
        host=L"["+Str(literal)+L"]";
        return IN6_IS_ADDR_LOOPBACK(&a) || (a.u.Byte[0]&0xfe)==0xfc || IN6_IS_ADDR_LINKLOCAL(&a);
    }
    if(host.find_first_not_of(L"0123456789.")==Str::npos){
        IN_ADDR a{};
        require(InetPtonW(AF_INET,host.c_str(),&a)==1,invalid);
        auto b=a.S_un.S_un_b;
        return host==L"127.0.0.1" || b.s_b1==10 || (b.s_b1==172 && b.s_b2>=16 && b.s_b2<32) ||
               (b.s_b1==192 && b.s_b2==168) || (b.s_b1==100 && b.s_b2>=64 && b.s_b2<128);
    }
    require(!host.empty() && host.size()<=253 && host.back()!=L'.',invalid);
    std::wstring_view suffix=host;
    while(!suffix.empty()){
        auto dot=suffix.find(L'.');
        auto label=suffix.substr(0,dot);
        require(!label.empty() && label.size()<=63 && label.front()!=L'-' && label.back()!=L'-' &&
                label.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789-")==label.npos,invalid);
        if(dot==suffix.npos)break;
        suffix.remove_prefix(dot+1);
    }
    return false;
}
}
Endpoint parseEndpoint(TranslateProvider provider,std::wstring_view url){
    using enum TranslateProvider;
    require(provider!=Unconfigured,invalid);
    if(provider==Local)validateEndpoint(Str(url));
    require(!url.empty() && url.size()<=2048 && url.find_first_of(L"\\@?#%")==url.npos &&
            std::ranges::all_of(url,[](wchar_t c){return c>32 && c<127;}),invalid);
    URL_COMPONENTS parts{sizeof(URL_COMPONENTS)};
    parts.dwSchemeLength=parts.dwHostNameLength=parts.dwUrlPathLength=DWORD(-1);
    require(WinHttpCrackUrl(url.data(),DWORD(url.size()),0,&parts) &&
            (parts.nScheme==INTERNET_SCHEME_HTTP || parts.nScheme==INTERNET_SCHEME_HTTPS),invalid);
    Endpoint e;
    e.secure=parts.nScheme==INTERNET_SCHEME_HTTPS;
    e.port=parts.nPort;
    auto scheme=e.secure?L"https://":L"http://";
    auto start=url.find(L"://");
    require(start==parts.dwSchemeLength && start!=url.npos && e.port,invalid);
    auto rest=url.substr(start+3);
    auto slash=rest.find(L'/');
    auto authority=rest.substr(0,slash);
    auto colon=authority.find(L':',authority.starts_with(L'[')?authority.find(L']'):0);
    if(colon!=authority.npos){
        auto port=authority.substr(colon+1);
        require(!port.empty() && port.size()<=5 && port.find_first_not_of(L"0123456789")==port.npos &&
                std::stoul(Str(port))==e.port,invalid);
    }
    e.host=authority.substr(0,colon);
    require(!e.host.empty() && parts.dwHostNameLength,invalid);
    Str parsed(parts.lpszHostName,parts.dwHostNameLength);
    require(parsed==e.host || (e.host.starts_with(L'[') && e.host==L"["+parsed+L"]"),invalid);
    std::ranges::transform(e.host,e.host.begin(),[](wchar_t c){return wchar_t(towlower(c));});
    e.privateHost=privateOrLoopback(e.host);
    require(e.secure || e.privateHost,"공용 서버에는 HTTPS 주소가 필요합니다.");
    auto port=L":"+std::to_wstring(e.port);
    e.origin=scheme+e.host+port;
    e.displayHost=e.host;
    if(e.port!=(e.secure?443:80))e.displayHost+=port;
    Str base=slash==rest.npos?Str{}:Str(rest.substr(slash));
    require(base.find_first_not_of(L"/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~")==Str::npos &&
            !base.contains(L"//") && !(base+L"/").contains(L"/../") && !(base+L"/").contains(L"/./"),invalid);
    if(provider==AzureTranslator || provider==GoogleTranslate){
        const bool azure=provider==AzureTranslator;
        require(e.secure && e.port==443 && base.empty() &&
                L"https://"+e.host==(azure?azureUrl:googleUrl),invalid);
        if(azure)e.chatRoute=e.testRoute=L"/translate?api-version=3.0&from=ja&to=ko";
        else{
            e.chatRoute=L"/language/translate/v2";
            e.testRoute=L"/language/translate/v2/languages?target=ko";
        }
        return e;
    }
    if(provider==DeepL){
        require(e.secure && e.port==443 && base.empty() &&
                (e.host==L"api-free.deepl.com" || e.host==L"api.deepl.com"),"DeepL 공식 HTTPS 주소만 사용할 수 있습니다.");
        e.chatRoute=L"/v2/translate";e.testRoute=L"/v2/usage";
        return e;
    }
    if(base.ends_with(L'/'))base.pop_back();
    Str api=base;
    if(provider==OpenAiCompat){
        constexpr std::wstring_view suffix=L"/chat/completions";
        if(api.ends_with(suffix))api.resize(api.size()-suffix.size());
        else if(!api.ends_with(L"/v1") && !api.ends_with(L"/openai"))api+=L"/v1";
    }else{
        if(base.ends_with(L"/v1"))base.resize(base.size()-3);
        api=base+L"/v1";
        e.testRoute=base+L"/health";
    }
    e.chatRoute=api+L"/chat/completions";
    e.modelsRoute=api+L"/models";
    if(provider==OpenAiCompat){
        e.openRouter=e.origin==L"https://openrouter.ai:443" && api==L"/api/v1";
        e.testRoute=e.openRouter?L"/api/v1/key":e.modelsRoute;
    }
    return e;
}
Str openRouterModelRoute(std::wstring_view model){
    // Only two unambiguous path segments. Aliases with routing suffixes can
    // still be used for chat without copying them into a URL.
    auto valid=[](std::wstring_view part){
        return !part.empty() && part!=L"." && part!=L".." &&
            part.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.")==part.npos;
    };
    auto split=model.find(L'/');
    if(model.size()>256 || split==model.npos || !valid(model.substr(0,split)) || !valid(model.substr(split+1)))return {};
    return L"/api/v1/model/"+Str(model);
}
Endpoint translationEndpoint(const Config& cfg){
    if(!cfg.translationIssue.empty())throw std::runtime_error(utf(cfg.translationIssue));
    if(cfg.provider==TranslateProvider::AzureTranslator){
        validateAzureRegion(cfg.azureRegion);
        if(cfg.externalEndpoint.empty())return parseEndpoint(cfg.provider,azureUrl);
    }
    if(cfg.provider==TranslateProvider::GoogleTranslate && cfg.externalEndpoint.empty())
        return parseEndpoint(cfg.provider,googleUrl);
    if(cfg.provider==TranslateProvider::Local)return parseEndpoint(cfg.provider,cfg.host);
    if(cfg.provider!=TranslateProvider::DeepL)return parseEndpoint(cfg.provider,cfg.externalEndpoint);
    auto expected=parseEndpoint(cfg.provider,deepLUrl(cfg.deepLPro));
    if(!cfg.externalEndpoint.empty())
        require(parseEndpoint(cfg.provider,cfg.externalEndpoint).origin==expected.origin,"DeepL 요금제와 주소를 확인하세요.");
    return expected;
}
}
