#include "../Core/PieUIBridge.h"
#include "SettingsWindow.h"
#include "QuickMenu.h"
#include "PackBrowserWindow.h"
#include "../Core/Presets.h"
#include "OverlayRenderer.h"
#include "../Core/AppRuntime.h"
#include "../Core/AppSettings.h"
#include "../Core/ApiKeyStorage.h"
#include "../Core/AccountApi.h"
#include "../Core/AchievementRuntime.h"
#include "../Core/MapNames.h"
#include "../Core/MenuState.h"
#include "../Core/PathingState.h"
#include "../Core/OnlinePacks.h"
#include "../Core/AttributeRuntime.h"
#include "../Core/CheckpointRuntime.h"
#include "../TaquitoAPI.h"
#include "../imgui/imgui.h"
#include "../imgui/imgui_internal.h"
#include <Windows.h>
#include <shellapi.h>
#include <cmath>
#include <cfloat>
#include <array>
#include <algorithm>
#include <ctime>

#pragma comment(lib, "shell32.lib")

namespace {
bool shown=false;
bool resetDiagnostics=true;
std::array<char,512> apiKeyDraft{};
bool apiKeyDraftReady=false;
ImGuiID apiKeyWidget=0;
void ClearApiKeyDraft() {
    SecureZeroMemory(apiKeyDraft.data(),apiKeyDraft.size());
    // ImGui keeps its own edit/undo buffers after an input loses focus.
    // Wipe only this widget's state; never disturb another addon's input.
    if(auto* context=ImGui::GetCurrentContext();context && apiKeyWidget && context->InputTextState.ID==apiKeyWidget) {
        auto& edit=context->InputTextState;
        if(edit.TextW.Data)SecureZeroMemory(edit.TextW.Data,static_cast<size_t>(edit.TextW.Capacity)*sizeof(ImWchar));
        if(edit.TextA.Data)SecureZeroMemory(edit.TextA.Data,static_cast<size_t>(edit.TextA.Capacity));
        if(edit.InitialTextA.Data)SecureZeroMemory(edit.InitialTextA.Data,static_cast<size_t>(edit.InitialTextA.Capacity));
        SecureZeroMemory(&edit.Stb,sizeof(edit.Stb));
        if(context->ActiveId==apiKeyWidget)ImGui::ClearActiveID();
        edit.ClearFreeMemory();edit.ID=0;
    }
    apiKeyWidget=0;
    apiKeyDraftReady=false;
}
void LoadApiKeyDraft() {
    ClearApiKeyDraft();
    // A replacement field never copies the saved secret into ImGui's edit/undo buffers.
    apiKeyDraftReady=true;
}
void ApiUpdatedAt(const char* label,std::chrono::system_clock::time_point time) {
    if(time==std::chrono::system_clock::time_point{})return;
    const auto raw=std::chrono::system_clock::to_time_t(time);
    std::tm utc{};
    if(gmtime_s(&utc,&raw)!=0)return;
    char text[32]{};std::strftime(text,sizeof(text),"%Y-%m-%d %H:%M:%S UTC",&utc);
    ImGui::TextDisabled("%s: %s",label,text);
}
void RenderApiKeySettings() {
    if(!ImGui::CollapsingHeader("API Connection")) {
        if(apiKeyDraftReady)ClearApiKeyDraft();
        return;
    }
    if(!apiKeyDraftReady)LoadApiKeyDraft();
    // Reserved provider switch: never persisted or enabled before Keychain exists.
    bool useKeychain=false;
    ImGui::PushItemFlag(ImGuiItemFlags_Disabled,true);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*.5f);
    ImGui::Checkbox("Use API Keyring addon",&useKeychain);
    ImGui::PopStyleVar();ImGui::PopItemFlag();
    ImGui::SameLine();ImGui::TextDisabled("(not yet available)");
    ImGui::SetNextItemWidth(-1);
    apiKeyWidget=ImGui::GetID("##TaquitoApiKey");
    ImGui::InputTextWithHint("##TaquitoApiKey",ApiKeyStorage::HasKey()?"Replacement API key":"API key",apiKeyDraft.data(),apiKeyDraft.size(),ImGuiInputTextFlags_Password);
    if(ImGui::Button("Save and connect##TaquitoApiKey")) {
        if(ApiKeyStorage::Save(apiKeyDraft.data())) {
            AccountApi::SetKey(ApiKeyStorage::CopyKey());LoadApiKeyDraft();
        }
    }
    ImGui::SameLine();
    if(ImGui::Button("Remove##TaquitoApiKey")) {
        if(ApiKeyStorage::Remove()){AccountApi::SetKey({});ClearApiKeyDraft();}
    }
    ImGui::SameLine();
    const bool canRefresh=AccountApi::CanRefresh();
    if(!canRefresh){ImGui::PushItemFlag(ImGuiItemFlags_Disabled,true);ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*.5f);}
    if(ImGui::Button("Refresh##TaquitoApi"))AccountApi::Refresh();
    if(!canRefresh){ImGui::PopStyleVar();ImGui::PopItemFlag();}
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Refreshes in the background. Requests respect API cache/rate limits and a minimum 30-second manual interval. Automatic checks normally run every five minutes.");
    if(!ApiKeyStorage::Status().empty())ImGui::TextWrapped("%s",ApiKeyStorage::Status().c_str());
    const auto api=AccountApi::GetSnapshot();
    ImGui::TextWrapped("Status: %s%s",api->status.c_str(),api->busy?"...":"");
    if(!api->accountName.empty())ImGui::TextWrapped("Key account: %s",api->accountName.c_str());
    if(!api->permissions.empty()) {
        std::string permissions;for(const auto& value:api->permissions){if(!permissions.empty())permissions+=", ";permissions+=value;}
        ImGui::TextWrapped("Permissions: %s",permissions.c_str());
    }
    if(api->phase==AccountApi::Phase::MissingPermissions)ImGui::TextDisabled("Required: account, progression");
    if(!api->accountId.empty()) {
        ImGui::TextWrapped("Achievements: %s (%zu records)",api->achievementStatus.c_str(),api->achievements.size());
        ApiUpdatedAt("Last achievement update",api->achievementsAt);
        ImGui::TextWrapped("Raids: %s (%zu encounters)",api->raidStatus.c_str(),api->raids.size());
        ApiUpdatedAt("Last raid update",api->raidsAt);
    }
    if(ImGui::Button("Reset temporary achievement activations"))AchievementRuntime::ResetTemporary();
    if(ImGui::IsItemHovered())ImGui::SetTooltip("Clears local activation locks. Re-enable unchecked categories manually. API-confirmed completion still applies.");
    ImGui::Spacing();
}
}
void SettingsWindow::Open() { shown=true; resetDiagnostics=true; ClearApiKeyDraft(); }
void SettingsWindow::Close() { shown=false; ClearApiKeyDraft(); }
void SettingsWindow::Render(const std::vector<TacoPack::Pack>& packs, const Renderer& renderer,
                            bool loading, void (*reload)(), void (*save)()) {
    if(!shown) {if(apiKeyDraftReady)ClearApiKeyDraft();return;}
    ImGui::SetNextWindowSize({620,440},ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints({520,320},{FLT_MAX,FLT_MAX});
    if(!ImGui::Begin("Taquito Settings##Taquito",&shown)) {
        if(!shown)ClearApiKeyDraft();
        ImGui::End(); return;
    }
    const auto& folder=AppRuntime::GetPacksDirectory();
    auto& settings=AppSettings::Get();
    bool changed=false;
    ImGui::TextDisabled("Taquito " TAQUITO_VERSION);
    ImGui::Spacing();
    if(!Presets::Status().empty())ImGui::TextWrapped("%s",Presets::Status().c_str());
    if(ImGui::CollapsingHeader("Display",ImGuiTreeNodeFlags_DefaultOpen)) {
        const bool depthAvailable=QuickMenu::GoodRenderAvailable();
        if(!depthAvailable) { ImGui::PushItemFlag(ImGuiItemFlags_Disabled,true); ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*.5f); }
        changed |= ImGui::Checkbox("Terrain occlusion (Good Render)",&settings.goodRenderDepth);
        if(!depthAvailable) { ImGui::PopStyleVar(); ImGui::PopItemFlag(); }
        changed |= ImGui::Checkbox("Rendering enabled",&settings.renderingEnabled);
        changed |= ImGui::Checkbox("DPI scaling for maps",&settings.mapDpiScaling);
        if(ImGui::IsItemHovered())ImGui::SetTooltip("Match GW2's DPI Scaling option. Enabled uses the game window's DPI for both native maps. Disable here if DPI Scaling is off in GW2. Changes apply automatically.");
        ImGui::Spacing();
        int trailStyle=static_cast<int>(settings.mapTrailStyle);
        if(ImGui::Combo("Map trail style",&trailStyle,"Taco\0Blish HUD\0\0")) {
            settings.mapTrailStyle=static_cast<AppSettings::MapTrailStyle>(trailStyle);changed=true;
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip(settings.mapTrailStyle==AppSettings::MapTrailStyle::BlishHUD ?
            "Solid lines use texture-derived colors or the XML color. Width stays constant as you zoom; 1.00x is 4 pixels at normal UI scale." :
            "Textured trails use the pack's map sizing and zoom attributes.");
        ImGui::Spacing();
    }
    if(ImGui::CollapsingHeader("Marker Interaction")) {
        changed |= ImGui::Checkbox("Show marker information",&settings.showMarkerInfo);
        int clipboard=static_cast<int>(settings.clipboardMode);
        if(ImGui::Combo("Marker clipboard",&clipboard,"Always (including auto-trigger)\0Only when interacted with\0Never\0\0")) {
            settings.clipboardMode=static_cast<AppSettings::ClipboardMode>(clipboard);changed=true;
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Nearby marker copy: click Copy text or use the Taquito marker interaction keybind (default Alt+F). Change the keybind in Nexus settings.");
        changed |= ImGui::Checkbox("Enable Auto-Trigger of Pie UI Maps",&settings.autoTriggerPieUIMaps);
        if(ImGui::IsItemHovered())ImGui::SetTooltip("Off by default. When enabled, eligible autoTrigger markers can open map links through Pie UI. Automatic copying still follows Marker clipboard settings. When off, use Open in Map manually.");
        if(ImGui::Button("Reset Info and Copy positions")) {settings.infoHud={};settings.copyHud={};changed=true;}
        if(ImGui::IsItemHovered())ImGui::SetTooltip("Returns Info and Copy HUDs to their default screen positions.");
        if(ImGui::Button("Reset activated marker state"))AttributeRuntime::ResetBehavior();
        if(ImGui::IsItemHovered())ImGui::SetTooltip("Clears Taquito's behavior timers and session activations, including permanent markers. Category checkboxes are preserved.");
        ImGui::Spacing();
    }
    RenderApiKeySettings();
    if(ImGui::CollapsingHeader("Search")) {
        changed |= ImGui::Checkbox("Filter by Map",&settings.filterByMap);
        changed |= ImGui::Checkbox("Enable Search",&settings.searchEnabled);
        ImGui::PushItemFlag(ImGuiItemFlags_Disabled,true);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*.5f);
        int searchType=0;
        ImGui::Combo("Search type (more in a later patch)",&searchType,"Full Path\0\0");
        ImGui::PopStyleVar();ImGui::PopItemFlag();
        ImGui::Spacing();
    }
    if(ImGui::CollapsingHeader("Menu and Appearance")) {
        changed |= ImGui::Checkbox("Enable Lua Script Alerts",&settings.luaScriptAlerts);
        const bool piePresent=PieUIBridge::Present();
        if(!piePresent){ImGui::PushItemFlag(ImGuiItemFlags_Disabled,true);ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*0.5f);}
        if(ImGui::Checkbox("Enable Pie UI Themes",&settings.pieUIThemes)) {
            changed=true;
            if(settings.pieUIThemes)PieUIBridge::RequestThemeRefresh();
        }
        if(settings.pieUIThemes) {
            ImGui::Dummy({0,6});
            if(ImGui::Button("Refresh Theme"))PieUIBridge::RequestThemeRefresh();
        }
        if(!piePresent){ImGui::PopStyleVar();ImGui::PopItemFlag();}
        if(!piePresent&&ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Requires Pie UI to be loaded in Nexus.");
        changed |= ImGui::Checkbox("Quick Close Menu",&settings.quickCloseMenu);
        bool usePresets=settings.presetsEnabled;
        if(ImGui::Checkbox("Enable Presets",&usePresets)&&!loading){settings.presetsEnabled=usePresets;changed=true;}
        if(ImGui::IsItemHovered())ImGui::SetTooltip("Off by default. Each preset remembers category checkboxes. Disabling presets restores the selections from before presets were enabled. Available after packs finish loading.");
        if(!Presets::Status().empty())ImGui::TextWrapped("%s",Presets::Status().c_str());
        int nesting=static_cast<int>(settings.nestingStyle);
        if(ImGui::Combo("Nesting style",&nesting,"Taquito\0Taco\0Taco (Reversed)\0\0")) {
            settings.nestingStyle=static_cast<AppSettings::NestingStyle>(nesting);changed=true;
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip(settings.nestingStyle==AppSettings::NestingStyle::Taquito ?
            "Expand categories inside the same menu." : settings.nestingStyle==AppSettings::NestingStyle::TacoReversed ?
            "Right-aligned rows; left arrows open child menus to the left." : "Hover over an arrow to open its child menu.");
        ImGui::Spacing();
        changed |= ImGui::Checkbox("Fade overlays around player",&settings.playerBubble);
        if(settings.playerBubble) {
            changed |= ImGui::SliderFloat("Clear area radius",&settings.bubbleRadius,1.0f,8.0f,"%.2f m");
            changed |= ImGui::SliderFloat("Soft fade width",&settings.bubbleFeather,0.25f,3.0f,"%.2f m");
            ImGui::TextDisabled("Affects in-world markers and trails only.");
        }
        ImGui::Spacing();
    }
    if(ImGui::CollapsingHeader("Control HUD")) {
        int layout=settings.controlHudHorizontal?1:0;
        if(ImGui::Combo("Layout##ControlHUD",&layout,"Vertical\0Horizontal\0\0")){settings.controlHudHorizontal=layout==1;changed=true;}
        if(ImGui::IsItemHovered())ImGui::SetTooltip("Floating HUD layout. Drawers use vertical on the sides and horizontal on the top/bottom when space allows.");
        ImGui::Spacing();
    }
    if(ImGui::CollapsingHeader("Edge Drawers")) {
        const char*names[]={"Quick Menu","Control HUD","Presets"};
        for(int i=0;i<3;++i){
            ImGui::PushID(i);const bool unavailable=i==2&&!settings.presetsEnabled;
            if(unavailable){ImGui::PushItemFlag(ImGuiItemFlags_Disabled,true);ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*.5f);}
            auto&drawer=settings.drawers[i];changed|=ImGui::Checkbox(names[i],&drawer.enabled);
            if(drawer.enabled){
                ImGui::Indent();int edge=static_cast<int>(drawer.edge),mode=drawer.hover?0:1;
                if(ImGui::Combo("Edge",&edge,"Left\0Right\0Top\0Bottom\0\0")){drawer.edge=static_cast<AppSettings::DrawerEdge>(edge);changed=true;}
                if(ImGui::Combo("Open with",&mode,"Hover\0Click\0\0")){drawer.hover=mode==0;changed=true;}
                ImGui::Unindent();
            }
            if(unavailable){ImGui::PopStyleVar();ImGui::PopItemFlag();}
            ImGui::PopID();
        }
        ImGui::Spacing();
        const char*edges[]={"Left offset","Right offset","Top offset","Bottom offset"};
        for(int i=0;i<4;++i){
            changed|=ImGui::SliderFloat(edges[i],&settings.drawerOffsets[i],-1,1,"%.2f",ImGuiSliderFlags_AlwaysClamp);
            if(ImGui::IsItemHovered())ImGui::SetTooltip(i<2?"Top (-1), center (0), bottom (1)":"Left (-1), center (0), right (1)");
        }
        if(ImGui::Button("Center drawer tabs")){settings.drawerOffsets={};changed=true;}
        ImGui::Spacing();
    }
    if(ImGui::CollapsingHeader("Marker Packs")) {
        if(ImGui::Button("Download marker packs...")) PackBrowserWindow::Open();
        ImGui::SameLine();
        if(ImGui::Button("Reload packs")) reload();
        if(ImGui::Button("Open packs folder")) ShellExecuteW(nullptr,L"open",folder.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
        ImGui::TextWrapped("Add .taco or .zip packs here: %s",folder.string().c_str());
        if(loading) ImGui::TextDisabled("Reading packs...");
        ImGui::Spacing();
    }
    ImGui::Separator();
    if(resetDiagnostics) {
        ImGui::SetNextItemOpen(false,ImGuiCond_Always);
        resetDiagnostics=false;
    }
    if(ImGui::CollapsingHeader("Diagnostics##TaquitoDiagnostics")) {
        ImGui::Text("Good Render: %s",QuickMenu::GoodRenderAvailable() ? "available" : "unavailable (Nexus fallback)");
        ImGui::Text("Terrain occlusion: %s",QuickMenu::GoodRenderDepthLastFrame() ? "active" : "inactive");
        ImGui::Text("Map/minimap UI scale: %.3fx (%s)",renderer.MapUIScale(),renderer.MapScaleSource());
        if(renderer.MapWindowDpi()>0)ImGui::Text("Game window DPI: %.0f (%.0f%%)",renderer.MapWindowDpi(),renderer.MapWindowDpi()/96.0f*100.0f);
        ImGui::Text("Selected map assets: %zu markers, %zu trails",renderer.SelectedMarkers(),renderer.SelectedTrails());
        const auto trailData=QuickMenu::TrailDataDiagnostics();
        ImGui::Text("Trail points: %zu resident in %zu trails; buffers: %.2f MiB",trailData.points,trailData.trails,static_cast<double>(trailData.bytes)/(1024.0*1024.0));
        ImGui::Text("Map trail data: %s; failures: %llu",trailData.loading?"loading":trailData.incomplete?"incomplete":"ready",static_cast<unsigned long long>(trailData.failures));
        ImGui::Text("Trail read: %.2f ms; adoption: %.2f ms; ready after: %.2f ms",trailData.lastReadMs,trailData.lastAdoptMs,trailData.lastReadyMs);
        if(settings.filterByMap)ImGui::Text("Map lookup: %s",MapNames::Status().c_str());
        ImGui::Text("Textures: %zu cached, %zu pending; loads: %llu; failures: %llu",renderer.CachedTextures(),renderer.PendingTextures(),
            static_cast<unsigned long long>(renderer.TextureLoads()),static_cast<unsigned long long>(renderer.TextureFailures()));
        ImGui::Text("Texture memory (estimate): %.2f MiB; unique: %zu; shared references: %zu; avoided: %.2f MiB",
            static_cast<double>(renderer.TextureBytes())/(1024.0*1024.0),renderer.UniqueTextures(),renderer.SharedTextures(),
            static_cast<double>(renderer.TextureBytesSaved())/(1024.0*1024.0));
        ImGui::Text("Mipmapped textures: %zu; fallback loads: %llu",renderer.MipmappedTextures(),
            static_cast<unsigned long long>(renderer.MipmapFallbacks()));
        ImGui::Text("Texture clears: %llu (%s); load time: %.2f ms; peak: %.2f ms",
            static_cast<unsigned long long>(renderer.TextureClears()),renderer.TextureClearReason(),renderer.LastTextureLoadMs(),renderer.MaxTextureLoadMs());
        ImGui::Text("World passes: %llu; last frame: %s",static_cast<unsigned long long>(QuickMenu::GoodRenderWorldPasses()),
            QuickMenu::GoodRenderUsedLastFrame() ? "Good Render" : "Nexus / no world pass");
        const auto checkpoints=CheckpointRuntime::GetDiagnostics();
        const auto checkpointStatus=CheckpointRuntime::Status();if(!checkpointStatus.empty())ImGui::TextWrapped("%s",checkpointStatus.c_str());
        ImGui::Text("Checkpoints: %zu nodes, %zu runs (%zu blocked, %zu finished)",checkpoints.nodes,checkpoints.runs,checkpoints.blockedRuns,checkpoints.completedRuns);
        ImGui::Text("Checkpoint contacts: %llu; resets: %llu",static_cast<unsigned long long>(checkpoints.contacts),static_cast<unsigned long long>(checkpoints.resets));
        const auto behaviorStatus=AttributeRuntime::Status();
        ImGui::TextWrapped("%s",behaviorStatus.c_str());
        if(const auto menuStatus=MenuState::Status();!menuStatus.empty())ImGui::TextWrapped("%s",menuStatus.c_str());
        const auto achievements=AchievementRuntime::GetDiagnostics();
        ImGui::Text("Achievement links: %zu markers, %zu trails; temporary: %zu; complete categories: %zu",
            achievements.linkedMarkers,achievements.linkedTrails,achievements.temporary,achievements.completedCategories);
        ImGui::Text("Achievement bits: %zu temporary; %zu indexed category groups",achievements.temporaryBits,achievements.bitCollections);
        const auto bridge=PathingState::GetDiagnostics();
        ImGui::TextUnformatted("Pie UI sharing");
        ImGui::Text("Sharing: %s; packs: %s",bridge.active ? "enabled" : "disabled",bridge.ready ? "ready" : "loading");
        ImGui::Text("Packs in message: %zu (%zu loaded)",bridge.packs,bridge.loadedPacks);
        ImGui::Text("State revision: %llu",static_cast<unsigned long long>(bridge.revision));
        ImGui::Text("Snapshot builds: %llu; last: %.2f ms; peak: %.2f ms",static_cast<unsigned long long>(bridge.builds),bridge.lastBuildMs,bridge.maxBuildMs);
        ImGui::Text("Messages sent: %llu; requests received: %llu",static_cast<unsigned long long>(bridge.events),static_cast<unsigned long long>(bridge.requests));
        ImGui::TextWrapped("Pack folder: %s",AppRuntime::GetPacksDirectory().string().c_str());
        if(ImGui::Button("Copy Pie UI JSON")) {
            const auto json=PathingState::GetSnapshot();
            if(!json.empty()) ImGui::SetClipboardText(json.c_str());
        }
        ImGui::SameLine();
        if(ImGui::Button("Resend to Pie UI")) PathingState::Rebroadcast();
        ImGui::TextWrapped("Sent means Taquito raised the event; Pie UI does not send a receipt. Requests may come from any addon. Zero requests does not prove nobody is listening.");
        ImGui::Separator();
        size_t markerCount=0,trailCount=0;
        for(const auto& pack:packs) { markerCount+=pack.markers.size(); trailCount+=pack.trails.size(); }
        ImGui::Text("%zu packs, %zu markers, %zu trails%s",packs.size(),markerCount,trailCount,
                    loading ? " (reading packs...)" : "");
        ImGui::Text("Overlay device: %s",renderer.IsReady() ? "ready" : "unavailable");
        if(auto* mumble=AppRuntime::GetMumble(); mumble && mumble->UITick) {
            const auto map=mumble->Context.MapID;
            size_t activeMarkers=0,activeTrails=0;
            for(const auto& pack:packs) {
                for(const auto& marker:pack.markers) if(marker.map==map && TacoPack::IsVisible(marker.category) && marker.style.inWorld) ++activeMarkers;
                for(const auto& trail:pack.trails) if(trail.map==map && TacoPack::IsVisible(trail.category) && trail.style.inWorld) ++activeTrails;
            }
            ImGui::Text("Current map ID: %u (MumbleLink)",map);
            ImGui::Text("In-world on this map: %zu markers, %zu trails",activeMarkers,activeTrails);
            ImGui::Text("In-world trail segments on screen: %zu",renderer.WorldTrailSegments());
            const auto* identity=AppRuntime::GetMumbleIdentity();
            if(identity && std::isfinite(identity->FOV) && identity->FOV>.1f && identity->FOV<3.0f)
                ImGui::Text("Camera FOV: %.3f radians (live)",identity->FOV);
            else ImGui::TextUnformatted("Camera FOV: fallback until live value arrives");
        } else ImGui::TextUnformatted("Waiting for live MumbleLink game data.");
        const auto updateStatus=OnlinePacks::GetUpdateStatus();
        if(!updateStatus.empty()) ImGui::TextWrapped("Pack updates: %s",updateStatus.c_str());
        const auto online=OnlinePacks::GetSnapshot();
        if(!online.status.empty()) ImGui::TextWrapped("Pack catalog: %s",online.status.c_str());
        for(const auto& entry:online.entries) if(!entry.downloadStatus.empty())
            ImGui::TextWrapped("%s: %s",entry.name.c_str(),entry.downloadStatus.c_str());
        for(const auto& pack:packs) if(pack.containsLua) {
            ImGui::TextWrapped("%s: contains Lua (%zu script file(s)). Scripted features are unavailable; ordinary markers, trails and categories remain enabled.",
                pack.name.c_str(),pack.luaFiles);
        }
        for(const auto& pack:packs) if(!pack.diagnostics.empty()) {
            ImGui::Text("%s: %zu pack warning(s)",pack.name.c_str(),pack.diagnostics.size());
            if(ImGui::TreeNode(pack.path.string().c_str())) {
                for(const auto& diagnostic:pack.diagnostics) ImGui::TextWrapped("%s",diagnostic.c_str());
                ImGui::TreePop();
            }
        }
    }
    if(changed) save();
    ImGui::End();
}
