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
void TranslationGate::observe(std::wstring_view batch){
    std::lock_guard guard(lock);
    if(state.inputSpecific() && failedBatch!=batch){
        state={};delay=0s;failedBatch.clear();failedItem.clear();
    }
}
void TranslationGate::reset(){
    std::lock_guard guard(lock);
    state={};delay=0s;failedBatch.clear();failedItem.clear();
}
void TranslationGate::check()const{
    std::lock_guard guard(lock);
    if(state.blocked(current()))throw TranslationFailure(state.kind,utf(state.notice).c_str());
}
}
