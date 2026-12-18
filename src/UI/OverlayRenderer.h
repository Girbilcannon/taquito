#pragma once
#include "../Core/MarkerPack.h"
#include "../Core/AssetSelection.h"
#include "../Core/TextureMemory.h"
#include "../Core/MapCalibration.h"
#include "../Core/TriggerRange.h"
#include "../mumble/Mumble.h"
#include "../nexus/Nexus.h"
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <deque>
#include <wrl/client.h>
#include <d3d11.h>

struct ImDrawList;
struct ImDrawCmd;

class Renderer {
public:
    struct FrameCamera {
        TacoPack::Vec3 position,front;
        float fov=0;
        const float* viewProjection=nullptr; // Column-major; borrowed for this Draw call only.
        TacoPack::Vec3 up{0,1,0};
    };
    struct WorldPass {
        using Quad = void (*)(const float[4][3],const float[4][2],void*,uint32_t);
        ImDrawList* drawList=nullptr;
        const FrameCamera* camera=nullptr;
        bool geometry=true;
        bool screenOverlays=true;
        bool cachedTexturesOnly=false;
        Quad worldQuad=nullptr;
        // Normal Nexus load pass only. Never changes an already-published SRV.
        bool prepareMipmaps=false;
        TriggerRange::Options triggerPreview{};
        bool requirePreviewDepth=false;
    };
    bool Initialize(AddonAPI_t* api);
    bool IsReady() const { return device_.Get() != nullptr; }
    size_t WorldTrailSegments() const { return worldTrailSegments_; }
    size_t CachedTextures() const { return images_.size(); }
    size_t UniqueTextures() const { return uniqueTextures_; }
    size_t SharedTextures() const { return sharedTextures_; }
    size_t MipmappedTextures() const { return mipmappedTextures_; }
    uint64_t TextureBytes() const { return textureBytes_; }
    uint64_t TextureBytesSaved() const { return textureBytesSaved_; }
    uint64_t MipmapFallbacks() const { return mipmapFallbacks_; }
    size_t PendingTextures() const { return pendingTextures_.size(); }
    uint64_t TextureLoads() const { return textureLoads_; }
    uint64_t TextureFailures() const { return textureFailures_; }
    uint64_t TextureClears() const { return textureClears_; }
    const char* TextureClearReason() const { return textureClearReason_; }
    double LastTextureLoadMs() const { return lastTextureLoadMs_; }
    double MaxTextureLoadMs() const { return maxTextureLoadMs_; }
    float MinimapUIScale() const { return mapCalibration_.scale; }
    float MapUIScale() const { return mapCalibration_.scale; }
    float MapWindowDpi() const { return mapWindowDpi_; }
    const char* MapScaleSource() const { return MapCalibration::SourceName(mapCalibration_.source); }
    size_t SelectedMarkers() const {return selectedMarkers_;}
    size_t SelectedTrails() const {return selectedTrails_;}
    void CancelPendingTextureLoads(){pendingTextures_.clear();pendingTextureKeys_.clear();}
    void Shutdown();
    // UI callbacks may run after Draw queues ImGui commands; release at next frame start.
    void RequestTextureClear();
    // world_quad textures must survive until the Good Render subscription drains.
    bool TextureResetPending(uint32_t map) const {
        return !images_.empty() && (clearTexturesNextFrame_ || map!=lastMap_ || !map);
    }
    void Draw(const std::vector<TacoPack::Pack>& packs, const Mumble::Data* mumble,
              const Mumble::Identity* identity, bool world, bool mini, bool big,
              float miniIconSize, float bigIconSize, float miniTrailSize, float bigTrailSize,
              float worldIconSize, float worldTrailSize,
              bool playerBubble, float bubbleRadius, float bubbleFeather, bool blishMapTrails = false,
              float worldMarkerDistance=1.0f,float worldTrailDistance=1.0f,
              const WorldPass* worldPass=nullptr,float verticalOffset=0,const AssetSelection::Index* selection=nullptr);
private:
    void UpdateMapCalibration(float interfaceScale,float width,float height,bool useDpi);
    static void BeginMapSampler(const ImDrawList*,const ImDrawCmd*);
    static void EndMapSampler(const ImDrawList*,const ImDrawCmd*);
    void ClearTextures(const char* reason);
    struct Image {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        int width=0,height=0;
        uint32_t mapColor=0;
        uint64_t bytes=0;
        unsigned mipLevels=1;
    };
    Image* Texture(const TacoPack::Pack& pack, const std::string& name);
    AddonAPI_t* api_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> mapSampler_,savedMapSampler_;
    std::unordered_map<std::string,std::shared_ptr<Image>> images_;
    // Weak indexes do not extend texture lifetime or retain raw image buffers.
    std::unordered_map<std::string,std::weak_ptr<Image>> encodedImages_,pixelImages_;
    TextureMemory::Digests digests_;
    bool mipmapsSupported_=false,prepareMipmaps_=false;
    size_t uniqueTextures_=0,sharedTextures_=0,mipmappedTextures_=0;
    uint64_t textureBytes_=0,textureBytesSaved_=0,mipmapFallbacks_=0;
    struct TextureRequest { std::filesystem::path pack; std::string name,key; };
    std::deque<TextureRequest> pendingTextures_;
    std::unordered_set<std::string> pendingTextureKeys_;
    bool cachedTexturesOnly_=false;
    uint64_t textureLoads_=0,textureFailures_=0,textureClears_=0;
    const char* textureClearReason_="none";
    double lastTextureLoadMs_=0,maxTextureLoadMs_=0;
    MapCalibration::Result mapCalibration_;
    float mapWindowDpi_=0,mapDpiWidth_=0,mapDpiHeight_=0;
    uint64_t nextMapDpiCheck_=0;
    bool mapDpiProbeEnabled_=false;
    uint32_t lastMap_ = 0;
    unsigned newTexturesThisFrame_ = 0;
    bool clearTexturesNextFrame_ = false;
    size_t worldTrailSegments_ = 0;
    size_t selectedMarkers_=0,selectedTrails_=0;
};
