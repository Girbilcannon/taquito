#include "OverlayRenderer.h"
#include "MapTrailRibbon.h"
#include "../Core/VisualAttributes.h"
#include "../Core/AppSettings.h"
#include "../Core/AttributeRuntime.h"
#include "../Core/MarkerActions.h"
#include "../Core/CheckpointRuntime.h"
#include "../Core/MapTrailVisuals.h"
#include "../imgui/imgui.h"
#include <wincodec.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <limits>
#include <vector>
#include <chrono>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace {
using TacoPack::Vec3;
constexpr float Pi = 3.14159265358979323846f;
constexpr float DefaultFovRadians = 0.872664626f; // Temporary vertical FOV until Mumble provides a live value.
Vec3 Sub(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
Vec3 Lerp(Vec3 a, Vec3 b, float t) { return {a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t}; }
float Dot(Vec3 a, Vec3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
Vec3 Cross(Vec3 a, Vec3 b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
Vec3 Normal(Vec3 a) { float n = std::sqrt(Dot(a,a)); return n > 0.0001f ? Vec3{a.x/n,a.y/n,a.z/n} : Vec3{}; }
Vec3 V(Mumble::Vector3 p) { return {p.X,p.Y,p.Z}; }
float UIScale(Mumble::EUIScale v) {
    switch(v) { case Mumble::EUIScale::Small: return .9f; case Mumble::EUIScale::Large: return 1.111f; case Mumble::EUIScale::Larger: return 1.224f; default: return 1; }
}
struct Projection {
    Vec3 cam, forward, right, up;
    float cx = 0, cy = 0, focal = 0;
    bool valid = false;
    const float* viewProjection=nullptr;
    float Depth(Vec3 p) const { return Dot(Sub(p,cam),forward); }
    bool Screen(Vec3 p, ImVec2& out) const {
        if(viewProjection) {
            if(!valid)return false;
            const auto* matrix=viewProjection;
            const float w=matrix[3]*p.x+matrix[7]*p.y+matrix[11]*p.z+matrix[15];
            if(!std::isfinite(w) || w<=.05f)return false;
            const float x=matrix[0]*p.x+matrix[4]*p.y+matrix[8]*p.z+matrix[12];
            const float y=matrix[1]*p.x+matrix[5]*p.y+matrix[9]*p.z+matrix[13];
            out={cx*(1+x/w),cy*(1-y/w)};
            return std::isfinite(out.x)&&std::isfinite(out.y);
        }
        auto rel = Sub(p, cam); float z = Dot(rel,forward);
        if (!valid || z <= .05f) return false;
        out = {cx + Dot(rel,right)*focal/z, cy - Dot(rel,up)*focal/z};
        return std::isfinite(out.x) && std::isfinite(out.y);
    }
};
bool ClipNear(const Projection& proj, Vec3& a, Vec3& b) {
    constexpr float nearDepth = .051f;
    const float da = proj.Depth(a), db = proj.Depth(b);
    if (da <= nearDepth && db <= nearDepth) return false;
    if (da <= nearDepth) a = Lerp(a, b, (nearDepth-da)/(db-da));
    else if (db <= nearDepth) b = Lerp(a, b, (da-nearDepth)/(da-db));
    return true;
}
struct MapProjection {
    static constexpr float UnitsPerMeter=1.0f / (.0254f * 24.0f);
    ImVec2 center, min, max;
    float scale = 0, rotation = 0;
    Vec3 avatar;
    Mumble::Vector2 offset{};
    bool valid = false;
    ImVec2 Screen(Vec3 p) const {
        float dx = (p.x-avatar.x)*UnitsPerMeter - offset.X;
        float dy = -(p.z-avatar.z)*UnitsPerMeter - offset.Y;
        float c=std::cos(rotation), s=std::sin(rotation);
        return {center.x+(dx*c-dy*s)*scale,center.y+(dx*s+dy*c)*scale};
    }
    bool Inside(ImVec2 p, float margin = 0) const { return p.x >= min.x-margin && p.y >= min.y-margin && p.x <= max.x+margin && p.y <= max.y+margin; }
};
float Alpha(const TacoPack::Style& style, float meters) {
    return VisualAttributes::Opacity(style,meters);
}
float Bubble(Vec3 point, Vec3 avatar, bool enabled, float radius, float feather) {
    if (!enabled) return 1.0f;
    // The center sits at torso height so markers and trails directly behind
    // the character fade without clearing unrelated geometry high overhead.
    avatar.y+=1.0f;
    const Vec3 delta=Sub(point,avatar);
    const float distance=std::sqrt(Dot(delta,delta));
    const float inner=std::max(0.0f,radius-feather);
    const float t=std::clamp((distance-inner)/std::max(feather,.01f),0.0f,1.0f);
    return t*t*(3.0f-2.0f*t);
}
ImU32 Tint(uint32_t c,float a) {
    const float opacity=std::clamp(a,0.0f,1.0f)*static_cast<float>(c&255u)/255.0f;
    return IM_COL32((c>>24)&255u,(c>>16)&255u,(c>>8)&255u,static_cast<int>(opacity*255));
}
ImU32 Tint(const TacoPack::Style& style,float a) { return Tint(style.tint,a); }
bool Clip(ImVec2& a, ImVec2& b, ImVec2 mn, ImVec2 mx) {
    float t0=0,t1=1,dx=b.x-a.x,dy=b.y-a.y;
    auto edge=[&](float p,float q) { if (std::abs(p)<1e-6f) return q>=0; float r=q/p; if(p<0) t0=std::max(t0,r); else t1=std::min(t1,r); return t0<=t1; };
    if(!edge(-dx,a.x-mn.x)||!edge(dx,mx.x-a.x)||!edge(-dy,a.y-mn.y)||!edge(dy,mx.y-a.y)) return false;
    ImVec2 orig=a; b={orig.x+t1*dx,orig.y+t1*dy}; a={orig.x+t0*dx,orig.y+t0*dy}; return true;
}
void DrawMapTrigger(ImDrawList* draw,const MapProjection& mp,Vec3 position,float meters,unsigned& budget,ImU32 color,float width) {
    const auto center=mp.Screen(position);
    const float radius=meters*MapProjection::UnitsPerMeter*mp.scale;
    if(!std::isfinite(center.x)||!std::isfinite(center.y)||!std::isfinite(radius)||radius<.75f ||
       !mp.Inside(center,radius+1))return;
    // Skip circles that fully enclose the view (no visible edge).
    const double x=std::max(std::abs(double(center.x)-mp.min.x),std::abs(double(center.x)-mp.max.x));
    const double y=std::max(std::abs(double(center.y)-mp.min.y),std::abs(double(center.y)-mp.max.y));
    if(std::hypot(x,y)+1<radius)return;
    --budget;
    draw->PushClipRect(mp.min,mp.max,true);
    draw->AddCircle(center,radius,color,32,width);
    draw->PopClipRect();
}
void DrawWorldTrigger(ImDrawList* draw,const Projection& proj,ImVec2 display,Vec3 position,float radius,unsigned& budget,ImU32 color,float width,Renderer::WorldPass::Quad worldQuad) {
    const float depth=proj.Depth(position);
    if(!std::isfinite(depth)||depth+radius<=.051f)return;
    // Project a bounding box for quick rejection, including partially visible
    // spheres whose centers are off screen. Near-plane intersections fall
    // through to segment clipping.
    if(depth>1.733f*radius+.051f) {
        ImVec2 lo{display.x,display.y},hi{0,0};
        bool projected=true;
        for(int corner=0;corner<8;++corner) {
            ImVec2 pt;
            const Vec3 v{position.x+((corner&1)?radius:-radius),position.y+((corner&2)?radius:-radius),
                position.z+((corner&4)?radius:-radius)};
            if(!proj.Screen(v,pt)){projected=false;break;}
            lo={std::min(lo.x,pt.x),std::min(lo.y,pt.y)};
            hi={std::max(hi.x,pt.x),std::max(hi.y,pt.y)};
        }
        // Initial bounds sit at opposite screen edges; strict equality at
        // those edges also rules out boxes completely outside the viewport.
        if(projected&&(lo.x>=display.x||lo.y>=display.y||hi.x<=0||hi.y<=0||
           std::max(hi.x-lo.x,hi.y-lo.y)<1.5f))return;
    }
    --budget;
    constexpr int Steps=24;
    static const auto circle=[] {
        std::array<ImVec2,Steps> points{};
        for(int i=0;i<Steps;++i){
            const float angle=2*Pi*i/Steps;
            points[i]={std::cos(angle),std::sin(angle)};
        }
        return points;
    }();
    // Three great circles show the actual spherical contact boundary without
    // fill, textures, marker offsets, or any effect on the game camera.
    for(int plane=0;plane<3;++plane) {
        const auto point=[&](int i) {
            const float x=radius*circle[i].x,y=radius*circle[i].y;
            return Vec3{position.x+(plane!=2?x:0),position.y+(plane==1?0:plane==2?x:y),
                position.z+(plane==0?0:y)};
        };
        for(int i=0;i<Steps;++i) {
            auto a=point(i),b=point((i+1)%Steps);
            ImVec2 sa,sb;
            if(!ClipNear(proj,a,b)||!proj.Screen(a,sa)||!proj.Screen(b,sb)||!Clip(sa,sb,{0,0},display) ||
               !std::isfinite(sa.x)||!std::isfinite(sa.y)||!std::isfinite(sb.x)||!std::isfinite(sb.y))continue;
            if(!worldQuad) {draw->AddLine(sa,sb,color,width);continue;}
            const auto mid=Lerp(a,b,.5f);
            const auto side=Normal(Cross(Sub(b,a),Sub(mid,proj.cam)));
            const float half=width*.5f/std::max(1.0f,proj.focal);
            // Vary world width with depth to keep the guide thin on screen.
            // Good Render depth-tests the full segment against scene objects.
            const float ha=half*proj.Depth(a),hb=half*proj.Depth(b);
            const float quad[4][3]={
                {a.x-side.x*ha,a.y-side.y*ha,a.z-side.z*ha},
                {b.x-side.x*hb,b.y-side.y*hb,b.z-side.z*hb},
                {b.x+side.x*hb,b.y+side.y*hb,b.z+side.z*hb},
                {a.x+side.x*ha,a.y+side.y*ha,a.z+side.z*ha}
            };
            worldQuad(quad,nullptr,nullptr,color);
        }
    }
}
float SignedArea(ImVec2 a,ImVec2 b,ImVec2 c) {
    return (b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);
}
void SubmitWorldQuad(Renderer::WorldPass::Quad submit,const Vec3 (&points)[4],
                     const float (*uv)[2],void* texture,ImU32 color) {
    const float corners[4][3]={{points[0].x,points[0].y,points[0].z},{points[1].x,points[1].y,points[1].z},
        {points[2].x,points[2].y,points[2].z},{points[3].x,points[3].y,points[3].z}};
    submit(corners,uv,texture,color);
}
void GroundRibbon(ImDrawList* draw, const Projection& proj, Vec3 avatar, Vec3 a, Vec3 b,
                  float width, const TacoPack::Style& style, ID3D11ShaderResourceView* texture,
                  int imageWidth, int imageHeight, double phase, unsigned& budget,
                  ImVec2 display, bool bubbleEnabled, float bubbleRadius, float bubbleFeather,
                  Renderer::WorldPass::Quad worldQuad=nullptr) {
    const Vec3 delta=Sub(b,a);
    const double length=std::sqrt(static_cast<double>(Dot(delta,delta)));
    if (!(length>.001) || !std::isfinite(length)) return;
    if (style.fadeNear>=0 && style.fadeFar>style.fadeNear) {
        const float t=std::clamp(Dot(Sub(avatar,a),delta)/Dot(delta,delta),0.0f,1.0f);
        const Vec3 nearest=Lerp(a,b,t), rel=Sub(nearest,avatar);
        if (std::sqrt(Dot(rel,rel)) >= style.fadeFar*.0254f) return;
    }
    Vec3 ort=AttributeRuntime::RibbonSide(delta,style.isWall);
    ort={ort.x*width*.5f,ort.y*width*.5f,ort.z*width*.5f};
    bubbleEnabled=bubbleEnabled && style.canFade;
    auto opacity=[&](Vec3 point) {
        const Vec3 rel=Sub(point,avatar);
        return Alpha(style,std::sqrt(Dot(rel,rel))) *
               Bubble(point,avatar,bubbleEnabled,bubbleRadius,bubbleFeather);
    };
    auto flat=[&](double from,double to) {
        const Vec3 p=Lerp(a,b,static_cast<float>(from/length));
        const Vec3 q=Lerp(a,b,static_cast<float>(to/length));
        const float alpha=opacity(Lerp(p,q,.5f));
        if (alpha<=.01f) return;
        const ImU32 color=Tint(style,alpha);
        const Vec3 corners[4]={{p.x+ort.x,p.y+ort.y,p.z+ort.z},{q.x+ort.x,q.y+ort.y,q.z+ort.z},
            {q.x-ort.x,q.y-ort.y,q.z-ort.z},{p.x-ort.x,p.y-ort.y,p.z-ort.z}};
        ImVec2 p1,p2,p3,p4;
        if (!proj.Screen({p.x+ort.x,p.y+ort.y,p.z+ort.z},p1) ||
            !proj.Screen({q.x+ort.x,q.y+ort.y,q.z+ort.z},p2) ||
            !proj.Screen({q.x-ort.x,q.y-ort.y,q.z-ort.z},p3) ||
            !proj.Screen({p.x-ort.x,p.y-ort.y,p.z-ort.z},p4)) return;
        // Our wall ribbon uses the opposite side vector to Pathing's Z-up
        // wall strip. Account for its winding without changing existing UVs.
        const float winding=SignedArea(p1,p2,p3)*(style.isWall ? -1.0f : 1.0f);
        if(VisualAttributes::Culled(style.cull,winding))return;
        const float left=std::min({p1.x,p2.x,p3.x,p4.x}),right=std::max({p1.x,p2.x,p3.x,p4.x});
        const float top=std::min({p1.y,p2.y,p3.y,p4.y}),bottom=std::max({p1.y,p2.y,p3.y,p4.y});
        if(right<0 || left>display.x || bottom<0 || top>display.y) return;
        if (!texture || !budget || imageWidth<=0 || imageHeight<=0) {
            if(worldQuad)SubmitWorldQuad(worldQuad,corners,nullptr,nullptr,color);
            else draw->AddQuadFilled(p1,p2,p3,p4,color);
            return;
        }
        const double tile=VisualAttributes::WorldTrailBaseWidth;
        const double offset=std::fmod(std::fmod(phase+from,tile)+tile,tile);
        const float v0=static_cast<float>(1.0-offset/tile);
        const float v1=static_cast<float>(1.0-(offset+to-from)/tile);
        if(worldQuad) {
            const float uv[4][2]={{0,v0},{0,v1},{1,v1},{1,v0}};
            SubmitWorldQuad(worldQuad,corners,uv,texture,color);
        } else draw->AddImageQuad(reinterpret_cast<ImTextureID>(texture),p1,p2,p3,p4,
                                 {0,v0},{0,v1},{1,v1},{1,v0},color);
        --budget;
    };
    auto solidRemainder=[&](double from) {
        if (from>=length) return;
        std::vector<double> cuts{from,length};
        const auto sphereCuts=[&](double radius, Vec3 center) {
            if (radius<0) return;
            const Vec3 offset=Sub(a,center);
            const double aa=Dot(delta,delta),bb=2.0*Dot(offset,delta);
            const double cc=Dot(offset,offset)-radius*radius;
            const double discriminant=bb*bb-4*aa*cc;
            if(discriminant<0) return;
            const double root=std::sqrt(discriminant);
            for(double u:{(-bb-root)/(2*aa),(-bb+root)/(2*aa)}) {
                const double position=u*length;
                if(position>from && position<length) cuts.push_back(position);
            }
        };
        sphereCuts(style.fadeNear<0 ? -1 : style.fadeNear*.0254,avatar);
        sphereCuts(style.fadeFar<0 ? -1 : style.fadeFar*.0254,avatar);
        if(bubbleEnabled) {
            Vec3 center=avatar; center.y+=1.0f;
            sphereCuts(std::max(0.0f,bubbleRadius-bubbleFeather),center);
            sphereCuts(bubbleRadius,center);
        }
        std::sort(cuts.begin(),cuts.end());
        ID3D11ShaderResourceView* saved=texture;
        texture=nullptr;
        for(size_t i=1;i<cuts.size();++i) {
            const double middle=(cuts[i-1]+cuts[i])*.5;
            const Vec3 point=Lerp(a,b,static_cast<float>(middle/length));
            const float alpha=opacity(point);
            const float fraction=style.alpha>.001f ? alpha/style.alpha : 0.0f;
            const unsigned steps=fraction>.01f && fraction<.99f ? 8 : 1;
            for(unsigned j=0;j<steps;++j)
                flat(cuts[i-1]+(cuts[i]-cuts[i-1])*j/steps,
                     cuts[i-1]+(cuts[i]-cuts[i-1])*(j+1)/steps);
        }
        texture=saved;
    };
    if (!texture || !budget || imageWidth<=0 || imageHeight<=0) { solidRemainder(0); return; }
    const double tile=VisualAttributes::WorldTrailBaseWidth;
    double from=0;
    unsigned iteration=0;
    while (from<length && budget && iteration++<512) {
        const double offset=std::fmod(std::fmod(phase+from,tile)+tile,tile);
        const double to=std::min(length,from+std::max(.001,tile-offset));
        if (!(to>from)) break;
        flat(from,to);
        from=to;
    }
    if (from<length) solidRemainder(from);
}
}

bool Renderer::Initialize(AddonAPI_t* api) {
    api_=api; auto* swap = static_cast<IDXGISwapChain*>(api->SwapChain);
    if(!swap || FAILED(swap->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(device_.GetAddressOf())))) return false;
    digests_.Open();mipmapsSupported_=TextureMemory::SupportsMipmaps(device_.Get());
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU=D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.AddressV=D3D11_TEXTURE_ADDRESS_WRAP;
    sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxAnisotropy=1;
    sampler.ComparisonFunc=D3D11_COMPARISON_ALWAYS;
    sampler.MaxLOD=D3D11_FLOAT32_MAX;
    if(FAILED(device_->CreateSamplerState(&sampler,mapSampler_.ReleaseAndGetAddressOf()))) {
        api_->Log(LOGL_WARNING,"Taquito","Could not initialize repeating map trail sampler.");
    }
    return true;
}
void Renderer::BeginMapSampler(const ImDrawList*,const ImDrawCmd* command) {
    auto* renderer=static_cast<Renderer*>(command->UserCallbackData);
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    renderer->device_->GetImmediateContext(context.GetAddressOf());
    context->PSGetSamplers(0,1,renderer->savedMapSampler_.ReleaseAndGetAddressOf());
    auto* sampler=renderer->mapSampler_.Get();
    context->PSSetSamplers(0,1,&sampler);
}
void Renderer::EndMapSampler(const ImDrawList*,const ImDrawCmd* command) {
    auto* renderer=static_cast<Renderer*>(command->UserCallbackData);
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    renderer->device_->GetImmediateContext(context.GetAddressOf());
    auto* sampler=renderer->savedMapSampler_.Get();
    context->PSSetSamplers(0,1,&sampler);
    renderer->savedMapSampler_.Reset();
}

void Renderer::ClearTextures(const char* reason) {
    if(!images_.empty()) { ++textureClears_; textureClearReason_=reason; }
    images_.clear();encodedImages_.clear();pixelImages_.clear();
    uniqueTextures_=sharedTextures_=mipmappedTextures_=0;textureBytes_=textureBytesSaved_=0;
    pendingTextures_.clear(); pendingTextureKeys_.clear();
}
void Renderer::RequestTextureClear() { clearTexturesNextFrame_ = true; }
void Renderer::Shutdown() {
    ClearTextures("shutdown"); digests_.Reset(); savedMapSampler_.Reset(); mapSampler_.Reset(); device_.Reset(); api_=nullptr;
    mapCalibration_={};mapWindowDpi_=mapDpiWidth_=mapDpiHeight_=0;
    nextMapDpiCheck_=0;mapDpiProbeEnabled_=false;
}
void Renderer::UpdateMapCalibration(float interfaceScale,float width,float height,bool useDpi) {
    // Normal Nexus/UI pass only. The Good Render callback reads the cached
    // calibration and never queries windows, settings or the swap chain here.
    const auto now=GetTickCount64();
    if(useDpi && (!mapDpiProbeEnabled_ || now>=nextMapDpiCheck_ ||
                  width!=mapDpiWidth_ || height!=mapDpiHeight_)) {
        mapWindowDpi_=0;
        using WindowDpiFn=UINT (WINAPI*)(HWND);
        // Resolve dynamically: older Windows and compatibility runtimes may
        // not expose this API. No new mandatory DLL import is introduced.
        static const auto getWindowDpi=[]() -> WindowDpiFn {
            const auto user32=GetModuleHandleW(L"user32.dll");
            return user32 ? reinterpret_cast<WindowDpiFn>(GetProcAddress(user32,"GetDpiForWindow")) : nullptr;
        }();
        auto* swap=api_ ? static_cast<IDXGISwapChain*>(api_->SwapChain) : nullptr;
        DXGI_SWAP_CHAIN_DESC desc{};
        if(getWindowDpi && swap && SUCCEEDED(swap->GetDesc(&desc)) && desc.OutputWindow)
            mapWindowDpi_=static_cast<float>(getWindowDpi(desc.OutputWindow));
        nextMapDpiCheck_=now+500; // Monitor/DPI changes settle without polling per asset or frame.
    }
    mapDpiProbeEnabled_=useDpi;mapDpiWidth_=width;mapDpiHeight_=height;
    float nexusScale=0;
    if(useDpi && (!std::isfinite(mapWindowDpi_) || mapWindowDpi_<24 || mapWindowDpi_>768) && api_ && api_->DataLink_Get) {
        const auto* link=static_cast<const NexusLinkData_t*>(api_->DataLink_Get(DL_NEXUS_LINK));
        if(link)nexusScale=link->Scaling;
    }
    mapCalibration_=MapCalibration::Calibrate(interfaceScale,width,height,useDpi,mapWindowDpi_,nexusScale);
}
Renderer::Image* Renderer::Texture(const TacoPack::Pack& pack,const std::string& name) {
    if(!device_||name.empty())return nullptr;
    const auto key=pack.path.string()+"|"+name;
    if(const auto it=images_.find(key);it!=images_.end())return it->second.get();
    // The game-stage callback is cache-only: no archives, decoding, hashing or uploads.
    if(cachedTexturesOnly_) {
        if(pendingTextureKeys_.insert(key).second)pendingTextures_.push_back({pack.path,name,key});
        return nullptr;
    }
    if(newTexturesThisFrame_>=2)return nullptr;
    ++newTexturesThisFrame_;
    const auto started=std::chrono::steady_clock::now();
    std::shared_ptr<Image> image;
    bool reused=false;
    std::vector<unsigned char> bytes;
    if(TacoPack::ExtractAsset(pack.path,name,bytes)) {
        const auto encoded=digests_.Hash(bytes.data(),bytes.size());
        if(!encoded.empty()) {
            const auto found=encodedImages_.find(encoded);
            if(found!=encodedImages_.end()){image=found->second.lock();reused=bool(image);}
        }
        if(!image) {
            Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
            Microsoft::WRL::ComPtr<IWICStream> stream;
            Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
            Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
            Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
            const HRESULT init=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            if(bytes.size()<=std::numeric_limits<DWORD>::max()&&
               SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))&&
               SUCCEEDED(factory->CreateStream(&stream))&&
               SUCCEEDED(stream->InitializeFromMemory(bytes.data(),static_cast<DWORD>(bytes.size())))&&
               SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder))&&
               SUCCEEDED(decoder->GetFrame(0,&frame))&&SUCCEEDED(factory->CreateFormatConverter(&converter))&&
               SUCCEEDED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) {
                UINT w=0,h=0;converter->GetSize(&w,&h);
                if(w&&h&&w<=4096&&h<=4096) {
                    std::vector<unsigned char> pixels(static_cast<size_t>(w)*h*4);
                    if(SUCCEEDED(converter->CopyPixels(nullptr,w*4,static_cast<UINT>(pixels.size()),pixels.data()))) {
                        const auto digest=digests_.Hash(pixels.data(),pixels.size());
                        const auto pixelKey=digest.empty()?std::string{}:std::to_string(w)+"x"+std::to_string(h)+":"+digest;
                        if(!pixelKey.empty()) {
                            const auto found=pixelImages_.find(pixelKey);
                            if(found!=pixelImages_.end()){image=found->second.lock();reused=bool(image);}
                        }
                        if(!image) {
                            auto upload=TextureMemory::Create(device_.Get(),pixels.data(),w,h,prepareMipmaps_&&mipmapsSupported_);
                            if(upload.view) {
                                image=std::make_shared<Image>();image->view=std::move(upload.view);
                                image->width=static_cast<int>(w);image->height=static_cast<int>(h);
                                image->bytes=upload.bytes;image->mipLevels=upload.levels;
                                image->mapColor=MapTrailVisuals::SampleColor(pixels.data(),static_cast<size_t>(w)*h);
                                ++textureLoads_;++uniqueTextures_;textureBytes_+=image->bytes;
                                if(image->mipLevels>1)++mipmappedTextures_;
                                else if(prepareMipmaps_&&(w>1||h>1))++mipmapFallbacks_;
                                if(!pixelKey.empty())pixelImages_[pixelKey]=image;
                            }
                        }
                    }
                }
            }
            if(SUCCEEDED(init))CoUninitialize();
        }
        if(image&&!encoded.empty())encodedImages_[encoded]=image;
    }
    if(reused){++sharedTextures_;textureBytesSaved_+=image->bytes;}
    if(!image)++textureFailures_;
    lastTextureLoadMs_=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
    maxTextureLoadMs_=std::max(maxTextureLoadMs_,lastTextureLoadMs_);
    auto* result=image.get();images_.emplace(key,std::move(image));return result;
}

