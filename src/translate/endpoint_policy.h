#pragma once
#include "config.h"
namespace md {
struct Endpoint {
    Str host,origin,displayHost,chatRoute,testRoute,modelsRoute;
    uint16_t port{};
    bool secure{},privateHost{},openRouter{};
};
inline constexpr auto localUrl=L"http://127.0.0.1:18082";
inline constexpr auto defaultChatUrl=L"https://openrouter.ai/api/v1";
inline constexpr auto defaultChatModel=L"qwen/qwen3-30b-a3b-instruct-2507";
inline constexpr auto pfnPlamoUrl=L"https://api.platform.preferredai.jp/v1/chat/completions";
inline constexpr auto pfnPlamoModel=L"plamo-3.0-translate-trial";
inline bool editableChat(TranslateProvider provider){
    using enum TranslateProvider;
    return provider==OpenAiCompat || provider==RemotePlamo || provider==PfnPlamo;
}
#ifdef _WIN32
inline void applyChatDefaults(Config& cfg){
    using enum TranslateProvider;
    if(cfg.provider!=OpenAiCompat && cfg.provider!=PfnPlamo)return;
    if(cfg.externalEndpoint.empty())cfg.externalEndpoint=cfg.provider==PfnPlamo?pfnPlamoUrl:defaultChatUrl;
    if(cfg.externalModel.empty())cfg.externalModel=cfg.provider==PfnPlamo?pfnPlamoModel:defaultChatModel;
}
#endif
inline constexpr auto azureUrl=L"https://api.cognitive.microsofttranslator.com";
inline constexpr auto googleUrl=L"https://translation.googleapis.com";
void validateAzureRegion(std::wstring_view);
Str openRouterModelRoute(std::wstring_view);
inline bool requiresKey(TranslateProvider provider,const Endpoint& ep){
    using enum TranslateProvider;
    return provider==AzureTranslator || provider==GoogleTranslate || provider==DeepL || provider==PfnPlamo ||
           (provider==OpenAiCompat && !ep.privateHost);
}
inline constexpr auto deepLUrl(bool pro){return pro?L"https://api.deepl.com":L"https://api-free.deepl.com";}
Endpoint parseEndpoint(TranslateProvider,std::wstring_view);
#ifdef _WIN32
Endpoint translationEndpoint(const Config&);
#endif
}
