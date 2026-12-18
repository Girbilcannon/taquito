#include "AccountApi.h"
#include "AccountApiHttp.h"
#include "ApiKeyStorage.h"
#include "AddonLifetime.h"
#include "../TaquitoAPI.h"
#include <fstream>
#include <iomanip>
#include <sstream>
#include <locale>
#include <ctime>
#include "../third_party/jsonxx.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <thread>
#include <unordered_set>

namespace {
using Clock=std::chrono::steady_clock;
using Seconds=std::chrono::seconds;
using AccountApi::Snapshot;
using AccountApi::Phase;
struct Secret {std::string value;~Secret(){AccountApiHttp::Erase(value);}};
struct State {
    std::mutex mutex;
    std::condition_variable wake;
    std::thread worker;
    std::atomic<uint64_t> generation{0};
    bool enabled=false,stopping=true,busy=false,paused=false;
    unsigned failures=0;
    std::string key;
    std::filesystem::path logFile;
    Clock::time_point due{},earliest{};
    std::shared_ptr<const Snapshot> snapshot=std::make_shared<Snapshot>();
    ~State(){AccountApiHttp::Erase(key);}
};
AddonLifetime::Storage<State> storage;
auto& state=storage.Get();
// Called only by the API worker. Directory changes occur only after Shutdown joins it.
// Never pass keys, server strings, bodies, headers or account identifiers here.
void Log(const std::string& message) noexcept {
    if(state.logFile.empty()||AddonLifetime::ProcessTerminating())return;
    try {
        std::error_code ec;
        const auto size=std::filesystem::file_size(state.logFile,ec);
        if(!ec&&size>=512*1024) {
            auto backup=state.logFile;backup+=L".1";
            std::filesystem::remove(backup,ec);ec.clear();
            std::filesystem::rename(state.logFile,backup,ec);
            if(ec)return; // Never append without a bound if rotation fails.
        }
        const auto now=std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        std::tm utc{};
#ifdef _WIN32
        gmtime_s(&utc,&now);
#else
        gmtime_r(&now,&utc);
#endif
        std::ofstream file(state.logFile,std::ios::app);
        file.imbue(std::locale::classic());
        file<<std::put_time(&utc,"%Y-%m-%dT%H:%M:%SZ")<<" "<<message<<"\n";
    }catch(...){} // Diagnostics must never break progress refresh or unload.
}
template<class T> bool ParseApiJson(const std::string& body,T& value) {
    // Nexus/another addon may change the process C++ locale. JSON always uses
    // locale-independent numeric syntax; don't inherit separators/grouping.
    std::istringstream input(body);input.imbue(std::locale::classic());
    if(!value.parse(input))return false;
    input>>std::ws;return input.eof();
}
bool CleanText(const std::string& text,size_t limit) {
    return !text.empty()&&text.size()<=limit&&std::all_of(text.begin(),text.end(),[](unsigned char c){return c>=32&&c!=127;});
}
bool Integer(jsonxx::Number n,uint32_t& value) {
    if(!std::isfinite(n)||n<0||n>std::numeric_limits<uint32_t>::max()||std::floor(n)!=n)return false;
    value=static_cast<uint32_t>(n);return true;
}
bool OptionalInteger(const jsonxx::Object& obj,const char* name,std::optional<uint32_t>& out) {
    if(obj.has<jsonxx::Null>(name))return true;
    const auto found=obj.kv_map().find(name);if(found==obj.kv_map().end())return true;
    uint32_t value=0;if(!obj.has<jsonxx::Number>(name)||!Integer(obj.get<jsonxx::Number>(name),value))return false;
    out=value;return true;
}
bool Permissions(const std::string& body,std::vector<std::string>& result) {
    jsonxx::Object obj;if(!ParseApiJson(body,obj)||!obj.has<jsonxx::Array>("permissions"))return false;
    const auto& list=obj.get<jsonxx::Array>("permissions");if(list.size()>32)return false;
    for(unsigned i=0;i<list.size();++i){
        if(!list.has<jsonxx::String>(i))return false;
        const auto& permission=list.get<jsonxx::String>(i);if(!CleanText(permission,32))return false;
        result.push_back(permission);
    }
    std::sort(result.begin(),result.end());result.erase(std::unique(result.begin(),result.end()),result.end());return true;
}
bool Account(const std::string& body,std::string& id,std::string& name) {
    jsonxx::Object obj;if(!ParseApiJson(body,obj)||!obj.has<jsonxx::String>("id")||!obj.has<jsonxx::String>("name"))return false;
    id=obj.get<jsonxx::String>("id");name=obj.get<jsonxx::String>("name");
    return CleanText(id,128)&&CleanText(name,128);
}
bool Achievements(const std::string& body,std::unordered_map<uint32_t,AccountApi::Achievement>& result,
                  size_t* skippedOut=nullptr) {
    if(skippedOut)*skippedOut=0;
    jsonxx::Array list;
    if(!ParseApiJson(body,list)||list.size()>100000) {
        Log("parse endpoint=/v2/account/achievements error=invalid_json_or_array_limit");return false;
    }
    std::unordered_map<uint32_t,AccountApi::Achievement> parsed;
    std::unordered_set<uint32_t> seen;
    size_t rejected=0;
    for(unsigned i=0;i<list.size();++i) {
        uint32_t id=0;
        const auto reject=[&](const char* field,const char* reason){
            ++rejected;
            if(rejected<=12)Log("parse endpoint=/v2/account/achievements index="+std::to_string(i)+
                " achievement="+std::to_string(id)+" field="+field+" error="+reason);
        };
        if(!list.has<jsonxx::Object>(i)){reject("record","expected_object");continue;}
        const auto& obj=list.get<jsonxx::Object>(i);
        if(!obj.has<jsonxx::Number>("id")||!Integer(obj.get<jsonxx::Number>("id"),id)||!id) {
            reject("id","expected_positive_integer");continue;
        }
        // A duplicate is ambiguous: exclude this ID entirely instead of guessing
        // which completion state should hide the user's markers.
        if(!seen.insert(id).second){if(parsed.erase(id))++rejected;reject("id","duplicate_id");continue;}
        if(!obj.has<jsonxx::Boolean>("done")){reject("done","expected_boolean");continue;}
        AccountApi::Achievement value;value.done=obj.get<jsonxx::Boolean>("done");
        const char* bad=nullptr;
        if(!OptionalInteger(obj,"repeated",value.repeated))bad="repeated";
        else if(!OptionalInteger(obj,"current",value.current))bad="current";
        else if(!OptionalInteger(obj,"max",value.maximum))bad="max";
        if(bad){reject(bad,"expected_nonnegative_integer");continue;}
        if(obj.kv_map().contains("unlocked")) {
            if(!obj.has<jsonxx::Boolean>("unlocked")){reject("unlocked","expected_boolean");continue;}
            value.unlocked=obj.get<jsonxx::Boolean>("unlocked");
        }
        if(obj.kv_map().contains("bits")) {
            if(!obj.has<jsonxx::Array>("bits")){reject("bits","expected_array");continue;}
            const auto& bits=obj.get<jsonxx::Array>("bits");
            if(bits.size()>100000){reject("bits","array_limit");continue;}
            value.bits.reserve(bits.size());bool valid=true;
            for(unsigned b=0;b<bits.size();++b){
                uint32_t bit=0;
                if(!bits.has<jsonxx::Number>(b)||!Integer(bits.get<jsonxx::Number>(b),bit)){valid=false;break;}
                value.bits.push_back(bit);
            }
            if(!valid){reject("bits","expected_nonnegative_integer_bits");continue;}
            std::sort(value.bits.begin(),value.bits.end());value.bits.erase(std::unique(value.bits.begin(),value.bits.end()),value.bits.end());
        }
        parsed.emplace(id,std::move(value));
    }
    Log("parse endpoint=/v2/account/achievements records="+std::to_string(list.size())+
        " accepted="+std::to_string(parsed.size())+" rejected="+std::to_string(rejected));
    if(skippedOut)*skippedOut=rejected;
    // A malformed response never publishes a partial JSON document or clears
    // known progress. Valid entries in a complete array can still be used.
    if(list.size()&&!parsed.size())return false;
    result=std::move(parsed);return true;
}
bool Raids(const std::string& body,std::vector<std::string>& result) {
    jsonxx::Array list;if(!ParseApiJson(body,list)||list.size()>4096)return false;
    for(unsigned i=0;i<list.size();++i){
        if(!list.has<jsonxx::String>(i))return false;
        auto name=list.get<jsonxx::String>(i);if(!CleanText(name,128))return false;
        for(auto& c:name)if(c>='A'&&c<='Z')c+=32;
        result.push_back(std::move(name));
    }
    std::sort(result.begin(),result.end());result.erase(std::unique(result.begin(),result.end()),result.end());return true;
}
bool Has(const Snapshot& s,const char* permission){return std::find(s.permissions.begin(),s.permissions.end(),permission)!=s.permissions.end();}
std::string Error(const AccountApiHttp::Reply& reply) {
    if(reply.failure==AccountApiHttp::Failure::Unsupported)return "HTTPS unavailable on this build";
    if(reply.failure==AccountApiHttp::Failure::Timeout)return "API request timed out; retry scheduled";
    if(reply.failure==AccountApiHttp::Failure::TooLarge)return "API response exceeded size limit; see api.log";
    if(reply.failure!=AccountApiHttp::Failure::None)return "Connection unavailable";
    if(reply.status==200)return "Invalid API response";
    if(reply.status==401||reply.status==403)return "Key rejected or permission missing";
    if(reply.status==429)return "API rate limit; retry scheduled";
    return "API unavailable (HTTP "+std::to_string(reply.status)+")";
}
void ClearProgress(Snapshot& s) {
    s.achievements.clear();s.raids.clear();s.achievementsReady=false;s.raidsReady=false;
    s.achievementsAt={};s.raidsAt={};s.achievementStatus="Not connected";s.raidStatus="Not connected";
}
struct Outcome {Snapshot snapshot;bool failed=false;Seconds retry{0},cache{0};};
Outcome Query(const Secret& key,uint64_t generation,const Snapshot& previous) {
    Outcome out;out.snapshot=previous;auto& s=out.snapshot;
    s.busy=false;s.generation=generation;
    const auto fetch=[&](const wchar_t* path){
        // Diagnostic names are fixed ASCII endpoints, never arbitrary wide text.
        const std::wstring_view route(path);
        const std::string endpoint=route==L"/v2/tokeninfo" ? "/v2/tokeninfo" :
            route==L"/v2/account" ? "/v2/account" :
            route==L"/v2/account/achievements" ? "/v2/account/achievements" :
            route==L"/v2/account/raids" ? "/v2/account/raids" : "unknown";
        Log("request endpoint="+endpoint);
        const auto started=Clock::now();
        auto reply=AccountApiHttp::Fetch(path,key.value,state.generation,generation);
        Log("response endpoint="+endpoint+" http="+std::to_string(reply.status)+
            " transport="+std::to_string(static_cast<unsigned>(reply.failure))+" native_error="+std::to_string(reply.nativeError)+
            " duration_ms="+std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-started).count())+
            " bytes="+std::to_string(reply.body.size())+" retry_after_s="+std::to_string(reply.retryAfter.count())+
            " cache_s="+std::to_string(reply.maxAge.count()));
        out.retry=std::max(out.retry,reply.retryAfter);out.cache=std::max(out.cache,reply.maxAge);return reply;
    };
    const auto good=[](const AccountApiHttp::Reply& r){return r.failure==AccountApiHttp::Failure::None&&r.status==200;};
    auto token=fetch(L"/v2/tokeninfo");std::vector<std::string> permissions;
    if(!good(token)||!Permissions(token.body,permissions)) {
        Log("validation endpoint=/v2/tokeninfo error=transport_http_or_permissions_schema");
        out.failed=true;s.status=Error(token);
        if(token.status==401||token.status==403) {
            s.phase=Phase::InvalidKey;s.accountId.clear();s.accountName.clear();s.permissions.clear();s.validatedAt={};ClearProgress(s);
        }else s.phase=Phase::Unavailable;
        return out;
    }
    s.permissions=std::move(permissions);
    if(!Has(s,"account")) {
        s.phase=Phase::MissingPermissions;s.status="Missing permission: account";
        s.accountId.clear();s.accountName.clear();s.validatedAt={};ClearProgress(s);return out;
    }
    auto account=fetch(L"/v2/account");std::string id,name;
    if(!good(account)||!Account(account.body,id,name)) {
        Log("validation endpoint=/v2/account error=transport_http_or_account_schema");
        out.failed=true;s.status=Error(account);s.phase=Phase::Unavailable;
        if(account.status==401||account.status==403){s.phase=Phase::InvalidKey;s.accountId.clear();s.accountName.clear();s.validatedAt={};ClearProgress(s);}
        return out;
    }
    if(s.accountId!=id)ClearProgress(s);
    s.accountId=std::move(id);s.accountName=std::move(name);s.validatedAt=std::chrono::system_clock::now();
    if(!Has(s,"progression")) {
        s.phase=Phase::MissingPermissions;s.status="Missing permission: progression";ClearProgress(s);return out;
    }
    s.phase=Phase::Connected;s.status="Connected";
    auto achievements=fetch(L"/v2/account/achievements");
    std::unordered_map<uint32_t,AccountApi::Achievement> progress;
    size_t skipped=0;
    if(good(achievements)&&Achievements(achievements.body,progress,&skipped)) {
        s.achievements=std::move(progress);s.achievementsReady=true;s.achievementStatus=skipped?"Ready ("+std::to_string(skipped)+" records rejected; see api.log)":"Ready";
        if(skipped)out.failed=true;
        s.achievementsAt=std::chrono::system_clock::now();
    }else{
        out.failed=true;s.achievementStatus=Error(achievements);
        if(achievements.status==401||achievements.status==403){s.achievements.clear();s.achievementsReady=false;s.achievementsAt={};}
    }
    // A server rate limit applies to the request queue, not just one endpoint.
    if(achievements.status==429){s.status="API rate limit; retry scheduled";return out;}
    auto raids=fetch(L"/v2/account/raids");std::vector<std::string> completed;
    if(good(raids)&&Raids(raids.body,completed)) {
        Log("parse endpoint=/v2/account/raids accepted="+std::to_string(completed.size()));
        s.raids=std::move(completed);s.raidsReady=true;s.raidStatus="Ready";s.raidsAt=std::chrono::system_clock::now();
    }else{
        Log("validation endpoint=/v2/account/raids error=transport_http_or_raid_schema");
        out.failed=true;s.raidStatus=Error(raids);
        if(raids.status==401||raids.status==403){s.raids.clear();s.raidsReady=false;s.raidsAt={};}
    }
    if(out.failed)s.status="Connected; progress refresh incomplete";
    return out;
}
void Run() {
    Log("session Taquito=" TAQUITO_VERSION " transport=0:none,1:cancelled,2:network,3:unsupported,4:timeout,5:response_limit");
    std::unique_lock lock(state.mutex);
    while(!state.stopping) {
        if(state.key.empty()){state.wake.wait(lock,[&]{return state.stopping||!state.key.empty();});continue;}
        if(state.paused){state.wake.wait(lock,[&]{return state.stopping||!state.paused;});continue;}
        if(Clock::now()<state.due){state.wake.wait_until(lock,state.due);continue;}
        const auto generation=state.generation.load(std::memory_order_acquire);
        Secret key;key.value=state.key;const auto previous=state.snapshot;
        state.busy=true;
        auto busy=std::make_shared<Snapshot>(*previous);busy->busy=true;
        busy->status=previous->accountId.empty()?"Connecting":"Refreshing";state.snapshot=std::move(busy);
        lock.unlock();
        Outcome outcome;
        try{outcome=Query(key,generation,*previous);}catch(...){
            outcome.snapshot=*previous;outcome.snapshot.busy=false;outcome.snapshot.phase=Phase::Unavailable;
            Log("refresh error=processing_exception");
            outcome.snapshot.status="API response could not be processed";outcome.failed=true;
        }
        AccountApiHttp::Erase(key.value);
        lock.lock();
        if(state.stopping)return;
        // SetKey has already cleared the published old account. Discard all late results.
        if(generation!=state.generation.load(std::memory_order_acquire))continue;
        state.failures=outcome.failed?std::min(state.failures+1,5u):0;
        const auto delay=outcome.failed?Seconds(std::min(60u<<(state.failures-1),900u)):Seconds(300);
        const auto nextDelay=std::max({delay,outcome.retry,outcome.cache});
        // Only the worker writes diagnostics; release the state lock during disk I/O.
        lock.unlock();
        Log("refresh result="+std::string(outcome.failed?"incomplete":"ready")+" next_retry_s="+std::to_string(nextDelay.count()));
        lock.lock();
        if(state.stopping)return;
        if(generation!=state.generation.load(std::memory_order_acquire))continue;
        state.busy=false;
        state.due=Clock::now()+nextDelay;
        state.earliest=Clock::now()+std::max({Seconds(30),outcome.retry,outcome.cache});
        // Confirmed invalid keys/missing immutable key scopes cannot fix themselves.
        // Wait for a replacement key or an explicit Refresh instead of polling forever.
        state.paused=outcome.snapshot.phase==Phase::InvalidKey||outcome.snapshot.phase==Phase::MissingPermissions;
        outcome.snapshot.revision=previous->revision+1;
        state.snapshot=std::make_shared<Snapshot>(std::move(outcome.snapshot));
    }
}
}

