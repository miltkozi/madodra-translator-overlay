#pragma once
#include "endpoint_policy.h"
#include "translation_plan.h"
#include "glossary.h"

namespace md {
struct TextPair { std::string source,target; };
// Owned UTF-8 snapshot. No worker needs access to mutable history or a glossary loader.
struct TranslationTask {
    std::string input;
    bool dialogue{};
    std::vector<TextPair> context,terms;
};
namespace protocol {
inline constexpr size_t successLimit=512*1024,errorLimit=16*1024;
inline constexpr auto plamoModel=L"plamo-3-translate";
struct Request {
    Str route;
    std::string body;
    std::string_view contentType;
    bool fallbackOn404=false;
    std::string_view method()const{return body.empty()?"GET":"POST";}
};
struct Reply {
    Str text;
    std::optional<int> speed;
};
struct ProbeResult {
    bool matched=false;
    double used=0,limit=0;
};
TranslationTask snapshot(const Str& input,const History&,bool ui,const GlossaryMatcher*);
Request translation(TranslateProvider,const Endpoint&,const Str& model,const TranslationTask&);
Request probe(TranslateProvider,const Endpoint&,const Str& model,bool modelsFallback=false);
Reply parse(TranslateProvider,std::string_view);
ProbeResult parseProbe(TranslateProvider,const Endpoint&,const Str& model,std::string_view,bool modelsFallback=false);
bool routerModelMatches(std::string_view,const Str& model);
std::optional<int> speed(double)noexcept;
std::optional<int> speed(std::string_view)noexcept;
bool usesErrorDetail(TranslateProvider,int status)noexcept;
FailureKind classify(TranslateProvider,int status,std::string_view detail={});
}
}
