#include "portable/unicode.h"

namespace md {
Str trim(Str s){
    // Unicode White_Space plus BOM. Avoid locale-dependent iswspace on the
    // two platforms, including when checking cached and direct JNI replies.
    constexpr std::wstring_view spaces=L" \t\r\n\v\f\u0085\u00a0\u1680"
        L"\u2000\u2001\u2002\u2003\u2004\u2005\u2006\u2007\u2008\u2009\u200a"
        L"\u2028\u2029\u202f\u205f\u3000\ufeff";
    auto a=s.find_first_not_of(spaces);
    return a==Str::npos?L"":s.substr(a,s.find_last_not_of(spaces)-a+1);
}

bool validTranslationText(std::wstring_view s)noexcept{
    if(s.empty())return false;
    while(!s.empty())if(!takeScalar(s))return false;
    return true;
}
Str utf8ToStr(std::string_view bytes){
    constexpr auto invalid="Invalid UTF-8";
    Str out;
    out.reserve(bytes.size());
    for(size_t i=0;i<bytes.size();){
        uint32_t c=uint8_t(bytes[i++]);
        if(c>=128){
            require(c>=0xc2 && c<=0xf4,invalid);
            const int n=c<0xe0?1:c<0xf0?2:3;
            c&=0x7f>>(n+1);
            for(int j=0;j<n;++j){
                require(i<bytes.size(),invalid);
                auto next=uint8_t(bytes[i++]);
                require((next&0xc0)==0x80,invalid);
                c=(c<<6)|(next&63);
            }
            require((n!=2 || c>=0x800) && (n!=3 || c>=0x10000),invalid);
        }
        require(c && c<=0x10ffff && !(c>=0xd800 && c<=0xdfff),invalid);
        if constexpr(sizeof(wchar_t)==2){
            if(c>=0x10000){
                c-=0x10000;
                out+=wchar_t(0xd800+(c>>10));
                c=0xdc00+(c&1023);
            }
        }
        out+=wchar_t(c);
    }
    return out;
}
std::string strToUtf8(std::wstring_view s){
    std::string out;
    while(!s.empty()){
        auto c=takeScalar(s);
        require(c!=0,"Invalid Unicode scalar");
        if(c<128){out+=char(c);continue;}
        int n=c<0x800?1:c<0x10000?2:3;
        out+=char((n==1?0xc0:n==2?0xe0:0xf0)|(c>>(6*n)));
        while(n--)out+=char(0x80|((c>>(n*6))&63));
    }
    return out;
}
}
