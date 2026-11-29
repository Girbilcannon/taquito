#include "MenuState.h"
#include "AddonLifetime.h"
#include "AppSettings.h"
#include "../third_party/jsonxx.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <map>

namespace {
using Choices=std::map<std::string,std::map<std::string,bool>>;
struct State {
    Choices choices;
    std::filesystem::path file;
    std::string pack,status;
    bool writable=true,dirty=false,scrollSaved=false,viewReady=false;
    float scroll=0;
    uint32_t window=0;
    int lastFrame=-100,restoreFrames=0;
    std::chrono::steady_clock::time_point due{};
};
AddonLifetime::Storage<State> storage;
auto& state=storage.Get();
void Dirty(){if(!state.dirty){state.dirty=true;state.due=std::chrono::steady_clock::now()+std::chrono::milliseconds(500);}}
bool Text(const std::string& value,size_t limit){return !value.empty()&&value.size()<=limit&&std::all_of(value.begin(),value.end(),[](unsigned char c){return c>=32&&c!=127;});}
void Save() {
    if(!state.dirty||!state.writable||state.file.empty())return;
    AppSettings::QueueSerializedSave(state.file,[choices=state.choices,scroll=state.scroll,saved=state.scrollSaved]{
        jsonxx::Object root,packs;
        for(const auto& [file,nodes]:choices){jsonxx::Object entries;for(const auto& [key,value]:nodes)entries.import(key,jsonxx::Value(value));packs.import(file,jsonxx::Value(entries));}
        root.import("schema",jsonxx::Value(1));root.import("packs",jsonxx::Value(packs));
        if(saved)root.import("scroll",jsonxx::Value(scroll));
        return root.json();
    },4*1024*1024,true);
    state.dirty=false;
}
}
void MenuState::Initialize(const std::filesystem::path& directory) {
    state=State{};state.file=directory/"quick-menu-state.json";
    std::error_code error;const bool exists=std::filesystem::exists(state.file,error);
    if(!exists&&!error)return;
    const auto fail=[](){state.choices.clear();state.scrollSaved=false;state.writable=false;state.status="Quick Menu layout could not be read; existing layout file preserved.";};
    if(error){fail();return;}
    const auto bytes=std::filesystem::file_size(state.file,error);if(error||bytes>4*1024*1024){fail();return;}
    std::ifstream input(state.file,std::ios::binary);jsonxx::Object root;
    if(!input||!root.parse(input)||!root.has<jsonxx::Number>("schema")||root.get<jsonxx::Number>("schema")!=1||!root.has<jsonxx::Object>("packs")){fail();return;}
    const auto& packs=root.get<jsonxx::Object>("packs");if(packs.kv_map().size()>2000){fail();return;}
    size_t count=0;
    for(const auto& [file,nodes]:packs.kv_map()) {
        if(!Text(file,512)||!nodes->is<jsonxx::Object>()){fail();return;}
        for(const auto& [key,value]:nodes->get<jsonxx::Object>().kv_map()) {
            if(++count>100000||!Text(key,4096)||!value->is<jsonxx::Boolean>()){fail();return;}
            state.choices[file][key]=value->get<jsonxx::Boolean>();
        }
    }
    if(root.kv_map().contains("scroll")){
        if(!root.has<jsonxx::Number>("scroll")){fail();return;}
        const auto scroll=root.get<jsonxx::Number>("scroll");
        if(!std::isfinite(scroll)||scroll<0||scroll>10000000){fail();return;}
        state.scroll=static_cast<float>(scroll);state.scrollSaved=true;
    }
}
void MenuState::Shutdown(){Save();state=State{};}
void MenuState::Tick(){if(state.dirty&&std::chrono::steady_clock::now()>=state.due)Save();}
MenuState::PackScope::PackScope(const std::filesystem::path& pack):previous_(state.pack){
    const auto file=pack.filename().u8string();state.pack.assign(reinterpret_cast<const char*>(file.data()),file.size());
    for(auto& c:state.pack)if(c>='A'&&c<='Z')c+=('a'-'A');
}
MenuState::PackScope::~PackScope(){state.pack=std::move(previous_);}
std::optional<bool> MenuState::Expanded(const std::string& category){
    const auto pack=state.choices.find(state.pack);if(pack==state.choices.end())return {};
    const auto node=pack->second.find(category);if(node==pack->second.end())return {};return node->second;
}
void MenuState::Observe(const std::string& category,bool expanded){
    if(state.pack.empty()||!Text(category,4096))return;
    auto& nodes=state.choices[state.pack];const auto found=nodes.find(category);
    // An untouched default-collapsed node needs no entry. Explicit collapse of a
    // saved/open node is still recorded, and descendants remain remembered.
    if(found==nodes.end()&&!expanded)return;
    if(found!=nodes.end()&&found->second==expanded)return;
    nodes[category]=expanded;Dirty();
}
std::optional<float> MenuState::BeginView(uint32_t window,int frame,bool ready){
    if(!ready){state.viewReady=false;return {};}
    if(!state.viewReady||state.window!=window||frame!=state.lastFrame+1)state.restoreFrames=state.scrollSaved?3:0;
    state.window=window;state.lastFrame=frame;state.viewReady=true;
    if(state.restoreFrames)return state.scroll;
    return {};
}
void MenuState::EndView(float scroll){
    if(!state.viewReady)return;
    if(state.restoreFrames){--state.restoreFrames;return;}
    if(!std::isfinite(scroll)||scroll<0||scroll>10000000)return;
    if(!state.scrollSaved||std::abs(state.scroll-scroll)>.5f){state.scroll=scroll;state.scrollSaved=true;Dirty();}
}
std::string MenuState::Status(){
    if(!state.status.empty())return state.status;
    if(!state.file.empty()&&AppSettings::SaveFailed(state.file))return "Quick Menu layout could not be saved; current session remains usable.";
    return {};
}
