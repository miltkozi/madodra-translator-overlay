#include "portable/translation_protocol.h"
#include "portable/protocol_json.h"

namespace md::protocol {
using enum TranslateProvider;
using enum FailureKind;

TranslationTask snapshot(const Str& input,const History& history,bool ui,const GlossaryMatcher* glossary){
    TranslationTask task{strToUtf8(input),!ui,{},{}};
    Str context;
    if(!ui)for(const auto& [source,target]:history){
        task.context.push_back({strToUtf8(source),strToUtf8(target)});
        context+=source+L"\n"+target+L"\n";
    }
    if(glossary)for(const auto& [source,target]:glossary->translationTerms(context+input))
        task.terms.push_back({strToUtf8(source),strToUtf8(target)});
    return task;
}

namespace {
constexpr auto prompt="Translate Japanese from Magia Exedra into natural, accurate Korean. "
    "Preserve line breaks and speaker tone. Output only the Korean translation, "
    "without explanations, notes or quotation marks.";
constexpr auto mime="application/json; charset=utf-8";
std::string chat(TranslateProvider provider,const Str& model,const TranslationTask& task,size_t units,bool testing){
    const bool open=provider==OpenAiCompat,pfn=provider==PfnPlamo;
    auto name=trim(model);
    if(provider==Local || (provider==RemotePlamo && name.empty()))name=plamoModel;
    if(pfn && name.empty())name=pfnPlamoModel;
    if(name.empty())throw TranslationFailure(FailureKind::Endpoint,"모델 이름을 입력하세요.");
    std::string body="{\"model\":"+quote(strToUtf8(name))+",\"temperature\":0,\"messages\":[";
    auto add=[&](std::string_view role,const std::string& value){
        if(body.back()!= '[')body+=',';
        body+="{\"role\":"+quote(role)+",\"content\":"+quote(value)+"}";
    };
    if(open){
        std::string system=prompt;
        if(!task.terms.empty())system+="\nGlossary:";
        for(const auto& [src,dst]:task.terms)system+="\n"+src+" => "+dst;
        add("system",system);
    }
    if(task.dialogue)for(const auto& [src,dst]:task.context){add("user",src);add("assistant",dst);}
    add("user",task.input);
    body+="]";
    if(!pfn)body+=",\"stream\":false";
    if(open){
        body+=",\"max_tokens\":"+std::to_string(std::clamp<size_t>(3*units+32,64,task.dialogue?4096:512));
    }else{
        body+=R"(,"chat_template_kwargs":{"source_lang":"ja","target_lang":"ko")";
        if(!task.terms.empty()){
            body+=",\"glossary\":[";
            for(const auto& [src,dst]:task.terms){
                if(body.back()!='[')body+=',';
                body+="{\"source\":"+quote(src)+",\"target\":"+quote(dst)+"}";
            }
            body+=']';
        }
        body+='}';
        if(pfn){
            if(testing)body+=",\"max_tokens\":32";
        }else{
            body+=R"(,"cache_prompt":true,"stop":["<|plamo:tag|>","<|plamo:bos|>"])";
            if(!task.dialogue)body+=",\"max_tokens\":"+std::to_string(std::clamp<size_t>(3*units+12,24,256));
        }
    }
    return body+'}';
}
Request build(TranslateProvider provider,const Str& route,const Str& model,const TranslationTask& task,bool testing){
    auto text=utf8ToStr(task.input);
    auto units=utf16Length(text);
    require(!trim(std::move(text)).empty(),"Empty translation input");
    std::string body;
    switch(provider){
    case AzureTranslator:
        if(units>50000)throw TranslationFailure(Input,"Azure 번역은 한 번에 50,000자까지 가능합니다.");
        body="[{\"Text\":"+quote(task.input)+"}]";
        break;
    case GoogleTranslate:
        body="{\"q\":["+quote(task.input)+R"(],"source":"ja","target":"ko","format":"text"})";
        if(body.size()>100000)throw TranslationFailure(Input,"Google 번역 요청이 100,000바이트를 초과했습니다.");
        break;
    case DeepL:
        body="{\"text\":["+quote(task.input)+R"(],"source_lang":"JA","target_lang":"KO")";
        if(task.dialogue && !task.context.empty()){
            std::string context;
            for(auto& turn:task.context){
                if(!context.empty())context+='\n';
                context+=turn.source;
            }
            body+=",\"context\":"+quote(context);
        }
        body+='}';
        break;
    case Local:case RemotePlamo:case OpenAiCompat:case PfnPlamo:
        body=chat(provider,model,task,units,testing);
        break;
    default:throw TranslationFailure(FailureKind::Endpoint,"Unknown provider");
    }
    return {route,std::move(body),provider==PfnPlamo?"application/json":mime};
}
Json envelope(std::string_view data){
    require(data.size()<=successLimit,"Oversized response");
    auto json=readJson(data);
    require(!json.has(L"error"),"Provider error");
    return json;
}
Str nonempty(const Json& field){
    auto text=trim(field.string());
    require(!text.empty(),"Missing text");
    return text;
}
std::optional<int> timing(const Json& root){
    return speed(root[L"timings"][L"predicted_per_second"].number());
}
[[noreturn]] void malformed(){
    throw TranslationFailure(Protocol,"번역 응답이 비어 있거나 올바르지 않습니다.");
}
}
Request translation(TranslateProvider provider,const md::Endpoint& ep,const Str& model,const TranslationTask& task){
    return build(provider,ep.chatRoute,model,task,false);
}
Request probe(TranslateProvider provider,const md::Endpoint& ep,const Str& model,bool fallback){
    if(fallback){
        require(provider==RemotePlamo && !ep.modelsRoute.empty(),"Missing fallback");
        return {ep.modelsRoute,{},{}};
    }
    if(provider==AzureTranslator || provider==PfnPlamo)
        return build(provider,ep.testRoute,model,{provider==PfnPlamo?"こんにちは。":"あ",false,{},{}},true);
    return {ep.testRoute,{},{},provider==RemotePlamo};
}
std::optional<int> speed(double value)noexcept{
    if(!std::isfinite(value) || value<0 || value>INT_MAX)return {};
    return static_cast<int>(value);
}
std::optional<int> speed(std::string_view data)noexcept try{
    return timing(envelope(data));
}catch(...){return {};}
Reply parse(TranslateProvider provider,std::string_view data)try{
    auto json=envelope(data);
    switch(provider){
    case AzureTranslator:return {nonempty(json.single()[L"translations"].single()[L"text"]),{}};
    case DeepL:return {nonempty(json[L"translations"].single()[L"text"]),{}};
    case GoogleTranslate:return {nonempty(json[L"data"][L"translations"].single()[L"translatedText"]),{}};
    case OpenAiCompat:case RemotePlamo:case Local:case PfnPlamo:{
        const auto& choice=json[L"choices"].single();
        const auto& reason=choice[L"finish_reason"];
        if(provider==OpenAiCompat){
            if(reason.type!=Json::Missing && !reason.string().empty())require(reason.string()==L"stop","Incomplete");
        }else require(reason.string()==L"stop","Incomplete");
        return {nonempty(choice[L"message"][L"content"]),timing(json)};
    }
    default:malformed();
    }
}catch(const std::runtime_error&){malformed();}

ProbeResult parseProbe(TranslateProvider provider,const md::Endpoint& ep,const Str& model,
                       std::string_view data,bool fallback)try{
    if(provider==Local)return {};
    if(provider==AzureTranslator || provider==PfnPlamo){
        auto reply=parse(provider,data);
        require(std::ranges::any_of(reply.text,[](wchar_t c){return c>=L'가' && c<=L'힣';}),"Expected Korean");
        return {};
    }
    auto json=envelope(data);
    const auto& info=json[L"data"];
    if(provider==DeepL){
        auto count=[](double n){return n>=0 && std::isfinite(n) && std::floor(n)==n;};
        auto used=json[L"character_count"].number(),limit=json[L"character_limit"].number();
        require(count(used) && count(limit),"Invalid usage");
        return {false,used,limit};
    }
    if(provider==OpenAiCompat && ep.openRouter){
        auto& label=info[L"label"];
        require((label.type==Json::String && !trim(label.value).empty()) || info[L"usage"].number()>=0,"Key metadata");
        return {};
    }
    if(provider==RemotePlamo && !fallback){
        bool status=json.has(L"status"),ok=json.has(L"ok");
        require(!json.has(L"data") && (status || ok) && (!status || json[L"status"].string()==L"ok") &&
            (!ok || (json[L"ok"].type==Json::Boolean && json[L"ok"].value==L"true")),"Health");
        return {};
    }
    bool languages=provider==GoogleTranslate;
    auto& entries=languages?info[L"languages"]:info;
    require(!entries.items.empty(),"Empty list");
    ProbeResult result;
    for(auto& item:entries.items){
        auto value=nonempty(item[languages?L"language":L"id"]);
        result.matched|=!languages && value==model;
    }
    return result;
}catch(const std::runtime_error&){malformed();}
bool routerModelMatches(std::string_view data,const Str& model)try{
    auto json=envelope(data);
    return json[L"data"][L"id"].string()==model;
}catch(const std::runtime_error&){malformed();}

namespace {
FailureKind googleReason(const Json& field){
    if(field.type!=Json::String)return None;
    auto& value=field.value;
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
}
FailureKind refine(TranslateProvider provider,const Json& root){
    auto& error=root[L"error"];
    if(provider==GoogleTranslate){
        for(auto field:{L"errors",L"details"})for(auto& item:error[field].items)
            if(auto kind=googleReason(item[L"reason"]);kind!=None)return kind;
        auto kind=googleReason(error[L"message"]);
        return kind!=None?kind:googleReason(error[L"status"]);
    }
    if(provider==AzureTranslator){
        auto code=error[L"code"].number();
        if(code!=std::floor(code))return None;
        if(code>=403001 && code<=403003)return Quota;
        if(code>=429000 && code<=429002)return RateLimit;
        if(code==401000 || code==401001 || code==401015 || code==403000)return Auth;
        return None;
    }
    if(provider==DeepL){
        const auto& message=root[L"message"].value;
        if(message==L"Quota exceeded" || message==L"Quota Exceeded")return Quota;
        if(message==L"Too many requests")return RateLimit;
        if(message==L"Authorization failed")return Auth;
        return None;
    }
    // Only exact structured codes are trusted. Never echo arbitrary server messages.
    for(auto key:{L"code",L"type"}){
        const auto& code=error[key].value;
        if(code==L"insufficient_quota" || code==L"billing_hard_limit_reached")return Quota;
        if(code==L"rate_limit_exceeded")return RateLimit;
        if(code==L"invalid_api_key" || code==L"authentication_error")return Auth;
        if(code==L"model_not_found" || code==L"unsupported_model")return FailureKind::Endpoint;
        if(code==L"context_length_exceeded")return Input;
    }
    const auto& param=error[L"param"].value;
    if(param==L"model" || (provider==PfnPlamo && param==L"chat_template_kwargs"))return FailureKind::Endpoint;
    return None;
}
}
bool usesErrorDetail(TranslateProvider provider,int status)noexcept{
    if(provider==GoogleTranslate || provider==AzureTranslator)return status==400 || status==401 || status==403;
    return (provider==DeepL || provider==PfnPlamo || provider==OpenAiCompat || provider==RemotePlamo) &&
        (status==400 || status==403 || status==429);
}
FailureKind classify(TranslateProvider provider,int status,std::string_view detail){
    if(usesErrorDetail(provider,status) && !detail.empty() && detail.size()<=errorLimit){
        try{
            if(auto kind=refine(provider,readJson(detail));kind!=None)return kind;
        }catch(const std::runtime_error&){/* Retain status when the envelope is malformed. */}
    }
    switch(status){
    case 400:return provider==GoogleTranslate?Auth:Input;
    case 401:case 403:return Auth;
    case 402:case 456:return Quota;
    case 404:return FailureKind::Endpoint;
    case 413:case 422:return Input;
    case 429:return RateLimit;
    case 408:return Transient;
    default:
        if(status>=200 && status<300)return None;
        return status>=500 && status<600?Transient:Protocol;
    }
}
}
