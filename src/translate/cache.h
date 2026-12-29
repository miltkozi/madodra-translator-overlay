#pragma once
#include "result.h"

namespace md {
class Cache{
    using Rows=std::list<std::pair<Str,Str>>;
    Rows rows;
    std::unordered_map<Str,Rows::iterator> index;
    Path file;
    size_t cap;
    std::mutex mutex;
    bool dirty=false;
    Clock::time_point since{};
public:
    bool recovered=false,writable=true;
    explicit Cache(Path,size_t=20000,bool readOnly=false);
    Str get(const Str&);
    void set(const Str&,const Str&);
    void clear();
    size_t size(){std::lock_guard guard(mutex);return rows.size();}
    void flush(bool force=false);
};
}
