#include "cache.h"

namespace md {
Str Cache::get(const Str& k){
    std::lock_guard lock(mutex);
    auto it=index.find(k);if(it==index.end())return {};
    rows.splice(rows.end(),rows,it->second);
    return it->second->second;
}
void Cache::set(const Str& k,const Str& v){
    // Both persisted rows and fresh translations enter the cache through set().
    const size_t units=byteCap/sizeof(wchar_t);
    if(!cap || units<3 || k.size()>(units-3)/2 || v.size()>units-3-2*k.size())return;
    const auto incoming=charge(k,v);
    if(!validTranslationText(k) || !validTranslationText(v) || trim(v).empty())return;
    std::lock_guard lock(mutex);
    if(auto it=index.find(k);it!=index.end()){
        // Release a large old allocation even on a much smaller replacement.
        Str replacement(v);
        usedBytes-=charge(k,it->second->second);
        it->second->second.swap(replacement);
        rows.splice(rows.end(),rows,it->second);
    }else{
        rows.emplace_back(k,v);
        try{ index.emplace(k,std::prev(rows.end())); }
        catch(...){ rows.pop_back();throw; }
    }
    while(rows.size()>cap || usedBytes>byteCap-incoming){
        auto& [oldKey,oldValue]=rows.front();
        usedBytes-=charge(oldKey,oldValue);
        index.erase(oldKey);
        rows.pop_front();
    }
    usedBytes+=incoming;
    if(!dirty)since=Clock::now();
    dirty=true;
}
void Cache::clear(){
    require(writable,"캐시를 안전하게 읽지 못해 삭제할 수 없습니다.");
    {std::lock_guard guard(mutex);discardRows();dirty=true;resetRetry();}
    flush(true);
}
bool Cache::takeFailureWarning(){
    std::lock_guard lock(mutex);
    if(warnedFailure || nextRetry==Clock::time_point{})return false;
    warnedFailure=true;
    return true;
}
void Cache::flush(bool force,Clock::time_point now){
    std::lock_guard lock(mutex);
    if(!writable || !dirty || (!force && (now<nextRetry || now-since<1200ms)))return;
    try{
        if(persist)persist(rows);
    }catch(...){
        // Even a slow failed write must leave a full interval before the next attempt.
        nextRetry=std::max(now,Clock::now())+retryDelay;
        retryDelay=std::min(60s,retryDelay*2);
        throw;
    }
    dirty=false;
    resetRetry();
}
}
