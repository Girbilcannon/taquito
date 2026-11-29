#include "AccountApiHttp.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <sstream>
#ifdef _WIN32
#include <Windows.h>
#include <winhttp.h>
#pragma comment(lib,"winhttp.lib")
#endif

void AccountApiHttp::Erase(std::string& value) noexcept {
    volatile char* bytes=value.data();for(size_t i=0;i<value.size();++i)bytes[i]=0;
    value.clear();
}
namespace {
#ifdef _WIN32
struct Handle {
    HINTERNET value=nullptr;
    explicit Handle(HINTERNET h):value(h){}
    ~Handle(){if(value)WinHttpCloseHandle(value);}
    Handle(const Handle&)=delete;Handle& operator=(const Handle&)=delete;
};
struct Header {
    std::wstring value=L"Authorization: Bearer ";
    ~Header(){if(!value.empty())SecureZeroMemory(value.data(),value.size()*sizeof(wchar_t));}
};
std::string HeaderText(HINTERNET request,const wchar_t* name) {
    wchar_t text[1024]{};DWORD bytes=sizeof(text);
    if(!WinHttpQueryHeaders(request,WINHTTP_QUERY_CUSTOM,name,text,&bytes,WINHTTP_NO_HEADER_INDEX))return {};
    std::string result;
    for(wchar_t c:text){if(!c)break;if(c>127)return {};result+=static_cast<char>(c);}
    return result;
}
std::chrono::seconds Seconds(std::string_view text) {
    while(!text.empty()&&(text.front()==' '||text.front()=='\t'||text.front()=='"'))text.remove_prefix(1);
    uint32_t number=0;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),number);
    if(parsed.ec!=std::errc{})return {};
    return std::chrono::seconds(std::min(number,86400u));
}
std::chrono::seconds RetryAfter(const std::string& text) {
    if(text.empty())return {};
    if(text.front()>='0'&&text.front()<='9')return Seconds(text);
    // Retry-After also permits an HTTP date. Interpret it in UTC, not the user's timezone.
    std::tm t{};std::istringstream input(text);input.imbue(std::locale::classic());
    input>>std::get_time(&t,"%a, %d %b %Y %H:%M:%S GMT");
    if(input.fail())return {};
    const auto time=_mkgmtime(&t);if(time<0)return {};
    const auto delay=std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::from_time_t(time)-std::chrono::system_clock::now());
    return std::clamp(delay,std::chrono::seconds(0),std::chrono::seconds(86400));
}
#endif
}
AccountApiHttp::Reply AccountApiHttp::Fetch(std::wstring_view path,std::string_view key,
        const std::atomic<uint64_t>& generation,uint64_t expected) {
    Reply result;
    const auto cancelled=[&]{return generation.load(std::memory_order_acquire)!=expected;};
    const bool allowed=path==L"/v2/tokeninfo"||path==L"/v2/account"||
        path==L"/v2/account/achievements"||path==L"/v2/account/raids";
    if(!allowed || key.empty() || key.size()>511 ||
       !std::all_of(key.begin(),key.end(),[](unsigned char c){return c>=33&&c<=126;}))return result;
    if(cancelled()){result.failure=Failure::Cancelled;return result;}
#ifdef _WIN32
    const auto networkError=[&]{
        result.nativeError=GetLastError();
        result.failure=result.nativeError==ERROR_WINHTTP_TIMEOUT?Failure::Timeout:Failure::Network;
    };
    Handle session(WinHttpOpen(L"Taquito account API",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0));
    if(!session.value){networkError();return result;}
    // Bound synchronous waits so normal unload can cancel and join the worker.
    if(!WinHttpSetTimeouts(session.value,1000,1000,2000,2000)){networkError();return result;}
    if(cancelled()){result.failure=Failure::Cancelled;return result;}
    Handle connection(WinHttpConnect(session.value,L"api.guildwars2.com",INTERNET_DEFAULT_HTTPS_PORT,0));
    if(!connection.value){networkError();return result;}
    const std::wstring target(path);
    Handle request(connection.value ? WinHttpOpenRequest(connection.value,L"GET",target.c_str(),nullptr,
        WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE) : nullptr);
    if(!request.value){networkError();return result;}
    DWORD policy=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    // Refuse the request if redirect protection cannot be installed. Never forward a bearer key.
    if(!WinHttpSetOption(request.value,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof(policy))){networkError();return result;}
    Header headers;headers.value.reserve(headers.value.size()+key.size()+32);
    for(unsigned char c:key)headers.value+=static_cast<wchar_t>(c);
    headers.value+=L"\r\nAccept: application/json\r\n";
    if(cancelled()){result.failure=Failure::Cancelled;return result;}
    if(!WinHttpSendRequest(request.value,headers.value.data(),static_cast<DWORD>(headers.value.size()),
        WINHTTP_NO_REQUEST_DATA,0,0,0) || cancelled() || !WinHttpReceiveResponse(request.value,nullptr)) {
        networkError();
        if(cancelled())result.failure=Failure::Cancelled;
        return result;
    }
    DWORD code=0,bytes=sizeof(code);
    if(!WinHttpQueryHeaders(request.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,&code,&bytes,WINHTTP_NO_HEADER_INDEX)){networkError();return result;}
    result.status=code;result.retryAfter=RetryAfter(HeaderText(request.value,L"Retry-After"));
    auto cache=HeaderText(request.value,L"Cache-Control");
    std::transform(cache.begin(),cache.end(),cache.begin(),[](unsigned char c){return c>='A'&&c<='Z'?static_cast<char>(c+32):static_cast<char>(c);});
    if(const auto pos=cache.find("max-age=");pos!=std::string::npos)result.maxAge=Seconds(std::string_view(cache).substr(pos+8));
    // Error bodies are deliberately not read or displayed; they may echo request input.
    if(code!=200){result.failure=Failure::None;return result;}
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    const size_t limit=path==L"/v2/account/achievements" ? 8*1024*1024 : 256*1024;
    char buffer[8192];
    while(!cancelled() && std::chrono::steady_clock::now()<deadline) {
        DWORD count=0;if(!WinHttpReadData(request.value,buffer,sizeof(buffer),&count)){networkError();return result;}
        if(!count){result.failure=Failure::None;return result;}
        if(result.body.size()+count>limit){result.failure=Failure::TooLarge;return result;}
        result.body.append(buffer,count);
    }
    result.failure=cancelled()?Failure::Cancelled:Failure::Timeout;
#else
    result.failure=Failure::Unsupported;
#endif
    return result;
}
