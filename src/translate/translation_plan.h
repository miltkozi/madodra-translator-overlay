#pragma once
#include "block.h"
#include "cache.h"
#include <deque>

namespace md {
using History=std::deque<std::pair<Str,Str>>;
using PendingWrites=std::vector<std::pair<Str,Str>>;
using ValidationCallback=std::function<void(bool,std::wstring_view)>;
Str stripSpeaker(Str,std::wstring_view prefix,std::wstring_view body,std::wstring_view translatedName={});
enum class FailureKind { None, Auth, Quota, Endpoint, RateLimit, Transient, Protocol, Input };
struct TranslationFailure:std::runtime_error {
    FailureKind kind;
    TranslationFailure(FailureKind type,const char* text):std::runtime_error(text),kind(type){}
};

struct StoryItem { Str prefix,input,key,result;bool fresh=false; };
struct StoryPlan {
    std::vector<StoryItem> items;
    std::vector<size_t> pending;
    bool prepare(Blocks&,Cache&,const TranslationKeys&,const Cancel&);
    History resolved(const Blocks&,const History&,int,const ValidationCallback& callback={});
    void commit(Blocks&,Cache&,PendingWrites* staged=nullptr);
};
struct LabelTask {Str text;std::vector<size_t> destinations;};
std::vector<LabelTask> planLabels(Blocks&,Cache&,const TranslationKeys&,Blocks& visible);
}