void Renderer::Draw(const std::vector<TacoPack::Pack>& packs, const Mumble::Data* m,
                    const Mumble::Identity* identity, bool world, bool mini, bool big,
                    float miniIconSize, float bigIconSize, float miniTrailSize, float bigTrailSize,
                    float worldIconSize, float worldTrailSize,
                    bool playerBubble, float bubbleRadius, float bubbleFeather, bool blishMapTrails,
                    float worldMarkerDistance,float worldTrailDistance,const WorldPass* worldPass,float verticalOffset,const AssetSelection::Index* selection) {
    // ImGui stores raw SRV pointers in its draw list. A menu click later in the
    // same frame must not release a texture until those commands are consumed.
    cachedTexturesOnly_=worldPass && worldPass->cachedTexturesOnly;
    const bool worldGeometry=!worldPass || worldPass->geometry;
    const bool screenOverlays=!worldPass || worldPass->screenOverlays;
    const auto worldQuad=worldPass ? worldPass->worldQuad : nullptr;
    if(worldGeometry)worldTrailSegments_ = 0;
    const uint32_t map=m && m->UITick ? m->Context.MapID : 0;
    // Include loss of the playable map: release resources before returning.
    // This runs at frame start, before any new SRV draw commands are queued.
    if(cachedTexturesOnly_) {
        // Cache maintenance belongs to the normal Nexus pass, after the service
        // has consumed its earlier draw list. Do not use a previous map's cache.
        if(clearTexturesNextFrame_ || map!=lastMap_)return;
    } else {
        prepareMipmaps_=worldPass&&worldPass->prepareMipmaps;
        newTexturesThisFrame_=0;
        if(clearTexturesNextFrame_) { ClearTextures("pack reload"); clearTexturesNextFrame_=false; }
        if(map!=lastMap_ || (!map && !images_.empty())) { ClearTextures(map ? "map changed" : "map unavailable"); lastMap_=map; }
        // Warm requests made by the earlier callback; share the existing two-load
        // frame budget with normal map/sticky/fallback rendering.
        while(map && !pendingTextures_.empty() && newTexturesThisFrame_<2) {
            auto request=std::move(pendingTextures_.front());pendingTextures_.pop_front();
            pendingTextureKeys_.erase(request.key);
            TacoPack::Pack pack;pack.path=std::move(request.pack);
            Texture(pack,request.name);
        }
    }
    selectedMarkers_=selection ? selection->Markers() : 0;
    selectedTrails_=selection ? selection->Trails() : 0;
    if(!cachedTexturesOnly_ && device_) {
        const auto size=ImGui::GetIO().DisplaySize;
        UpdateMapCalibration(identity ? UIScale(identity->UISize) : 1.0f,size.x,size.y,AppSettings::Get().mapDpiScaling);
    }
    if(!map || !device_ || (!world&&!mini&&!big) || (selection&&!selectedMarkers_&&!selectedTrails_)) return;
    unsigned worldTileBudget = 4096; // World rendering retains its existing tile limit.
    auto io=ImGui::GetIO(); auto* draw=worldPass && worldPass->drawList ? worldPass->drawList : ImGui::GetBackgroundDrawList();
    const auto* frameCamera=worldPass ? worldPass->camera : nullptr;
    const Vec3 avatar=V(m->AvatarPosition),cam=frameCamera ? frameCamera->position : V(m->CameraPosition);
    Projection proj; proj.cam=cam; proj.forward=Normal(frameCamera ? frameCamera->front : V(m->CameraFront));
    proj.right=Normal(Cross(frameCamera ? frameCamera->up : Vec3{0,1,0},proj.forward));
    if(frameCamera && Dot(proj.right,proj.right)<.5f)
        proj.right=Normal(Cross(std::abs(proj.forward.y)>.9f ? Vec3{0,0,1} : Vec3{0,1,0},proj.forward));
    proj.up=Normal(Cross(proj.forward,proj.right));
    proj.cx=io.DisplaySize.x*.5f; proj.cy=io.DisplaySize.y*.5f;
    // Use the live vertical FOV for world projection whenever Mumble provides it.
    const float fov = frameCamera ? frameCamera->fov :
        identity && std::isfinite(identity->FOV) && identity->FOV > .1f && identity->FOV < Pi-.1f ? identity->FOV : DefaultFovRadians;
    proj.focal=io.DisplaySize.y*.5f/std::tan(fov*.5f);
    proj.valid=Dot(proj.forward,proj.forward)>.5f && Dot(proj.right,proj.right)>.5f;
    if(frameCamera) {
        proj.viewProjection=frameCamera->viewProjection;
        // A supplied matrix also handles looking straight up/down; no derived
        // world-up cross product is needed for its screen projection.
        proj.valid=frameCamera->viewProjection && Dot(proj.forward,proj.forward)>.5f;
    }
    // The same conversion applies to both native maps. Opening the fullscreen
    // map changes its bounds/center/zoom, never its UI/DPI calibration.
    const float mapUI=mapCalibration_.scale;
    const auto& c=m->Context.Compass;
    MapProjection mp;
    if(c.Scale>.001f && c.Width>0 && c.Height>0) {
        mp.avatar=avatar; mp.scale=mapUI/c.Scale;
        mp.rotation=m->Context.IsCompassRotating && !m->Context.IsMapOpen ? c.Rotation : 0;
        mp.offset={c.Center.X-c.PlayerPosition.X,c.Center.Y-c.PlayerPosition.Y};
        if(m->Context.IsMapOpen) { mp.min={0,0}; mp.max=io.DisplaySize; }
        else { float w=c.Width*mapUI,h=c.Height*mapUI; float bottom=(identity && identity->UISize==Mumble::EUIScale::Small ? 33.0f:37.0f)*mapUI;
            mp.min={io.DisplaySize.x-w,m->Context.IsCompassTopRight ? 1.0f : io.DisplaySize.y-h-bottom};
            mp.max={io.DisplaySize.x,mp.min.y+h}; }
        mp.center={(mp.min.x+mp.max.x)*.5f,(mp.min.y+mp.max.y)*.5f}; mp.valid=true;
    }
    const auto preview=worldPass ? worldPass->triggerPreview : TriggerRange::Options{};
    const float rangeMultiplier=TriggerRange::Clamp(preview.multiplier),infoMultiplier=TriggerRange::Clamp(preview.infoMultiplier);
    // Independent of marker artwork (including hidden/zero-alpha icons), but
    // obey view visibility, ownership, category selection and the world pass.
    const bool canDrawWorldRanges=!worldPass||!worldPass->requirePreviewDepth||worldQuad;
    unsigned worldTriggerBudget=preview.world&&world&&worldGeometry&&proj.valid&&!m->Context.IsMapOpen&&canDrawWorldRanges ? 48u : 0u;
    unsigned mapTriggerBudget=mp.valid&&(m->Context.IsMapOpen ? big&&preview.map : mini&&preview.mini) ? 128u : 0u;
    const float mapIconMultiplier = m->Context.IsMapOpen ? bigIconSize : miniIconSize;
    const float mapTrailMultiplier = m->Context.IsMapOpen ? bigTrailSize : miniTrailSize;
    const auto mapDisplaySize = [&](const TacoPack::Style& style,float multiplier) {
        const float zoom = style.scaleWithZoom ? 1.0f/c.Scale : 1.0f;
        return style.mapSize * zoom * mapUI * multiplier;
    };
    // Pick the screen copy before drawing world markers so only the displayed
    // copy can hide its original. World fade is independent of sticky range.
    const TacoPack::Pack* stickyPack = nullptr;
    const TacoPack::Marker* stickyMarker = nullptr;
    float stickyNearestMeters = std::numeric_limits<float>::infinity();
    Image* stickyImage = nullptr;
    if (world && !m->Context.IsMapOpen && io.DisplaySize.x>0 && io.DisplaySize.y>0) {
        for (const auto& pack : packs) for (const auto& p : AssetSelection::Markers(pack,selection)) {
            if (p.map!=map || !p.style.inWorld || !AttributeRuntime::Visible(p) || p.asset.empty() ||
                std::clamp(p.style.alpha,0.0f,1.0f)<=.01f || (CheckpointRuntime::Tint(p,p.style.tint)&255u)==0) continue;
            const Vec3 delta=Sub(p.position,avatar);
            const float distance=std::sqrt(Dot(delta,delta));
            if (distance<stickyNearestMeters && TacoPack::StickyWithinDistance(p.style,distance)) {
                stickyNearestMeters=distance; stickyPack=&pack; stickyMarker=&p;
            }
        }
        if (stickyMarker && stickyPack) stickyImage=Texture(*stickyPack,stickyMarker->asset);
        // A missing or not-yet-loaded screen image must not hide its original.
        if (!stickyImage) { stickyPack=nullptr; stickyMarker=nullptr; }
    }
    const TacoPack::Marker* hoveredMarker = nullptr;
    for(const auto& pack:packs) {
        if((blishMapTrails || mapSampler_) && mp.valid && (m->Context.IsMapOpen ? big : mini)) {
            if(!blishMapTrails) draw->AddCallback(BeginMapSampler,this);
            for(const auto& t:AssetSelection::Trails(pack,selection)) {
                if(!t.geometryResident || t.map!=map || !AttributeRuntime::Visible(t) ||
                    !(m->Context.IsMapOpen ? t.style.bigMap : t.style.miniMap)) continue;
                Image* img=Texture(pack,t.texture);
                // Loading/missing textures never become opaque colored bands.
                if(!img) continue;
                const ImU32 lineColor=blishMapTrails ?
                    Tint(MapTrailVisuals::LineColor(img->mapColor,CheckpointRuntime::Tint(t,t.style.tint)),t.style.alpha) : 0;
                const float lineWidth=blishMapTrails ? MapTrailVisuals::LineWidth(mapUI,mapTrailMultiplier) : 0;
                draw->PushClipRect(mp.min,mp.max,true);
                // Native maps always show complete eligible trail strips. World
                // checkpoint reveal timing must not add work to this path.
                for(const auto& strip:t.strips) {
                    double phase=0;
                    for(size_t i=1;i<strip.size();++i) {
                        const Vec3 worldStart=strip[i-1],worldEnd=strip[i];
                        ImVec2 a=mp.Screen(worldStart), b=mp.Screen(worldEnd);
                        const ImVec2 original=a;
                        const float fullLength=std::hypot(b.x-a.x,b.y-a.y);
                        if(Clip(a,b,mp.min,mp.max)) {
                            if(blishMapTrails) {
                                draw->AddLine(a,b,lineColor,lineWidth);
                            } else {
                                const float width=VisualAttributes::MapTrailWidth(mapDisplaySize(t.style,mapTrailMultiplier),t.style.trailScale);
                                const double tile=VisualAttributes::TileLength(width,img ? img->width : 0,img ? img->height : 0,1.0);
                                MapTrailRibbon::Draw(draw,a,b,width,
                                    Tint(CheckpointRuntime::Tint(t,t.style.tint),t.style.alpha),reinterpret_cast<ImTextureID>(img->view.Get()),img->width,img->height,
                                    phase+std::hypot(a.x-original.x,a.y-original.y)
                                        + VisualAttributes::AnimationOffset(ImGui::GetTime(),t.style.animSpeed,tile));
                            }
                        }
                        if(std::isfinite(fullLength)) phase+=fullLength;
                    }
                }
                draw->PopClipRect();
            }
            if(!blishMapTrails) draw->AddCallback(EndMapSampler,this);
        }
        for(const auto& t:AssetSelection::Trails(pack,selection)) {
            if(!t.geometryResident || t.map!=map || !AttributeRuntime::Visible(t)) continue;
            bool inWorld=world && worldGeometry && proj.valid && t.style.inWorld && !m->Context.IsMapOpen;
            if(!inWorld) continue;
            Image* img=Texture(pack,t.texture); auto* texture=img ? img->view.Get():nullptr;
            if(cachedTexturesOnly_ && !img)continue;
            // The map clip applies only to map geometry. Applying it before
            // the world pass clipped every visible world trail to the compass.
            auto trailStyle=t.style;trailStyle.tint=CheckpointRuntime::Tint(t,t.style.tint);
            VisualAttributes::ScaleFade(trailStyle,worldTrailDistance);
            if(inWorld) for(const auto& strip:t.strips) {
                double phase=0;const double reveal=CheckpointRuntime::RevealLimit(t,strip,false);
                for(size_t i=1;i<strip.size();++i) {
                    Vec3 start=strip[i-1], end=strip[i];
                    // World distance belongs to the complete strip, even when
                    // this segment is behind the camera or cannot be projected.
                    const double fullLength=std::sqrt(static_cast<double>(Dot(Sub(end,start),Sub(end,start))));
                    if(!std::isfinite(fullLength)) continue;
                    const double segmentPhase=phase;
                    phase+=fullLength;
                    if(segmentPhase>=reveal)break;
                    if(phase>reveal)end=Lerp(start,end,static_cast<float>((reveal-segmentPhase)/fullLength));
                    start.y+=verticalOffset;end.y+=verticalOffset;const Vec3 originalStart=start;
                    if(!ClipNear(proj,start,end)) continue;
                    ImVec2 a{},b{};
                    if(!proj.Screen(start,a) || !proj.Screen(end,b)) continue;
                    if(t.style.alpha>.01f && Clip(a,b,{0,0},io.DisplaySize)) {
                        ++worldTrailSegments_;
                        // A horizontal cross-vector keeps the ribbon's face up
                        // while its four corners are projected independently.
                        const float width=VisualAttributes::WorldTrailWidth(t.style.trailScale,worldTrailSize);
                        if(!(width>0)) continue;
                        const double tile=VisualAttributes::WorldTrailBaseWidth;
                        GroundRibbon(draw,proj,avatar,start,end,width,
                            trailStyle,texture,img ? img->width : 0,img ? img->height : 0,
                            segmentPhase+std::sqrt(static_cast<double>(Dot(Sub(start,originalStart),Sub(start,originalStart))))
                                + VisualAttributes::AnimationOffset(ImGui::GetTime(),t.style.animSpeed,tile),
                            worldTileBudget,io.DisplaySize,playerBubble,bubbleRadius,bubbleFeather,worldQuad);
                    }
                }
            }

        }
        for(const auto& p:AssetSelection::Markers(pack,selection)) {
            if(p.map!=map || !AttributeRuntime::Visible(p)) continue;
            if(worldTriggerBudget||mapTriggerBudget) {
                const auto radii=MarkerActions::Preview(p.style,rangeMultiplier,infoMultiplier,preview.includeAlternatives);
                const auto drawRange=[&](float radius,ImU32 color,float width) {
                    if(radius<=0)return;
                    if(worldTriggerBudget)DrawWorldTrigger(draw,proj,io.DisplaySize,p.position,radius,worldTriggerBudget,color,width,worldQuad);
                    if(mapTriggerBudget)DrawMapTrigger(draw,mp,p.position,radius,mapTriggerBudget,color,width);
                };
                drawRange(radii.trigger,TriggerRange::TriggerColor,1.9f);
                drawRange(radii.info,TriggerRange::InfoColor,1.15f);
            }
            bool inWorld=world && worldGeometry && proj.valid && p.style.inWorld && !m->Context.IsMapOpen &&
                !(&p==stickyMarker && p.style.stickyHideOriginal);
            bool onMap=mp.valid && (m->Context.IsMapOpen ? big && p.style.bigMap : mini && p.style.miniMap);
            if(!inWorld && !onMap) continue;
            const auto markerTint=CheckpointRuntime::Tint(p,p.style.tint);
            Image* image=Texture(pack,p.asset);
            if(cachedTexturesOnly_ && !image)continue;
            auto drawMarker=[&](ImVec2 pos,float half,float alpha,bool worldFacing=false) {
                if(alpha<=.01f) return;
                // Camera-facing quads always have clockwise screen winding.
                if(worldFacing && VisualAttributes::Culled(p.style.cull,1.0f))return;
                if(worldFacing && worldQuad && image) {
                    Vec3 center=p.position;center.y+=p.style.height+AttributeRuntime::BounceOffset(p)+verticalOffset;
                    const float halfWorld=half*proj.Depth(center)/proj.focal;
                    const Vec3 right={proj.right.x*halfWorld,proj.right.y*halfWorld,proj.right.z*halfWorld};
                    const Vec3 up={proj.up.x*halfWorld,proj.up.y*halfWorld,proj.up.z*halfWorld};
                    const Vec3 corners[4]={{center.x-right.x+up.x,center.y-right.y+up.y,center.z-right.z+up.z},
                        {center.x+right.x+up.x,center.y+right.y+up.y,center.z+right.z+up.z},
                        {center.x+right.x-up.x,center.y+right.y-up.y,center.z+right.z-up.z},
                        {center.x-right.x-up.x,center.y-right.y-up.y,center.z-right.z-up.z}};
                    SubmitWorldQuad(worldQuad,corners,nullptr,image->view.Get(),Tint(markerTint,alpha));
                    return;
                }
                if(image) draw->AddImage(reinterpret_cast<ImTextureID>(image->view.Get()),{pos.x-half,pos.y-half},{pos.x+half,pos.y+half},{0,0},{1,1},Tint(markerTint,alpha));
                else draw->AddCircleFilled(pos,std::max(half,3.0f),Tint(markerTint,alpha));
            };
            if(inWorld) {
                Vec3 point=p.position; point.y+=p.style.height+AttributeRuntime::BounceOffset(p)+verticalOffset;
                ImVec2 screen; float depth=proj.Depth(point);
                const float opacity=VisualAttributes::Opacity(p.style,std::sqrt(Dot(Sub(point,avatar),Sub(point,avatar))),worldMarkerDistance) *
                    Bubble(point,avatar,playerBubble && p.style.canFade,bubbleRadius,bubbleFeather);
                if (image && opacity>.01f && p.style.hasRotation && depth>.05f) {
                    // XML rotation is Z-up; convert only the rotated image offsets
                    // to Mumble's Y-up world. Sticky/map images use their own placement.
                    float half=VisualAttributes::WorldMarkerHalfSize(proj.focal,depth,p.style,worldIconSize)*depth/proj.focal;
                    ImVec2 corners[4];Vec3 worldCorners[4];
                    const Vec3 local[4]={{-half,half,0},{half,half,0},{half,-half,0},{-half,-half,0}};
                    bool valid=true;
                    for (int i=0;i<4;++i) {
                        const Vec3 r=VisualAttributes::WorldMarkerOffset(local[i],p.style.rotation);
                        worldCorners[i]={point.x+r.x,point.y+r.y,point.z+r.z};
                        valid &= proj.Screen(worldCorners[i],corners[i]);
                    }
                    if (valid && !VisualAttributes::Culled(p.style.cull,SignedArea(corners[0],corners[1],corners[2]))) {
                        if(worldQuad)SubmitWorldQuad(worldQuad,worldCorners,nullptr,image->view.Get(),Tint(markerTint,opacity));
                        else draw->AddImageQuad(reinterpret_cast<ImTextureID>(image->view.Get()),
                            corners[0],corners[1],corners[2],corners[3],{0,0},{1,0},{1,1},{0,1},Tint(markerTint,opacity));
                    }
                } else if(proj.Screen(point,screen) && screen.x>=-200 && screen.y>=-200 && screen.x<=io.DisplaySize.x+200 && screen.y<=io.DisplaySize.y+200)
                    drawMarker(screen,VisualAttributes::WorldMarkerHalfSize(proj.focal,depth,p.style,worldIconSize),opacity,true);
            }
            if(onMap) {
                ImVec2 screen=mp.Screen(p.position);
                if(mp.Inside(screen,40)) { draw->PushClipRect(mp.min,mp.max,true);
                    float half=std::clamp(mapDisplaySize(p.style,mapIconMultiplier)*.5f,1.0f,256.0f);
                    drawMarker(screen,half,p.style.alpha); draw->PopClipRect();
                    if (io.MousePos.x>=screen.x-half && io.MousePos.x<=screen.x+half &&
                        io.MousePos.y>=screen.y-half && io.MousePos.y<=screen.y+half && mp.Inside(io.MousePos))
                        hoveredMarker=&p;
                }
            }
        }
    }
    if (screenOverlays && hoveredMarker) {
        const auto* title=TacoPack::Attribute(hoveredMarker->style,"tip-name");
        const auto* detail=TacoPack::Attribute(hoveredMarker->style,"tip-description");
        // An explicitly empty title disables the tooltip, as in Pathing.
        if ((!title || !title->empty()) && ((title && !title->empty()) ||
            (detail && !detail->empty()) || hoveredMarker->category)) {
            ImGui::BeginTooltip();
            const char* heading=title ? title->c_str() :
                (hoveredMarker->category ? hoveredMarker->category->name.c_str() : "Marker");
            ImGui::TextUnformatted(heading);
            const auto delta=Sub(hoveredMarker->position,avatar);
            ImGui::Text("%.1f m",std::sqrt(Dot(delta,delta)));
            if (detail && !detail->empty()) { ImGui::Separator(); ImGui::TextWrapped("%s",detail->c_str()); }
            ImGui::EndTooltip();
        }
    }
    if(screenOverlays && stickyMarker && stickyImage) {
        Image* image=stickyImage;
        if(image && io.DisplaySize.x > 0 && io.DisplaySize.y > 0) {
            const auto& style=stickyMarker->style;
            const float scale=std::clamp(style.stickyScale,0.01f,10.0f);
            float width=image->width*scale, height=image->height*scale;
            // Keep the image fully on-screen without distorting its aspect ratio.
            const float margin=std::min(12.0f,std::min(io.DisplaySize.x,io.DisplaySize.y)*.05f);
            const float availableWidth=io.DisplaySize.x-2.0f*margin;
            const float availableHeight=io.DisplaySize.y-2.0f*margin;
            const float fit=std::min({1.0f,availableWidth/width,availableHeight/height});
            width*=fit; height*=fit;
            const float x=std::clamp(io.DisplaySize.x*.5f+style.stickyX,
                margin+width*.5f,io.DisplaySize.x-margin-width*.5f);
            const float y=std::clamp(io.DisplaySize.y*.5f-style.stickyY,
                margin+height*.5f,io.DisplaySize.y-margin-height*.5f);
            draw->AddImage(reinterpret_cast<ImTextureID>(image->view.Get()),
                {x-width*.5f,y-height*.5f},{x+width*.5f,y+height*.5f},
                {0,0},{1,1},Tint(CheckpointRuntime::Tint(*stickyMarker,style.tint),style.alpha));
        }
    }
}
