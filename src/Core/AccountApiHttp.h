#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace AccountApiHttp {
void Erase(std::string& value) noexcept;
enum class Failure { None, Cancelled, Network, Unsupported, Timeout, TooLarge };
struct Reply {
    Reply()=default;
    Reply(Reply&&)=default;
    Reply& operator=(Reply&&)=default;
    Reply(const Reply&)=delete;
    Reply& operator=(const Reply&)=delete;
    Failure failure=Failure::Network;
    unsigned status=0, nativeError=0;
    std::string body;
    std::chrono::seconds retryAfter{0}, maxAge{0};
    ~Reply(){Erase(body);}
};
// Only fixed API paths supplied by AccountApi are accepted. Credentials go in a
// header to api.guildwars2.com, never in a URL, log, settings file or Nexus event.
Reply Fetch(std::wstring_view path, std::string_view key,
            const std::atomic<uint64_t>& generation, uint64_t expected);
}