void AccountApi::Initialize(const std::filesystem::path& directory) {
    Shutdown();
    state.logFile=directory.empty()?std::filesystem::path{}:directory/"api.log";
    {std::lock_guard lock(state.mutex);state.enabled=true;state.stopping=false;state.failures=0;state.paused=false;}
    SetKey(ApiKeyStorage::CopyKey());
}
void AccountApi::Shutdown() {
    {std::lock_guard lock(state.mutex);state.enabled=false;state.stopping=true;state.generation.fetch_add(1,std::memory_order_acq_rel);AccountApiHttp::Erase(state.key);}
    state.wake.notify_all();if(state.worker.joinable())state.worker.join();
    std::lock_guard lock(state.mutex);state.busy=false;state.snapshot=std::make_shared<Snapshot>();
}
void AccountApi::SetKey(std::string key) {
    Secret secret;secret.value=key;AccountApiHttp::Erase(key);
    std::lock_guard lock(state.mutex);if(!state.enabled)return;
    const auto generation=state.generation.fetch_add(1,std::memory_order_acq_rel)+1;
    AccountApiHttp::Erase(state.key);state.busy=false;state.failures=0;state.paused=false;
    auto next=std::make_shared<Snapshot>();next->generation=generation;next->revision=state.snapshot->revision+1;
    const bool valid=secret.value.size()<=511&&std::all_of(secret.value.begin(),secret.value.end(),[](unsigned char c){return c>=33&&c<=126;});
    if(!secret.value.empty()&&valid) {
        state.key=secret.value;state.due=Clock::now();state.earliest={};
        next->phase=Phase::Connecting;next->busy=true;next->status="Connecting";
        if(!state.worker.joinable())state.worker=std::thread(Run);
    }else if(!secret.value.empty()){next->phase=Phase::InvalidKey;next->status="Invalid key format";}
    state.snapshot=std::move(next);state.wake.notify_all();
}
bool AccountApi::CanRefresh() {
    std::lock_guard lock(state.mutex);
    return state.enabled&&!state.stopping&&!state.key.empty()&&!state.busy&&!state.snapshot->busy&&Clock::now()>=state.earliest;
}
bool AccountApi::Refresh() {
    std::lock_guard lock(state.mutex);
    if(!state.enabled||state.stopping||state.key.empty()||state.busy||state.snapshot->busy||Clock::now()<state.earliest)return false;
    state.due=Clock::now();state.earliest=state.due+Seconds(30);state.paused=false;state.wake.notify_all();return true;
}
std::shared_ptr<const AccountApi::Snapshot> AccountApi::GetSnapshot(){std::lock_guard lock(state.mutex);return state.snapshot;}
