#pragma once
#include "http_state.h"

namespace md::http {
struct Closer {
    void operator()(HINTERNET handle)const noexcept {WinHttpCloseHandle(handle);}
};
using Handle=std::unique_ptr<void,Closer>;

inline DWORD status(HINTERNET request){
    DWORD code{},bytes=sizeof(code);
    winrt::check_bool(WinHttpQueryHeaders(request,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                                         nullptr,&code,&bytes,nullptr));
    return code;
}

// Opt in only where the caller previously selected the TLS protocols.
inline void secureProtocols(HINTERNET session){
    DWORD protocols=WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2|WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if(!WinHttpSetOption(session,WINHTTP_OPTION_SECURE_PROTOCOLS,&protocols,sizeof(protocols))){
        protocols=WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        winrt::check_bool(WinHttpSetOption(session,WINHTTP_OPTION_SECURE_PROTOCOLS,&protocols,sizeof(protocols)));
    }
}
}
