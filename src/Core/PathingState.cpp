#include "AddonLifetime.h"
#include "PathingState.h"
#include "MarkerActions.h"
#include "AttributeRuntime.h"
#include "../TaquitoAPI.h"
#include "../third_party/jsonxx.h"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <chrono>

namespace {
struct RuntimeState {
    std::mutex mutex;
    PathingState::RaiseEvent raiseEvent=nullptr;
    std::string lastBody,lastJson;
    uint64_t revision=0;
    uint64_t raisedEvents=0,receivedRequests=0;
    size_t publishedPacks=0;
    size_t readablePacks=0;
    bool snapshotReady=false;
    bool active=false;
    bool consumerAvailable=false,dirty=true,replyPending=false;
    uint64_t inputRevision=0,builds=0;
    double lastBuildMs=0,maxBuildMs=0;
};
AddonLifetime::Storage<RuntimeState> storage;
auto& [mutex,raiseEvent,lastBody,lastJson,revision,raisedEvents,receivedRequests,publishedPacks,readablePacks,snapshotReady,active,consumerAvailable,dirty,replyPending,inputRevision,builds,lastBuildMs,maxBuildMs]=storage.Get();
struct RangeQuery {
    uint32_t map=0;
    bool ready=false,minimap=false,worldMap=false,includeAlternatives=false;
    float triggerMultiplier=1,infoMultiplier=1;
    uint64_t selection=0;
    bool operator==(const RangeQuery&) const=default;
};
struct RangeRegion {
    float x,y,z,trigger,info;
    bool operator==(const RangeRegion&) const=default;
};
struct RangeState {
    RangeQuery query;
    std::vector<RangeRegion> regions;
    bool truncated=false;
    double sampledAt=-1;
    uint64_t revision=0;
    std::string json;
};
AddonLifetime::Storage<RangeState> rangeStorage;
auto& ranges=rangeStorage.Get();
std::string EncodeRanges(const RangeQuery& query,const std::vector<RangeRegion>& regions,bool truncated,bool active) {
    jsonxx::Object root,visibility;
    root.import("schema",jsonxx::Value(1));
    root.import("active",jsonxx::Value(active));
    root.import("ready",jsonxx::Value(query.ready));
    root.import("mapId",jsonxx::Value(query.map));
    visibility.import("minimap",jsonxx::Value(query.minimap));
    visibility.import("worldMap",jsonxx::Value(query.worldMap));
    root.import("visibility",jsonxx::Value(visibility));
    root.import("truncated",jsonxx::Value(truncated));
    jsonxx::Array rows;
    for(const auto& region:regions) {
        jsonxx::Array row;
        for(float value:{region.x,region.y,region.z,region.trigger,region.info})row.import(jsonxx::Value(value));
        rows.import(jsonxx::Value(row));
    }
    root.import("regions",jsonxx::Value(rows));
    const auto body=root.json();
    return "{\"revision\":"+std::to_string(++ranges.revision)+","+body.substr(1);
}
void SendRanges() {
    PathingState::RaiseEvent send=nullptr;std::string payload;
    {
        std::lock_guard lock(mutex);
        if(!consumerAvailable||ranges.json.empty())return;
        send=raiseEvent;payload=ranges.json;
    }
    if(send)send(EV_TAQUITO_RANGE_PREVIEW_STATE,const_cast<char*>(payload.c_str()));
}
std::string Utf8(const std::filesystem::path& path) {
    const auto text=path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()),text.size());
}
std::string Absolute(const std::filesystem::path& path) {
    std::error_code ec;
    auto result=std::filesystem::absolute(path,ec);
    return Utf8((ec ? path : result).lexically_normal());
}
std::string Encode(const std::string& body) {
    // Keep the uint64 counter exact rather than formatting it as a JSON float.
    return "{\"revision\":"+std::to_string(revision)+","+body.substr(1);
}
void SendSnapshot(bool requested) {
    PathingState::RaiseEvent send=nullptr;std::string payload;
    {
        std::lock_guard lock(mutex);
        if(!raiseEvent) return;
        if(requested) ++receivedRequests;
        if(!consumerAvailable||dirty){replyPending=true;return;}
        send=raiseEvent;payload=lastJson;replyPending=false;
        if(!payload.empty()) ++raisedEvents;
    }
    if(!payload.empty()) send(EV_TAQUITO_PATHING_STATE,const_cast<char*>(payload.c_str()));
}
}
void PathingState::Initialize(RaiseEvent raise) {
    std::lock_guard lock(mutex);
    raiseEvent=raise;lastBody.clear();lastJson.clear();revision=0;active=false;
    raisedEvents=receivedRequests=0;publishedPacks=0;snapshotReady=false;
    readablePacks=0;consumerAvailable=false;dirty=true;replyPending=false;inputRevision=builds=0;
    lastBuildMs=maxBuildMs=0;ranges={};
}
void PathingState::SetAvailable(bool available) {
    std::lock_guard lock(mutex);
    if(consumerAvailable==available)return;
    consumerAvailable=available;dirty=true;++inputRevision;
    if(!available){
        lastBody.clear();lastJson.clear();active=false;snapshotReady=false;publishedPacks=readablePacks=0;
        ranges.json.clear();ranges.regions.clear();ranges.sampledAt=-1;
    }
}
void PathingState::Invalidate() {
    std::lock_guard lock(mutex);dirty=true;++inputRevision;
}
void PathingState::Update(const std::vector<TacoPack::Pack>& packs,const AppSettings::State& settings,
                          const std::filesystem::path& directory,const std::vector<InstalledPacks::Record>& catalog,bool ready) {
    uint64_t buildingRevision=0;bool build=false,reply=false;
    {
        std::lock_guard lock(mutex);
        if(!raiseEvent||!consumerAvailable)return;
        build=dirty;reply=replyPending;buildingRevision=inputRevision;
    }
    if(!build){if(reply)SendSnapshot(false);return;}
    const auto started=std::chrono::steady_clock::now();
    jsonxx::Object root;
    root.import("schema",jsonxx::Value(1));
    root.import("addon",jsonxx::Value("Taquito"));
    root.import("version",jsonxx::Value(TAQUITO_VERSION));
    root.import("active",jsonxx::Value(true));
    root.import("ready",jsonxx::Value(ready));
    root.import("renderingEnabled",jsonxx::Value(settings.renderingEnabled));
    root.import("packsDir",jsonxx::Value(Absolute(directory)));
    // Raw user checkbox values, independent of master pause and future map routing.
    // This controls Taquito pack overlays, never the consumer's map widget itself.
    jsonxx::Object mapVisibility;
    mapVisibility.import("minimap",jsonxx::Value(settings.mini));
    mapVisibility.import("worldMap",jsonxx::Value(settings.big));
    root.import("mapVisibility",jsonxx::Value(mapVisibility));
    // Optional schema-1 extension: dimensionless user multipliers, independent of visibility.
    const auto multiplier=[](float value) {
        return std::isfinite(value) ? std::clamp(value,0.25f,3.0f) : 1.0f;
    };
    jsonxx::Object scale,minimapScale,worldMapScale;
    minimapScale.import("icons",jsonxx::Value(multiplier(settings.miniIconSize)));
    minimapScale.import("trails",jsonxx::Value(multiplier(settings.miniTrailSize)));
    worldMapScale.import("icons",jsonxx::Value(multiplier(settings.bigIconSize)));
    worldMapScale.import("trails",jsonxx::Value(multiplier(settings.bigTrailSize)));
    scale.import("minimap",jsonxx::Value(minimapScale));
    scale.import("worldMap",jsonxx::Value(worldMapScale));
    root.import("scale",jsonxx::Value(scale));
    std::vector<const TacoPack::Pack*> ordered;
    if(ready) for(const auto& pack:packs) ordered.push_back(&pack);
    std::sort(ordered.begin(),ordered.end(),[](const auto* a,const auto* b){return a->path < b->path;});
    jsonxx::Array entries;
    for(const auto* pack:ordered) {
        jsonxx::Object entry;
        const auto file=Utf8(pack->path.filename());
        std::string name=file;
        for(const auto& record:catalog) if(record.filename==file && !record.name.empty()) {name=record.name;break;}
        entry.import("file",jsonxx::Value(file));
        entry.import("path",jsonxx::Value(Absolute(pack->path)));
        entry.import("name",jsonxx::Value(name));
        entry.import("loaded",jsonxx::Value(pack->loaded));
        std::vector<std::string> off;
        // Effective restrictions include the search filter; saved checkboxes stay untouched.
        for(const auto& [key,category]:pack->categories) if(!category->visible || category->searchFiltered) off.push_back(key);
        std::sort(off.begin(),off.end());
        jsonxx::Array disabled;
        for(const auto& key:off) disabled.import(jsonxx::Value(key));
        entry.import("off",jsonxx::Value(disabled));
        entries.import(jsonxx::Value(entry));
    }
    root.import("packs",jsonxx::Value(entries));
    const auto body=root.json();
    RaiseEvent send=nullptr;std::string payload;
    {
        std::lock_guard lock(mutex);
        if(!raiseEvent||!consumerAvailable)return;
        ++builds;lastBuildMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
        maxBuildMs=std::max(maxBuildMs,lastBuildMs);
        if(buildingRevision==inputRevision)dirty=false;
        const bool changed=body!=lastBody;
        if(!changed&&!replyPending)return;
        replyPending=false;
        if(changed){lastBody=body;++revision;lastJson=Encode(lastBody);}
        active=true;
        snapshotReady=ready;publishedPacks=ordered.size();
        readablePacks=static_cast<size_t>(std::count_if(ordered.begin(),ordered.end(),[](const auto* pack){return pack->loaded;}));
        send=raiseEvent;payload=lastJson;++raisedEvents;
    }
    // No lock across Nexus dispatch: a consumer may request state reentrantly.
    if(send) send(EV_TAQUITO_PATHING_STATE,const_cast<char*>(payload.c_str()));
}
void PathingState::UpdateRanges(const std::vector<TacoPack::Pack>& packs,const AppSettings::State& settings,
                                const AssetSelection::Index& assets,uint32_t map,bool ready,bool pieMinimap,bool pieWorldMap,double now) {
    RangeQuery query;
    query.ready=ready;
    query.map=ready ? map : 0;
    query.minimap=query.map && pieMinimap && settings.renderingEnabled && settings.mini && settings.triggerRange.mini;
    query.worldMap=query.map && pieWorldMap && settings.renderingEnabled && settings.big && settings.triggerRange.map;
    const bool enabled=query.minimap||query.worldMap;
    if(enabled) {
        query.triggerMultiplier=TriggerRange::Clamp(settings.triggerRange.multiplier);
        query.infoMultiplier=TriggerRange::Clamp(settings.triggerRange.infoMultiplier);
        query.includeAlternatives=settings.triggerRange.includeAlternatives;
        query.selection=assets.Rebuilds();
    }
    {
        std::lock_guard lock(mutex);
        if(!raiseEvent||!consumerAvailable)return;
        // Refresh routing, map and selection immediately. Coalesce slider drags
        // and transient eligibility (mounts, timers) to one sample per 200 ms.
        const auto& old=ranges.query;
        const bool routingChanged=old.ready!=query.ready||old.map!=query.map||
            old.minimap!=query.minimap||old.worldMap!=query.worldMap||old.selection!=query.selection;
        if(!ranges.json.empty()&&!routingChanged&&(!enabled||now-ranges.sampledAt<.20))return;
    }
    std::vector<RangeRegion> regions;
    bool truncated=false;
    if(enabled) {
        constexpr size_t Limit=2048;
        regions.reserve(std::min(assets.Markers(),Limit));
        for(const auto& pack:packs) {
            for(const auto& marker:assets.Markers(pack)) {
                if(marker.map!=map)continue;
                const auto radii=MarkerActions::Preview(marker.style,query.triggerMultiplier,query.infoMultiplier,query.includeAlternatives);
                if(radii.trigger==0&&radii.info==0)continue;
                if(!AttributeRuntime::InteractionAvailable(marker))continue;
                const auto& pos=marker.position;
                if(!std::isfinite(pos.x)||!std::isfinite(pos.y)||!std::isfinite(pos.z))continue;
                if(regions.size()==Limit){truncated=true;break;}
                regions.push_back({pos.x,pos.y,pos.z,radii.trigger,radii.info});
            }
            if(truncated)break;
        }
    }
    RaiseEvent send=nullptr;std::string payload;
    {
        std::lock_guard lock(mutex);
        if(!raiseEvent||!consumerAvailable)return;
        const bool changed=ranges.json.empty()||ranges.query.ready!=query.ready||ranges.query.map!=query.map||
            ranges.query.minimap!=query.minimap||ranges.query.worldMap!=query.worldMap||
            ranges.truncated!=truncated||ranges.regions!=regions;
        ranges.query=query;ranges.sampledAt=now;
        if(!changed)return;
        ranges.regions=std::move(regions);ranges.truncated=truncated;
        ranges.json=EncodeRanges(query,ranges.regions,truncated,true);
        payload=ranges.json;send=raiseEvent;
    }
    if(send)send(EV_TAQUITO_RANGE_PREVIEW_STATE,const_cast<char*>(payload.c_str()));
}
void PathingState::Reply() {
    SendSnapshot(true);SendRanges();
}
void PathingState::Rebroadcast() { SendSnapshot(false);SendRanges(); }
PathingState::Diagnostics PathingState::GetDiagnostics() {
    std::lock_guard lock(mutex);
    return {raiseEvent!=nullptr,active,snapshotReady,revision,raisedEvents,receivedRequests,publishedPacks,readablePacks,builds,lastBuildMs,maxBuildMs};
}
std::string PathingState::GetSnapshot() {
    std::lock_guard lock(mutex);
    return lastJson;
}
void PathingState::Shutdown() {
    RaiseEvent send=nullptr;std::string payload,rangePayload;
    {
        std::lock_guard lock(mutex);
        if(!raiseEvent) return;
        jsonxx::Object root;
        if(consumerAvailable&&!lastBody.empty()&&root.parse(lastBody)) {
            root.import("active",jsonxx::Value(false));
            const auto body=root.json();
            if(body!=lastBody) {lastBody=body;++revision;lastJson=Encode(lastBody);}
        }
        send=consumerAvailable ? raiseEvent : nullptr;payload=lastJson;raiseEvent=nullptr;active=false;
        if(send&&!ranges.json.empty())rangePayload=EncodeRanges({}, {},false,false);
        ranges.json.clear();ranges.regions.clear();
        consumerAvailable=false;dirty=true;replyPending=false;
        if(!payload.empty()) ++raisedEvents;
    }
    if(send&&!payload.empty())send(EV_TAQUITO_PATHING_STATE,const_cast<char*>(payload.c_str()));
    if(send&&!rangePayload.empty())send(EV_TAQUITO_RANGE_PREVIEW_STATE,const_cast<char*>(rangePayload.c_str()));
}
