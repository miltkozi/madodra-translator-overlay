#include "translation.h"
#include "glossary.h"
#include <format>

namespace md {
JsonObject openAiPayload(const Str& text,const History& history,bool ui,const Str& model){
    Str prompt=L"Translate Japanese from Magia Exedra into natural, accurate Korean. "
               L"Preserve line breaks and speaker tone. Output only the Korean translation, "
               L"without explanations, notes or quotation marks.";
    Str context=text;
    if(!ui)for(auto& [src,dst]:history)context+=L"\n"+src+L"\n"+dst;
    auto matched=currentGlossary()->translationTerms(context);
    if(matched.Size())prompt+=L"\nGlossary:";
    for(auto term:matched){
        auto pair=term.GetObject();
        prompt+=L"\n"+str(pair,L"source")+L" => "+str(pair,L"target");
    }
    JsonArray messages;
    auto add=[&](auto role,const Str& content){
        JsonObject item;put(item,L"role",role);put(item,L"content",content);messages.Append(item);
    };
    add(L"system",prompt);
    if(!ui)for(auto& [src,dst]:history){add(L"user",src);add(L"assistant",dst);}
    add(L"user",text);
    JsonObject body;put(body,L"model",model);body.SetNamedValue(L"messages",messages);
    num(body,L"temperature",0);flag(body,L"stream",false);
    num(body,L"max_tokens",double(std::clamp<size_t>(text.size()*3+32,64,ui?512:4096)));
    return body;
}
JsonObject deepLPayload(const Str& text,const History& history,bool ui){
    JsonArray inputs;inputs.Append(JsonValue::CreateStringValue(text));
    JsonObject body;body.SetNamedValue(L"text",inputs);
    put(body,L"source_lang",L"JA");put(body,L"target_lang",L"KO");
    if(!ui && !history.empty()){
        Str context;
        for(auto& turn:history){
            if(!context.empty())context+=L'\n';
            context+=turn.first;
        }
        put(body,L"context",context);
    }
    return body;
}
JsonArray azurePayload(const Str& text){
    JsonObject item;put(item,L"Text",text);
    JsonArray body;body.Append(item);
    return body;
}
JsonObject googlePayload(const Str& text){
    JsonArray inputs;inputs.Append(JsonValue::CreateStringValue(text));
    JsonObject body;body.SetNamedValue(L"q",inputs);
    put(body,L"source",L"ja");put(body,L"target",L"ko");put(body,L"format",L"text");
    return body;
}
void validateTranslationText(std::wstring_view text){
    require(validTranslationText(text),"Invalid translation text");
}
static Str translatedText(const JsonObject& container,const wchar_t* field){
    auto translations=container.GetNamedArray(L"translations");
    require(translations.Size()==1,"Expected one translation");
    auto text=trim(Str(translations.GetObjectAt(0).GetNamedString(field)));
    validateTranslationText(text);
    return text;
}
Str parseAzure(const Str& data)try{
    auto results=JsonArray::Parse(data);
    require(results.Size()==1,"Expected one translation result");
    return translatedText(results.GetObjectAt(0),L"text");
}catch(...){
    throw TranslationFailure(FailureKind::Protocol,"Azure 번역 응답이 비어 있거나 올바르지 않습니다.");
}
Str parseGoogle(const JsonObject& json)try{
    return translatedText(json.GetNamedObject(L"data"),L"translatedText");
}catch(...){
    throw TranslationFailure(FailureKind::Protocol,"Google 번역 응답이 비어 있거나 올바르지 않습니다.");
}
Str parseOpenAi(const JsonObject& json){
    auto choice=json.GetNamedArray(L"choices").GetObjectAt(0);
    auto content=trim(str(choice.GetNamedObject(L"message"),L"content"));
    validateTranslationText(content);
    if(choice.HasKey(L"finish_reason")){
        auto reason=choice.GetNamedString(L"finish_reason");
        require(reason.empty() || reason==L"stop","Translation incomplete");
    }
    return content;
}
Str parseDeepL(const JsonObject& json){
    return translatedText(json,L"text");
}
Str deepLUsage(const JsonObject& json){
    auto used=json.GetNamedNumber(L"character_count",-1),limit=json.GetNamedNumber(L"character_limit",-1);
    auto count=[](double value){return std::isfinite(value) && value>=0 && std::floor(value)==value;};
    require(count(used) && count(limit),"DeepL 사용량 응답을 확인하세요.");
    return std::format(L"연결 성공 · 사용량 {:.0f} / {:.0f}자",used,limit);
}
}
