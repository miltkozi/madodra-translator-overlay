#pragma once
#include "result.h"

namespace md {
bool validTranslationText(std::wstring_view text)noexcept;
struct TranslationKeys {
    Str ui=L"ui|",story=L"story|";
    TranslationKeys()=default;
    explicit TranslationKeys(const Str& prefix):ui(prefix+L"ui|"),story(prefix+L"story|"){}
};
class Cache{
    using Rows=std::list<std::pair<Str,Str>>;
    Rows rows;
    std::unordered_map<Str,Rows::iterator> index;
    Path file;
    size_t cap;
    std::mutex mutex;
    bool dirty=false;
    Clock::time_point since{},nextRetry{};
    std::chrono::seconds retryDelay=5s;
    bool warnedFailure=false;
    void resetRetry(){nextRetry={};retryDelay=5s;warnedFailure=false;}
public:
    bool recovered=false,writable=true;
    explicit Cache(Path,size_t=20000,bool readOnly=false);
    Str get(const Str&);
    void set(const Str&,const Str&);
    void clear();
    size_t size(){std::lock_guard guard(mutex);return rows.size();}
    void flush(bool force=false,Clock::time_point now=Clock::now());
    bool takeFailureWarning();
};
}
