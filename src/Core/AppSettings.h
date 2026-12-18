#pragma once
#include <filesystem>
#include <vector>
#include <array>
#include <string>
#include <functional>
#include <limits>
#include "MarkerPack.h"
#include "TriggerRange.h"

namespace AppSettings {
    enum class NestingStyle { Taquito = 0, Taco = 1, TacoReversed = 2 };
    enum class ClipboardMode { Always = 0, Manual = 1, Never = 2 };
    enum class MapTrailStyle { Taco = 0, BlishHUD = 1 };
    struct HudPosition { bool saved=false;float x=0,y=0; };
    struct Shortcut {int key=0;bool ctrl=false,alt=false,shift=false;};
    enum class DrawerEdge { Left=0,Right=1,Top=2,Bottom=3 };
    struct Drawer {bool enabled=false;DrawerEdge edge=DrawerEdge::Left;bool hover=true;};
    struct State {
        bool renderingEnabled=true; // Session-only master switch, shared with map consumers.
        bool presetsEnabled=false;
        bool quickCloseMenu=false;
        bool pieUIThemes=false;
        bool goodRenderDepth=false;
        TriggerRange::Options triggerRange;
        bool mapDpiScaling=true; // Match GW2's DPI Scaling option; shared by both native maps.
        bool searchEnabled=false;
        bool filterByMap=false;
        bool luaScriptAlerts=true;
        float worldVerticalOffset=0; // Additive world meters; Control HUD only.
        bool controlHudHorizontal=false;
        std::array<Drawer,3> drawers{}; // Quick Menu, Control HUD, Presets.
        std::array<float,4> drawerOffsets{}; // Left/right: up/down. Top/bottom: left/right.
        float worldMarkerDistance=1.0f,worldTrailDistance=1.0f;
        std::array<Shortcut,4> shortcuts{}; // Legacy migration defaults only; Nexus owns active keybinds.
        HudPosition infoHud,copyHud,checkpointHud,resetHud;
        NestingStyle nestingStyle = NestingStyle::Taquito;
        MapTrailStyle mapTrailStyle = MapTrailStyle::Taco;
        bool world = true, mini = true, big = true;
        bool showMarkerInfo = true;
        bool autoTriggerPieUIMaps = false;
        ClipboardMode clipboardMode = ClipboardMode::Always;
        float miniIconSize = 1.0f, miniTrailSize = 1.0f;
        float bigIconSize = 1.0f, bigTrailSize = 1.0f;
        float worldIconSize = 1.0f, worldTrailSize = 1.0f;
        bool playerBubble = false;
        float bubbleRadius = 2.5f, bubbleFeather = 1.0f;
    };
    State& Get();
    void Flush();
    void Shutdown(); // Drain final saves and close the worker queue before unloading.
    void QueueFileSave(const std::filesystem::path& path,std::string body);
    void QueueSerializedSave(const std::filesystem::path& path,std::function<std::string()> build,size_t maxBytes=(std::numeric_limits<size_t>::max)(),bool uniqueTemp=false);
    void QueueFileDelete(const std::filesystem::path& path);
    bool SaveFailed(const std::filesystem::path& path);
    void Load(const std::filesystem::path& directory, std::vector<TacoPack::Pack>& packs);
    void Save(const std::filesystem::path& directory, const std::vector<TacoPack::Pack>& packs);
}
