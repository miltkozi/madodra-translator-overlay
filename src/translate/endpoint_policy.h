#pragma once
#include "config.h"
namespace md {
struct Endpoint {
    Str host,origin,displayHost,chatRoute,testRoute,modelsRoute;
    INTERNET_PORT port{};
    bool secure{},privateHost{},openRouter{};
};
inline constexpr auto localUrl=L"http://127.0.0.1:18082";
inline constexpr auto defaultChatUrl=L"https://openrouter.ai/api/v1";
inline constexpr auto defaultChatModel=L"qwen/qwen3-30b-a3b-instruct-2507";
inline constexpr auto azureUrl=L"https://api.cognitive.microsofttranslator.com";
inline constexpr auto googleUrl=L"https://translation.googleapis.com";
void validateAzureRegion(std::wstring_view);
Str openRouterModelRoute(std::wstring_view);
inline bool requiresKey(TranslateProvider provider,const Endpoint& ep){
    using enum TranslateProvider;
    return provider==AzureTranslator || provider==GoogleTranslate || provider==DeepL ||
           (provider==OpenAiCompat && !ep.privateHost);
}
inline constexpr auto deepLUrl(bool pro){return pro?L"https://api.deepl.com":L"https://api-free.deepl.com";}
Endpoint parseEndpoint(TranslateProvider,std::wstring_view);
Endpoint translationEndpoint(const Config&);
}
