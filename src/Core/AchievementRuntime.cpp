#include "AchievementRuntime.h"
#include "AccountApi.h"
#include "AddonLifetime.h"
#include <algorithm>
#include <compare>
#include <map>
#include <set>
#include <unordered_map>
#include <utility>

namespace {
struct Rule {
    uint32_t id=0;int32_t bit=-1;
    auto operator<=>(const Rule&)const=default;
};
struct Collection {
    TacoPack::Category* category=nullptr;
    std::vector<Rule> bits;
    size_t remaining=0;
};
using DirectRules=std::unordered_map<const TacoPack::Category*,std::vector<Rule>>;
struct State {
    std::shared_ptr<const AccountApi::Snapshot> account;
    std::vector<TacoPack::Category*> roots,complete;
    DirectRules direct;
    // Whole-ID triggers are entity-local, as in Pathing. They are never proof
    // that an achievement/collection category has been completed.
    std::unordered_map<const TacoPack::Marker*,Rule> pending;
    // An explicit bit identifies an objective, including duplicate representations
    // of it. Do not synthesize bits from marker counts, GUIDs or API current/max.
    std::set<Rule> pendingBits;
    std::vector<Collection> collections;
    std::map<Rule,std::vector<size_t>> collectionsByBit;
    std::vector<TacoPack::Category*> activated;
    size_t markers=0,trails=0;
    bool resetContact=false;
};
AddonLifetime::Storage<State> storage;
auto& state=storage.Get();
bool Complete(Rule rule) {
    if(!rule.id||!state.account||!state.account->achievementsReady)return false;
    const auto found=state.account->achievements.find(rule.id);
    if(found==state.account->achievements.end())return false;
    const auto& progress=found->second;
    if(progress.done&&!progress.repeated.has_value())return true;
    return rule.bit>=0&&std::binary_search(progress.bits.begin(),progress.bits.end(),static_cast<uint32_t>(rule.bit));
}
Rule Effective(const TacoPack::Style& style){return {style.achievementId,style.achievementBit};}
bool LocalBit(Rule rule){return rule.id&&rule.bit>=0&&state.pendingBits.contains(rule);}
void ClearActivated(){for(auto* category:state.activated)category->achievementActivated=false;state.activated.clear();}
struct Summary {bool all=true,achievement=false;};
Summary Branch(TacoPack::Category& category) {
    Summary result;
    if(category.ownAchievementRule&&category.style.achievementId) {
        result.achievement=true;result.all=Complete(Effective(category.style));
    }
    if(const auto found=state.direct.find(&category);found!=state.direct.end())for(auto rule:found->second) {
        result.achievement|=rule.id!=0;result.all&=Complete(rule);
    }
    for(auto& child:category.children) {
        const auto below=Branch(*child);result.all&=below.all;result.achievement|=below.achievement;
    }
    if(result.all&&result.achievement&&!category.separator){category.achievementComplete=true;state.complete.push_back(&category);}
    return result;
}
void Rebuild() {
    for(auto* category:state.complete)category->achievementComplete=false;
    state.complete.clear();for(auto* root:state.roots)Branch(*root);
}
void ActivateCollection(Collection& collection) {
    if(!collection.remaining&&!collection.category->achievementComplete&&!collection.category->achievementActivated) {
        collection.category->achievementActivated=true;state.activated.push_back(collection.category);
    }
}
void RefreshCollections() {
    ClearActivated();
    for(auto& collection:state.collections) {
        collection.remaining=0;
        for(auto rule:collection.bits)collection.remaining+=!Complete(rule)&&!LocalBit(rule);
        ActivateCollection(collection);
    }
}
// A local collection is a pure, explicitly bit-addressed branch for one
// achievement. Whole-ID category headings and whole-ID route trails may wrap
// the bits, but an unaddressed marker, unrelated asset/achievement or unresolved
// explicit child objective prevents inferring completion of that ancestor.
struct BitSummary {
    bool safe=true;
    uint32_t id=0;
    std::vector<Rule> bits;
    void Add(Rule rule,bool requireBit) {
        if(!rule.id){safe=false;return;}
        if(id&&id!=rule.id)safe=false;
        if(!id)id=rule.id;
        if(rule.bit>=0)bits.push_back(rule);
        else if(requireBit)safe=false;
    }
};
BitSummary BuildCollections(TacoPack::Category& category,const DirectRules& markers,const DirectRules& trails) {
    BitSummary summary;
    if(category.ownAchievementRule&&category.style.achievementId)summary.Add(Effective(category.style),false);
    if(const auto found=markers.find(&category);found!=markers.end())for(auto rule:found->second)summary.Add(rule,true);
    if(const auto found=trails.find(&category);found!=trails.end())for(auto rule:found->second)summary.Add(rule,false);
    for(auto& child:category.children) {
        const auto below=BuildCollections(*child,markers,trails);
        summary.safe&=below.safe;
        if(below.id){if(summary.id&&summary.id!=below.id)summary.safe=false;if(!summary.id)summary.id=below.id;}
        summary.bits.insert(summary.bits.end(),below.bits.begin(),below.bits.end());
    }
    std::sort(summary.bits.begin(),summary.bits.end());
    summary.bits.erase(std::unique(summary.bits.begin(),summary.bits.end()),summary.bits.end());
    // A separate whole-ID child with no identified bits is still an unknown
    // requirement, even if a sibling has usable bit IDs.
    if(summary.id&&summary.bits.empty()&&category.ownAchievementRule&&category.style.achievementId)summary.safe=false;
    if(summary.safe&&!summary.bits.empty()&&!category.separator) {
        const auto index=state.collections.size();
        state.collections.push_back({&category,summary.bits,0});
        for(auto rule:summary.bits)state.collectionsByBit[rule].push_back(index);
    }
    return summary;
}
bool SameProgress(const AccountApi::Snapshot& a,const AccountApi::Snapshot& b) {
    if(a.achievementsReady!=b.achievementsReady||a.achievements.size()!=b.achievements.size())return false;
    for(const auto& [id,p]:a.achievements) {
        const auto found=b.achievements.find(id);if(found==b.achievements.end())return false;
        const auto& q=found->second;
        if((p.done&&!p.repeated.has_value())!=(q.done&&!q.repeated.has_value())||p.bits!=q.bits)return false;
    }
    return true;
}
}
void AchievementRuntime::Clear(){for(auto* category:state.complete)category->achievementComplete=false;ClearActivated();state.account.reset();state.roots.clear();state.complete.clear();state.direct.clear();state.pending.clear();state.pendingBits.clear();state.collections.clear();state.collectionsByBit.clear();state.markers=state.trails=0;state.resetContact=false;}
void AchievementRuntime::Load(const std::vector<TacoPack::Pack>& packs) {
    Clear();state.account=AccountApi::GetSnapshot();
    DirectRules markers,trails;
    for(const auto& pack:packs) {
        for(const auto& root:pack.root.children)state.roots.push_back(root.get());
        for(const auto& marker:pack.markers)if(marker.category){const auto rule=Effective(marker.style);state.direct[marker.category].push_back(rule);markers[marker.category].push_back(rule);state.markers+=rule.id!=0;}
        for(const auto& trail:pack.trails)if(trail.category){const auto rule=Effective(trail.style);state.direct[trail.category].push_back(rule);trails[trail.category].push_back(rule);state.trails+=rule.id!=0;}
    }
    // Deduplicate category rules once. Neither ordinary frames nor preset clicks
    // rescan assets/points to infer a collection's requirements.
    for(auto* rules:{&state.direct,&markers,&trails})for(auto& [category,values]:*rules) {
        std::sort(values.begin(),values.end());values.erase(std::unique(values.begin(),values.end()),values.end());
    }
    for(auto* root:state.roots)BuildCollections(*root,markers,trails);
    Rebuild();RefreshCollections();
}
bool AchievementRuntime::Update() {
    const bool reset=std::exchange(state.resetContact,false);
    auto next=AccountApi::GetSnapshot();
    if(state.account&&state.account->generation==next->generation&&state.account->revision==next->revision)return reset;
    const bool changed=state.account&&(state.account->generation!=next->generation||state.account->accountId!=next->accountId);
    const bool contactChanged=!state.account||changed||!SameProgress(*state.account,*next);
    if(changed){state.pending.clear();state.pendingBits.clear();ClearActivated();}
    state.account=std::move(next);
    for(auto it=state.pending.begin();it!=state.pending.end();) {
        if(Complete(it->second))it=state.pending.erase(it);else ++it;
    }
    for(auto it=state.pendingBits.begin();it!=state.pendingBits.end();) {
        if(Complete(*it))it=state.pendingBits.erase(it);else ++it;
    }
    Rebuild();RefreshCollections();return reset||contactChanged;
}
bool AchievementRuntime::OfficialHidden(const TacoPack::Style& style){return Complete(Effective(style));}
bool AchievementRuntime::Hidden(const TacoPack::Marker& marker){const auto rule=Effective(marker.style);return Complete(rule)||LocalBit(rule)||state.pending.contains(&marker);}
bool AchievementRuntime::Hidden(const TacoPack::Trail& trail){const auto rule=Effective(trail.style);return Complete(rule)||LocalBit(rule);}
bool AchievementRuntime::Activate(const TacoPack::Marker& marker) {
    const auto rule=Effective(marker.style);
    if(!rule.id||Complete(rule)||LocalBit(rule)||!state.pending.emplace(&marker,rule).second)return false;
    if(rule.bit>=0&&state.pendingBits.insert(rule).second) {
        if(const auto found=state.collectionsByBit.find(rule);found!=state.collectionsByBit.end())for(auto index:found->second) {
            auto& collection=state.collections[index];if(collection.remaining)--collection.remaining;
            ActivateCollection(collection);
        }
    }
    return true;
}
void AchievementRuntime::ResetTemporary(){state.pending.clear();state.pendingBits.clear();RefreshCollections();state.resetContact=true;}
bool AchievementRuntime::ApplyCompletedSelections() {
    bool changed=false;for(auto* category:state.complete)if(category->visible){category->visible=false;changed=true;}
    for(auto* category:state.activated)if(category->visible){category->visible=false;changed=true;}
    return changed;
}
AchievementRuntime::Diagnostics AchievementRuntime::GetDiagnostics(){return {state.markers,state.trails,state.pending.size(),state.complete.size(),state.pendingBits.size(),state.collections.size()};}
