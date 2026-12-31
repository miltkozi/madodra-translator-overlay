#pragma once
#ifdef _WIN32
#include <condition_variable>
#include <filesystem>
#include <thread>
#endif
#include "portable/unicode.h"
#include <list>
#include <mutex>
#include <unordered_map>

namespace md {
struct TranslationKeys {
    Str ui=L"ui|",story=L"story|";
    TranslationKeys()=default;
    explicit TranslationKeys(const Str& prefix):ui(prefix+L"ui|"),story(prefix+L"story|"){}
};
class Cache{
    using Rows=std::list<std::pair<Str,Str>>;
    Rows rows;
    std::unordered_map<Str,Rows::iterator> index;
    std::function<void(const Rows&)> persist;
    size_t cap;
    static constexpr size_t defaultBytes=32u*1024*1024;
    size_t byteCap=defaultBytes,usedBytes=0;
    // The index owns a second key. Count native storage, including each
    // string terminator. The entry count separately bounds node overhead.
    static size_t charge(const Str& k,const Str& v){
        return (2*k.size()+v.size()+3)*sizeof(wchar_t);
    }
    void discardRows(){index.clear();rows.clear();usedBytes=0;}
    std::mutex mutex;
    bool dirty=false;
    Clock::time_point since{},nextRetry{};
    std::chrono::seconds retryDelay=5s;
    bool warnedFailure=false;
    void resetRetry(){nextRetry={};retryDelay=5s;warnedFailure=false;}
#ifdef _WIN32
    friend struct CacheTestAccess;
    // At most six bytes per UTF-16 unit (\uXXXX). The three terminators
    // charged per row already cover its eight punctuation bytes. Add BOM + [].
    static constexpr size_t serializedLimit=6*(defaultBytes/sizeof(wchar_t))+5;
    struct Snapshot {
        Rows records;
        uint64_t generation,cleared;
        Clock::time_point requested;
        bool asynchronous,done=false;
        std::exception_ptr failure{};
    };
    uint64_t generation=0,cleared=0;
    bool closing=false;
    std::list<std::shared_ptr<Snapshot>> writes;
    std::condition_variable changed;
    std::exception_ptr backgroundFailure;
    std::jthread writer;
    void open(const std::filesystem::path&,bool readOnly);
    void recordFailure(Clock::time_point requested) noexcept;
    // Submission is synchronous. Report the exception immediately, once,
    // and leave the current generation dirty for the same retry as a disk error.
    template<class Submit> auto submitWrite(Clock::time_point requested,Submit&& submit){
        try{return submit();}
        catch(...){recordFailure(requested);throw;}
    }
    void writeLoop(std::stop_token);
    void enqueue(std::unique_lock<std::mutex>&,Clock::time_point,bool);
    void stopWriter();
#endif
public:
    bool recovered=false,writable=true;
    explicit Cache(size_t limit=20000,size_t maxBytes=defaultBytes):cap(limit),byteCap(maxBytes){}
    size_t bytes(){std::lock_guard guard(mutex);return usedBytes;}
#ifdef _WIN32
    explicit Cache(std::filesystem::path,size_t=20000,bool readOnly=false);
    ~Cache(){stopWriter();}
    // Worker-only transition before the first mutation or writer submission.
    void activate(const std::filesystem::path& file){
        if(writable || writer.joinable() || dirty)throw std::logic_error("Invalid cache activation");
        discardRows();
        open(file,false);
    }
    void flushAsync(Clock::time_point now=Clock::now());
    void shutdown();
#endif
    Str get(const Str&);
    void set(const Str&,const Str&);
    void clear();
    size_t size(){std::lock_guard guard(mutex);return rows.size();}
    void flush(bool force=false,Clock::time_point now=Clock::now());
    bool takeFailureWarning();
};
}
