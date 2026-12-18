#pragma once
#include "AssetSelection.h"
#include <atomic>
#include <chrono>
#include <compare>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <optional>
#include <thread>

class TrailStreaming {
public:
    struct Diagnostics {
        bool loading=false,incomplete=false;
        uint32_t map=0;
        size_t trails=0,points=0;
        uint64_t bytes=0,failures=0;
        double lastReadMs=0,lastAdoptMs=0,lastReadyMs=0;
    };
    ~TrailStreaming(){Shutdown();}
    // All public methods belong to the normal UI thread under drawMutex.
    // Reset invalidates work before old packs are replaced; it never joins on a map change.
    void Reset();
    void AdoptPacks(const std::vector<TacoPack::Pack>& packs);
    void Sync(std::vector<TacoPack::Pack>& packs,const AssetSelection::Index& selection,uint32_t map);
    bool Consume(std::vector<TacoPack::Pack>& packs);
    void Shutdown();
    Diagnostics GetDiagnostics() const {return stats_;}
private:
    using Clock=std::chrono::steady_clock;
    struct Ref {size_t pack=0,trail=0;auto operator<=>(const Ref&)const=default;};
    struct PackRequest {size_t pack=0;std::filesystem::path path;std::vector<TacoPack::TrailGeometryRequest> trails;};
    struct Request {uint64_t epoch=0;uint32_t map=0;Clock::time_point start;std::vector<PackRequest> packs;};
    struct PackResult {size_t pack=0;std::vector<TacoPack::TrailGeometryResult> trails;};
    struct Result {uint64_t epoch=0;uint32_t map=0;Clock::time_point start;double readMs=0;bool failed=false;std::vector<PackResult> packs;};
    std::mutex mutex_;
    std::condition_variable cv_;
    std::thread worker_;
    std::optional<Request> pending_;
    std::optional<Result> completed_;
    std::atomic<uint64_t> epoch_{0};
    std::atomic_bool stop_{false};
    uint64_t selectionRevision_=std::numeric_limits<uint64_t>::max();
    std::vector<Ref> resident_;
    Diagnostics stats_;
    void Run();
    void Count(const std::vector<TacoPack::Pack>& packs);
};
