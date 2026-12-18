#include "TrailStreaming.h"
#include <algorithm>

namespace {
void Release(TacoPack::Trail& trail) {
    // Checkpoint graphs key strip objects by address. Retain the outer vector,
    // including its size/capacity, while releasing every inner point allocation.
    if(trail.preserveStripLayout)for(auto& strip:trail.strips)std::vector<TacoPack::Vec3>().swap(strip);
    else std::vector<std::vector<TacoPack::Vec3>>().swap(trail.strips);
    trail.geometryResident=false;
}
}
void TrailStreaming::Reset() {
    epoch_.fetch_add(1,std::memory_order_acq_rel);
    {std::lock_guard lock(mutex_);pending_.reset();completed_.reset();}
    resident_.clear();selectionRevision_=std::numeric_limits<uint64_t>::max();
    stats_.loading=false;stats_.incomplete=false;stats_.map=0;stats_.trails=stats_.points=0;stats_.bytes=0;
}
void TrailStreaming::AdoptPacks(const std::vector<TacoPack::Pack>& packs) {
    Reset();
    // Only checkpoint bootstrap trails have resident geometry at adoption.
    // Collect once; subsequent map/selection changes inspect selected/resident
    // references rather than rescanning every off-map trail in every pack.
    for(size_t p=0;p<packs.size();++p)for(size_t t=0;t<packs[p].trails.size();++t)
        if(packs[p].trails[t].geometryResident)resident_.push_back({p,t});
    Count(packs);
}
void TrailStreaming::Count(const std::vector<TacoPack::Pack>& packs) {
    stats_.trails=resident_.size();stats_.points=0;stats_.bytes=0;
    for(const auto ref:resident_) {
        const auto& trail=packs[ref.pack].trails[ref.trail];
        for(const auto& strip:trail.strips){stats_.points+=strip.size();stats_.bytes+=static_cast<uint64_t>(strip.capacity())*sizeof(TacoPack::Vec3);}
    }
}
void TrailStreaming::Sync(std::vector<TacoPack::Pack>& packs,const AssetSelection::Index& selection,uint32_t map) {
    if(selectionRevision_==selection.Rebuilds()&&stats_.map==map)return;
    selectionRevision_=selection.Rebuilds();stats_.map=map;
    Request request;request.epoch=epoch_.fetch_add(1,std::memory_order_acq_rel)+1;request.map=map;request.start=Clock::now();
    std::vector<Ref> needed;
    if(map)for(size_t p=0;p<packs.size();++p) {
        PackRequest pack;pack.pack=p;pack.path=packs[p].path;
        for(const auto& trail:selection.Trails(packs[p])) {
            const auto t=static_cast<size_t>(&trail-packs[p].trails.data());needed.push_back({p,t});
            if(!trail.geometryResident)pack.trails.push_back({t,trail.asset,trail.map,trail.dataCrc});
        }
        if(!pack.trails.empty())request.packs.push_back(std::move(pack));
    }
    // Source-order selection produces sorted refs; explicitly sort so future
    // selection ordering cannot change lifetime/retention correctness.
    std::sort(needed.begin(),needed.end());
    auto end=std::remove_if(resident_.begin(),resident_.end(),[&](Ref ref){
        if(std::binary_search(needed.begin(),needed.end(),ref))return false;
        Release(packs[ref.pack].trails[ref.trail]);return true;
    });
    resident_.erase(end,resident_.end());Count(packs);
    stats_.loading=!request.packs.empty();stats_.incomplete=false;
    {
        std::lock_guard lock(mutex_);completed_.reset();
        if(stats_.loading)pending_=std::move(request);else pending_.reset();
        if(stats_.loading&&!worker_.joinable()){stop_.store(false,std::memory_order_release);worker_=std::thread([this]{Run();});}
    }
    cv_.notify_one();
}
void TrailStreaming::Run() {
    for(;;) {
        Request request;
        {std::unique_lock lock(mutex_);cv_.wait(lock,[&]{return stop_.load(std::memory_order_acquire)||pending_.has_value();});
         if(stop_.load(std::memory_order_acquire))return;
         request=std::move(*pending_);pending_.reset();}
        const auto cancelled=[&]{return stop_.load(std::memory_order_acquire)||epoch_.load(std::memory_order_acquire)!=request.epoch;};
        Result result;result.epoch=request.epoch;result.map=request.map;result.start=request.start;
        const auto started=Clock::now();
        try {
            for(const auto& pack:request.packs) {
                if(cancelled())break;
                result.packs.push_back({pack.pack,TacoPack::LoadTrailGeometry(pack.path,pack.trails,cancelled)});
            }
        } catch(...) {result.failed=true;}
        result.readMs=std::chrono::duration<double,std::milli>(Clock::now()-started).count();
        if(cancelled())continue;
        {std::lock_guard lock(mutex_);if(!cancelled())completed_=std::move(result);}
    }
}
bool TrailStreaming::Consume(std::vector<TacoPack::Pack>& packs) {
    if(!stats_.loading)return false;
    std::optional<Result> ready;
    {std::lock_guard lock(mutex_);ready.swap(completed_);}
    if(!ready||ready->epoch!=epoch_.load(std::memory_order_acquire)||ready->map!=stats_.map)return false;
    const auto started=Clock::now();
    stats_.loading=false;stats_.lastReadMs=ready->readMs;
    if(ready->failed){++stats_.failures;stats_.incomplete=true;}
    for(auto& pack:ready->packs) {
        if(pack.pack>=packs.size()){++stats_.failures;stats_.incomplete=true;continue;}
        for(auto& data:pack.trails) {
            if(data.trail>=packs[pack.pack].trails.size()){++stats_.failures;stats_.incomplete=true;continue;}
            auto& trail=packs[pack.pack].trails[data.trail];
            if(!data.valid||trail.map!=stats_.map||(trail.preserveStripLayout&&trail.strips.size()!=data.strips.size())) {
                ++stats_.failures;stats_.incomplete=true;continue;
            }
            if(trail.preserveStripLayout)for(size_t i=0;i<trail.strips.size();++i)trail.strips[i]=std::move(data.strips[i]);
            else trail.strips=std::move(data.strips);
            trail.geometryResident=true;resident_.push_back({pack.pack,data.trail});
        }
    }
    std::sort(resident_.begin(),resident_.end());resident_.erase(std::unique(resident_.begin(),resident_.end()),resident_.end());Count(packs);
    stats_.lastAdoptMs=std::chrono::duration<double,std::milli>(Clock::now()-started).count();
    stats_.lastReadyMs=std::chrono::duration<double,std::milli>(Clock::now()-ready->start).count();
    return true;
}
void TrailStreaming::Shutdown() {
    stop_.store(true,std::memory_order_release);epoch_.fetch_add(1,std::memory_order_acq_rel);cv_.notify_all();
    if(worker_.joinable())worker_.join();
    Reset();
}
