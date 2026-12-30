#include "translation.h"
#include "portable/translation_protocol.h"
#include <format>

namespace md {
// WinRT adapters retained for the desktop request inspection tests. Production
// transports use the portable UTF-8 bodies and replies directly.
using enum TranslateProvider;
static Str inspect(TranslateProvider provider,const Str& text,const History& history,bool ui,
                   const GlossaryMatcher* terms=nullptr,const Str& model={}){
    auto task=protocol::snapshot(text,history,ui,terms);
    return utf8ToStr(protocol::translation(provider,{},model,task).body);
}
JsonObject payload(const Str& text,const History& history,bool ui,const GlossaryMatcher* terms){
    return JsonObject::Parse(inspect(Local,text,history,ui,terms));
}
JsonObject openAiPayload(const Str& text,const History& history,bool ui,const Str& model){
    return JsonObject::Parse(inspect(OpenAiCompat,text,history,ui,currentGlossary().get(),model));
}
JsonObject deepLPayload(const Str& text,const History& history,bool ui){
    return JsonObject::Parse(inspect(DeepL,text,history,ui));
}
JsonArray azurePayload(const Str& text){return JsonArray::Parse(inspect(AzureTranslator,text,{},true));}
JsonObject googlePayload(const Str& text){return JsonObject::Parse(inspect(GoogleTranslate,text,{},true));}
Str parseAzure(const Str& data){return protocol::parse(AzureTranslator,strToUtf8(data)).text;}
Str parseGoogle(const JsonObject& json){return protocol::parse(GoogleTranslate,utf(json.Stringify())).text;}
Str parseOpenAi(const JsonObject& json){return protocol::parse(OpenAiCompat,utf(json.Stringify())).text;}
Str parseDeepL(const JsonObject& json){return protocol::parse(DeepL,utf(json.Stringify())).text;}
Str parseResponse(const JsonObject& json){return protocol::parse(Local,utf(json.Stringify())).text;}
std::optional<int> providerSpeed(double value)noexcept{return protocol::speed(value);}
std::optional<int> providerSpeed(const JsonObject& json)noexcept try{
    return protocol::speed(utf(json.Stringify()));
}catch(...){return {};}
Str deepLUsage(const JsonObject& json){
    auto usage=protocol::parseProbe(DeepL,{},{},utf(json.Stringify()));
    return std::format(L"연결 성공 · 사용량 {:.0f} / {:.0f}자",usage.used,usage.limit);
}
}
