#pragma once
#ifdef _WIN32
#include <filesystem>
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
public:
    bool recovered=false,writable=true;
    explicit Cache(size_t limit=20000,size_t maxBytes=defaultBytes):cap(limit),byteCap(maxBytes){}
    size_t bytes(){std::lock_guard guard(mutex);return usedBytes;}
#ifdef _WIN32
    explicit Cache(std::filesystem::path,size_t=20000,bool readOnly=false);
#endif
    Str get(const Str&);
    void set(const Str&,const Str&);
    void clear();
    size_t size(){std::lock_guard guard(mutex);return rows.size();}
    void flush(bool force=false,Clock::time_point now=Clock::now());
    bool takeFailureWarning();
};
}
