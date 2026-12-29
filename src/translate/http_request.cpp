#include "translation.h"
#include "core/log.h"

namespace md {
namespace {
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
struct ActiveRequest{
    std::atomic<HINTERNET> value;
    void close(){if(auto r=value.exchange(nullptr))WinHttpCloseHandle(r);}
    ~ActiveRequest(){close();}
};
}
std::string Server::request(const wchar_t* route,std::string_view body,Cancel stop) try {
    auto deadline=Clock::now()+(body.empty()?2s:12s);
    require(!stop(),"Request cancelled");
    auto r=WinHttpOpenRequest(connection,body.empty()?L"GET":L"POST",route,nullptr,nullptr,nullptr,0);
    if(!r)winrt::throw_last_error();
    ActiveRequest owner{r};
    auto pending=std::make_unique<HttpState>();
    auto state=pending.get();
    winrt::check_bool(bool(state->event));
    state->post=body;
    DWORD policy=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    winrt::check_bool(WinHttpSetOption(r,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof(policy)));
    winrt::check_bool(WinHttpSetTimeouts(r,500,500,1000,body.empty()?1250:10000));
    auto context=reinterpret_cast<DWORD_PTR>(state);
    winrt::check_bool(WinHttpSetOption(r,WINHTTP_OPTION_CONTEXT_VALUE,&context,sizeof(context)));
    constexpr DWORD flags=WINHTTP_CALLBACK_FLAG_HANDLES|WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE|
        WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE|WINHTTP_CALLBACK_FLAG_READ_COMPLETE|WINHTTP_CALLBACK_FLAG_REQUEST_ERROR;
    if(WinHttpSetStatusCallback(r,HttpState::callback,flags,0)==WINHTTP_INVALID_STATUS_CALLBACK)winrt::throw_last_error();
    pending.release();
    auto wait=[&](DWORD stage){
        state->wait(stage,stop,deadline);
        if(Clock::now()>=deadline)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_WINHTTP_TIMEOUT));
    };
    winrt::check_bool(WinHttpSendRequest(r,L"Content-Type: application/json; charset=utf-8\r\n",DWORD(-1),
        body.empty()?nullptr:state->post.data(),DWORD(body.size()),DWORD(body.size()),context));
    wait(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE);
    winrt::check_bool(WinHttpReceiveResponse(r,nullptr));
    wait(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE);
    DWORD code=0,n=sizeof(code);
    winrt::check_bool(WinHttpQueryHeaders(r,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&code,&n,nullptr));
    if(code!=200){
        if(!body.empty())diag::warn(L"http",L"{} HTTP {}",route,code);
        throw std::runtime_error("서버 요청 실패");
    }
    std::string data;
    for(;;){
        winrt::check_bool(WinHttpReadData(r,state->buffer.data(),DWORD(state->buffer.size()),nullptr));
        wait(WINHTTP_CALLBACK_STATUS_READ_COMPLETE);
        DWORD got=state->count;
        if(!got)break;
        data.append(state->buffer.data(),got);
        if(data.size()>=4194304){
            if(!body.empty())diag::warn(L"http",L"{} response exceeds limit",route);
            throw std::runtime_error("Response too large");
        }
    }
    return data;
}catch(const winrt::hresult_error& e){
    // Offline health polls are expected. The worker reports transitions and startup deadlines.
    if(!body.empty())diag::warn(L"http",L"{} WinHTTP={} HRESULT=0x{:08X}",route,HRESULT_CODE(e.code().value),DWORD(e.code().value));
    throw;
}
}
