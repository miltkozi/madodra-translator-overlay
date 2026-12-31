#include "translation.h"

namespace md {
void TranslationGate::failed(const TranslationFailure& error,Clock::time_point now,
                             std::wstring_view batch,std::wstring_view item){
    std::lock_guard guard(lock);
    if(state.suspended())return;
    FailureState next{error.kind,wide(error.what())};
    if(!next.suspended()){
        if(state.blocked(now))return;
        delay=delay==0s || error.kind==FailureKind::Protocol?2s:std::min(delay*2,30s);
        next.retryAt=now+delay;
        if(next.inputSpecific()){
            // Allow one delayed retry. Repeated malformed completions for the
            // same text should not keep incurring charges on a static screen.
            // A health probe has no input batch and must always retry on a timer.
            if(!batch.empty() && (error.kind==FailureKind::Input ||
               (state.kind==FailureKind::Protocol && batch==failedBatch)))
                next.retryAt=Clock::time_point::max();
            failedBatch=batch;
            failedItem=item;
        }
    }
    state=std::move(next);
}
void TranslationGate::succeeded(Clock::time_point now,std::wstring_view item){
    std::lock_guard guard(lock);
    if(state.inputSpecific() && failedItem!=item)return;
    if(!state.blocked(now)){state={};delay=0s;failedBatch.clear();failedItem.clear();}
}
void TranslationGate::observe(std::wstring_view batch,const Blocks* visible){
    std::lock_guard guard(lock);
    // Keep a label's own suppression across unrelated OCR changes.
    if(visible)std::erase_if(labelFailures,[&](const auto& entry){
        return std::ranges::find(*visible,entry.first,&Block::ja)==visible->end();
    });
    else labelFailures.clear();
    if(state.inputSpecific() && failedBatch!=batch){
        state={};delay=0s;failedBatch.clear();failedItem.clear();
    }
}
void TranslationGate::reset(){
    std::lock_guard guard(lock);
    state={};delay=0s;failedBatch.clear();failedItem.clear();
    labelFailures.clear();
}
void TranslationGate::checkLabel(const Str& item)const{
    std::lock_guard guard(lock);
    auto it=labelFailures.find(item);
    if(it!=labelFailures.end() && it->second.blocked(current()))
        throw std::runtime_error(utf(it->second.notice));
}
void TranslationGate::labelFailed(const Str& item,const TranslationFailure& error){
    std::lock_guard guard(lock);
    auto& failure=labelFailures[item];
    bool retry=error.kind==FailureKind::Protocol && failure.kind==FailureKind::None;
    failure={error.kind,wide(error.what()),retry?current()+2s:Clock::time_point::max()};
}
void TranslationGate::labelSucceeded(const Str& item){
    std::lock_guard guard(lock);
    labelFailures.erase(item);
}
Clock::time_point TranslationGate::labelRetry()const{
    std::lock_guard guard(lock);
    auto next=Clock::time_point::max();
    for(auto& entry:labelFailures)next=std::min(next,entry.second.retryAt);
    return next;
}
void TranslationGate::check()const{
    std::lock_guard guard(lock);
    if(state.blocked(current()))throw TranslationFailure(state.kind,utf(state.notice).c_str());
}
}
