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
#ifdef _WIN32
    if(closing)return;
#endif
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
#ifdef _WIN32
    // The first mutation after a snapshot starts a new debounce interval
    // even when serialization of the preceding generation is still running.
    if(!writes.empty() && writes.back()->generation==generation)since=Clock::now();
    ++generation;
#endif
    dirty=true;
}
void Cache::clear(){
    require(writable,"캐시를 안전하게 읽지 못해 삭제할 수 없습니다.");
    std::unique_lock guard(mutex);
#ifdef _WIN32
    require(!closing,"Cache is shutting down");
    ++generation;
    ++cleared;
    backgroundFailure={};
#endif
    discardRows();dirty=true;resetRetry();
#ifdef _WIN32
    enqueue(guard,Clock::now(),false);
#else
    dirty=false;
#endif
}
bool Cache::takeFailureWarning(){
    std::lock_guard lock(mutex);
    if(warnedFailure || nextRetry==Clock::time_point{})return false;
    warnedFailure=true;
    return true;
}
#ifdef _WIN32
void Cache::recordFailure(Clock::time_point requested) noexcept {
    nextRetry=std::max(requested,Clock::now())+retryDelay;
    retryDelay=std::min(60s,retryDelay*2);
}
void Cache::writeLoop(std::stop_token stop){
    std::unique_lock lock(mutex);
    for(;;){
        changed.wait(lock,[&]{return !writes.empty() || stop.stop_requested();});
        if(writes.empty())return;
        auto work=writes.front();
        lock.unlock();
        try{persist(work->records);}
        catch(...){work->failure=std::current_exception();}
        work->records.clear();
        lock.lock();
        // A queued clear owns its own retry state. All replacements, including
        // the empty snapshot, run in queue order on this one thread.
        if(work->cleared==cleared){
            if(work->failure){
                recordFailure(work->requested);
                if(work->asynchronous)backgroundFailure=work->failure;
            }else{
                if(work->generation==generation)dirty=false;
                resetRetry();
                backgroundFailure={};
            }
        }
        writes.pop_front();
        work->done=true;
        changed.notify_all();
    }
}
void Cache::enqueue(std::unique_lock<std::mutex>& lock,Clock::time_point time,bool asynchronous){
    if(!persist){dirty=false;return;}
    auto work=submitWrite(time,[&]{
        if(!writer.joinable())writer=std::jthread([this](std::stop_token stop){writeLoop(stop);});
        auto snapshot=std::make_shared<Snapshot>(rows,generation,cleared,time,asynchronous);
        writes.push_back(snapshot);
        return snapshot;
    });
    changed.notify_all();
    if(asynchronous)return;
    changed.wait(lock,[&]{return work->done;});
    if(work->failure)std::rethrow_exception(work->failure);
}
void Cache::flushAsync(Clock::time_point now){
    std::unique_lock lock(mutex);
    if(closing)return;
    if(backgroundFailure)std::rethrow_exception(std::exchange(backgroundFailure,{}));
    if(writable && dirty && writes.empty() && now>=nextRetry && now-since>=1200ms)
        enqueue(lock,now,true);
}
void Cache::stopWriter(){
    if(!writer.joinable())return;
    {std::lock_guard lock(mutex);writer.request_stop();}
    changed.notify_all();
    writer.join();
}
void Cache::shutdown(){
    // Close admission under the same lock as clear/enqueue. Once the last
    // snapshot finishes no caller can queue work behind the stop request.
    try{
        std::unique_lock lock(mutex);
        if(closing)return;
        closing=true;
        changed.wait(lock,[&]{return writes.empty();});
        if(writable && dirty)enqueue(lock,Clock::now(),false);
    }
    catch(...){stopWriter();throw;}
    stopWriter();
}
#endif
void Cache::flush(bool force,Clock::time_point now){
    std::unique_lock lock(mutex);
#ifdef _WIN32
    changed.wait(lock,[&]{return writes.empty();});
    if(closing)return;
#endif
    if(!writable || !dirty || (!force && (now<nextRetry || now-since<1200ms)))return;
#ifdef _WIN32
    enqueue(lock,now,false);
#else
    dirty=false;
#endif
}
}
