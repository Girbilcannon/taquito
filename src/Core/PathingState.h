#pragma once
#include "AppSettings.h"
#include "InstalledPacks.h"
#include "AssetSelection.h"

namespace PathingState {
using RaiseEvent=void (*)(const char*,void*);
void Initialize(RaiseEvent raise);
// Presence is the existing Pie UI READY/active handshake, not a theme/map checkbox.
void SetAvailable(bool available);
// Cheap UI-thread notification. Update builds once after the frame's changes.
void Invalidate();
// Called on the UI thread; archive workers never expose partially built packs.
void Update(const std::vector<TacoPack::Pack>& packs,const AppSettings::State& settings,
            const std::filesystem::path& directory,const std::vector<InstalledPacks::Record>& catalog,bool ready);
// UI thread. Publish resolved guides only for maps routed to Pie UI.
void UpdateRanges(const std::vector<TacoPack::Pack>& packs,const AppSettings::State& settings,
                  const AssetSelection::Index& assets,uint32_t map,bool ready,bool pieMinimap,bool pieWorldMap,double now);
// Any event thread may request a copy of the last complete snapshot.
void Reply();
void Rebroadcast();
struct Diagnostics {
    bool initialized=false,active=false,ready=false;
    uint64_t revision=0,events=0,requests=0;
    size_t packs=0;
    size_t loadedPacks=0;
    uint64_t builds=0;
    double lastBuildMs=0,maxBuildMs=0;
};
Diagnostics GetDiagnostics();
std::string GetSnapshot();
void Shutdown();
}
