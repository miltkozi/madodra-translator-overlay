#pragma once
#include "result.h"

namespace md {
// WinHTTP may still own the POST body or read buffer after cancellation.
// The callback releases them only on the final HANDLE_CLOSING notification.
struct HttpState{
    winrt::handle event{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    std::string post;
    std::vector<char> buffer;
    explicit HttpState(size_t capacity=8192):buffer(capacity){}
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
    void wait(DWORD expected,const Cancel& cancelled,Clock::time_point deadline,const char* cancellation="Request cancelled"){
        for(;;){
            require(!cancelled(),cancellation);
            if(Clock::now()>=deadline)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_WINHTTP_TIMEOUT));
            auto rc=WaitForSingleObject(event.get(),15);
            if(rc==WAIT_TIMEOUT)continue;
            if(rc==WAIT_OBJECT_0 && stage==WINHTTP_CALLBACK_STATUS_REQUEST_ERROR)
                winrt::throw_hresult(HRESULT_FROM_WIN32(count.load()));
            require(rc==WAIT_OBJECT_0 && stage==expected,"서버 응답 없음");return;
        }
    }
    static DWORD_PTR attach(HINTERNET req,std::unique_ptr<HttpState> pending){
        auto state=pending.get();
        auto context=reinterpret_cast<DWORD_PTR>(state);
        winrt::check_bool(WinHttpSetOption(req,WINHTTP_OPTION_CONTEXT_VALUE,&context,sizeof(context)));
        constexpr DWORD flags=WINHTTP_CALLBACK_FLAG_HANDLES|WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE|
            WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE|WINHTTP_CALLBACK_FLAG_READ_COMPLETE|WINHTTP_CALLBACK_FLAG_REQUEST_ERROR;
        if(WinHttpSetStatusCallback(req,HttpState::callback,flags,0)==WINHTTP_INVALID_STATUS_CALLBACK)winrt::throw_last_error();
        pending.release();
        return context;
    }
    // The caller owns the request handle. Unwinding a cancelled wait closes
    // it immediately. WinHTTP keeps the callback context alive until then.
    static HttpState* startGet(HINTERNET req,const wchar_t* accept,const auto& waitFor,size_t capacity=8192){
        auto pending=std::make_unique<HttpState>(capacity);
        auto state=pending.get();
        winrt::check_bool(bool(state->event));
        DWORD disabled=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION;
        winrt::check_bool(WinHttpSetOption(req,WINHTTP_OPTION_DISABLE_FEATURE,&disabled,sizeof(disabled)));
        auto context=attach(req,std::move(pending));
        winrt::check_bool(WinHttpSendRequest(req,accept,accept?DWORD(-1):0,nullptr,0,0,context));
        waitFor(*state,WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE);
        winrt::check_bool(WinHttpReceiveResponse(req,nullptr));
        waitFor(*state,WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE);
        return state;
    }
    std::span<uint8_t> read(HINTERNET req,const auto& waitFor,size_t limit=SIZE_MAX){
        winrt::check_bool(WinHttpReadData(req,buffer.data(),DWORD(std::min(buffer.size(),limit)),nullptr));
        waitFor(*this,WINHTTP_CALLBACK_STATUS_READ_COMPLETE);
        return {reinterpret_cast<uint8_t*>(buffer.data()),size_t(count.load())};
    }
};
}
