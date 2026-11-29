#include "AchievementRuntime.h"
#include "AccountApi.h"
#include "AddonLifetime.h"
#include <algorithm>
#include <compare>
#include <unordered_map>
#include <utility>

namespace {
struct Rule {
    uint32_t id=0;int32_t bit=-1;
    auto operator<=>(const Rule&)const=default;
};
struct State {
    std::shared_ptr<const AccountApi::Snapshot> account;
    std::vector<TacoPack::Category*> roots,complete;
    std::unordered_map<const TacoPack::Category*,std::vector<Rule>> direct;
    // Entity-local provisional activation, matching Pathing's _triggered flag.
    // Cleared before pack pointers are replaced; never serialized as official API progress.
    std::unordered_map<const TacoPack::Marker*,Rule> pending;
    std::unordered_map<TacoPack::Category*,Rule> activated;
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
bool Covered(Rule item,Rule activated){return item.id==activated.id&&(activated.bit<0||item.bit==activated.bit);}
bool Compatible(const TacoPack::Category& category,Rule rule) {
    if(category.ownAchievementRule&&category.style.achievementId&&!Covered(Effective(category.style),rule))return false;
    if(const auto found=state.direct.find(&category);found!=state.direct.end())for(auto item:found->second)if(!Covered(item,rule))return false;
    for(const auto& child:category.children)if(!Compatible(*child,rule))return false;
    return true;
}
TacoPack::Category* ActivationTarget(const TacoPack::Marker& marker) {
    const auto rule=Effective(marker.style);auto* direct=marker.category;
    if(!direct)return nullptr;
    for(auto* category=direct;category;category=category->parent) {
        const bool owns=rule.bit>=0?category->ownAchievementBit:category->ownAchievementId;
        if(owns&&Effective(category->style)==rule&&!category->separator&&Compatible(*category,rule))return category;
    }
    // A per-POI rule may have no owning category attribute. Only disable its
    // direct category when everything below it belongs to the same objective.
    return !direct->separator&&Compatible(*direct,rule)?direct:nullptr;
}
void ClearActivated(){for(const auto& [category,rule]:state.activated)category->achievementActivated=false;state.activated.clear();}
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
void AchievementRuntime::Clear(){for(auto* category:state.complete)category->achievementComplete=false;ClearActivated();state.account.reset();state.roots.clear();state.complete.clear();state.direct.clear();state.pending.clear();state.markers=state.trails=0;state.resetContact=false;}
void AchievementRuntime::Load(const std::vector<TacoPack::Pack>& packs) {
    Clear();state.account=AccountApi::GetSnapshot();
    for(const auto& pack:packs) {
        for(const auto& root:pack.root.children)state.roots.push_back(root.get());
        for(const auto& marker:pack.markers)if(marker.category){state.direct[marker.category].push_back(Effective(marker.style));state.markers+=marker.style.achievementId!=0;}
        for(const auto& trail:pack.trails)if(trail.category){state.direct[trail.category].push_back(Effective(trail.style));state.trails+=trail.style.achievementId!=0;}
    }
    // Many thousands of assets share a category rule. Evaluate each distinct rule
    // once per category/API revision rather than rescanning trails on every click.
    for(auto& [category,rules]:state.direct) {
        std::sort(rules.begin(),rules.end());rules.erase(std::unique(rules.begin(),rules.end()),rules.end());
    }
    Rebuild();
}
bool AchievementRuntime::Update() {
    const bool reset=std::exchange(state.resetContact,false);
    auto next=AccountApi::GetSnapshot();
    if(state.account&&state.account->generation==next->generation&&state.account->revision==next->revision)return reset;
    const bool changed=state.account&&(state.account->generation!=next->generation||state.account->accountId!=next->accountId);
    const bool contactChanged=!state.account||changed||!SameProgress(*state.account,*next);
    if(changed){state.pending.clear();ClearActivated();}
    state.account=std::move(next);
    for(auto it=state.pending.begin();it!=state.pending.end();) {
        if(Complete(it->second))it=state.pending.erase(it);else ++it;
    }
    for(auto it=state.activated.begin();it!=state.activated.end();) {
        if(Complete(it->second)){it->first->achievementActivated=false;it=state.activated.erase(it);}else ++it;
    }
    Rebuild();return reset||contactChanged;
}
bool AchievementRuntime::OfficialHidden(const TacoPack::Style& style){return Complete(Effective(style));}
bool AchievementRuntime::Hidden(const TacoPack::Marker& marker){return Complete(Effective(marker.style))||state.pending.contains(&marker);}
bool AchievementRuntime::Hidden(const TacoPack::Trail& trail){return Complete(Effective(trail.style));}
bool AchievementRuntime::Activate(const TacoPack::Marker& marker) {
    if(!marker.style.achievementId||Complete(Effective(marker.style))||!state.pending.emplace(&marker,Effective(marker.style)).second)return false;
    if(auto* category=ActivationTarget(marker)){state.activated[category]=Effective(marker.style);category->achievementActivated=true;}
    return true;
}
void AchievementRuntime::ResetTemporary(){state.pending.clear();ClearActivated();state.resetContact=true;}
bool AchievementRuntime::ApplyCompletedSelections() {
    bool changed=false;for(auto* category:state.complete)if(category->visible){category->visible=false;changed=true;}
    for(const auto& [category,rule]:state.activated)if(category->visible){category->visible=false;changed=true;}
    return changed;
}
AchievementRuntime::Diagnostics AchievementRuntime::GetDiagnostics(){return {state.markers,state.trails,state.pending.size(),state.complete.size()};}
