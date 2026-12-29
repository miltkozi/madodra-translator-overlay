#pragma once
#include "result.h"

namespace md {
// WinHTTP may still own the POST body or read buffer after cancellation.
// The callback releases them only on the final HANDLE_CLOSING notification.
struct HttpState{
    winrt::handle event{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    std::string post;
    std::array<char,8192> buffer{};
    std::atomic<DWORD> stage{},count{};
    static void CALLBACK callback(HINTERNET,DWORD_PTR ctx,DWORD code,void* info,DWORD bytes)noexcept{
        auto s=reinterpret_cast<HttpState*>(ctx);
        if(!s)return;
        if(code==WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING){delete s;return;}
        if(code==WINHTTP_CALLBACK_STATUS_HANDLE_CREATED)return;
        if(code==WINHTTP_CALLBACK_STATUS_REQUEST_ERROR && info && bytes>=sizeof(WINHTTP_ASYNC_RESULT))
            bytes=static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError;
        s->count=bytes;s->stage=code;SetEvent(s->event.get());
    }
    void wait(DWORD expected,const Cancel& cancelled,Clock::time_point deadline){
        for(;;){
            require(!cancelled(),"Request cancelled");
            if(Clock::now()>=deadline)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_WINHTTP_TIMEOUT));
            auto rc=WaitForSingleObject(event.get(),15);
            if(rc==WAIT_TIMEOUT)continue;
            if(rc==WAIT_OBJECT_0 && stage==WINHTTP_CALLBACK_STATUS_REQUEST_ERROR)
                winrt::throw_hresult(HRESULT_FROM_WIN32(count.load()));
            require(rc==WAIT_OBJECT_0 && stage==expected,"서버 응답 없음");return;
        }
    }
};
}
