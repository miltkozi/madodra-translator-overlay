#pragma once
#include "config.h"

namespace md {
// Fixed-size, heap-only storage. Moving transfers ownership without leaving
// small-string copies in the source object.
class SecretString {
    std::vector<wchar_t> buffer;
public:
    explicit SecretString(size_t n=0):buffer(n+1){}
    SecretString(const SecretString&)=delete;
    SecretString& operator=(const SecretString&)=delete;
    SecretString(SecretString&& other)noexcept{buffer.swap(other.buffer);}
    SecretString& operator=(SecretString&& other)noexcept{
        if(this!=&other){clear();buffer.swap(other.buffer);}
        return *this;
    }
    ~SecretString(){clear();}
    void clear()noexcept{
        if(!buffer.empty())SecureZeroMemory(buffer.data(),buffer.size()*sizeof(wchar_t));
        buffer.clear();
    }
    wchar_t* data(){return buffer.data();}
    std::wstring_view view()const{
        return buffer.empty()?std::wstring_view{}:std::wstring_view(buffer.data(),buffer.size()-1);
    }
};
Str protectApiKey(std::wstring_view,TranslateProvider,std::wstring_view origin);
Result<SecretString> unprotectApiKey(std::wstring_view,TranslateProvider,std::wstring_view origin);
SecretString authorization(TranslateProvider,std::wstring_view key,std::wstring_view region={});
}
