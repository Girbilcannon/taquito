#pragma once
#include <Windows.h>
#include <bcrypt.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>

#pragma comment(lib,"bcrypt.lib")

namespace TextureMemory {
// Indexes retain only SHA-256 digests, never decoded pixels or archive bytes.
// If CNG is unavailable (including a partial Wine implementation), callers
// bypass sharing rather than substituting a weaker hash or guessing equality.
class Digests {
    BCRYPT_ALG_HANDLE algorithm_=nullptr;
public:
    void Open(){Reset();if(BCryptOpenAlgorithmProvider(&algorithm_,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)algorithm_=nullptr;}
    void Reset(){if(algorithm_)BCryptCloseAlgorithmProvider(algorithm_,0);algorithm_=nullptr;}
    ~Digests(){Reset();}
    Digests()=default;
    Digests(const Digests&)=delete;
    Digests& operator=(const Digests&)=delete;
    std::string Hash(const unsigned char* data,size_t size)const {
        if(!algorithm_||!data||!size||size>std::numeric_limits<ULONG>::max())return {};
        BCRYPT_HASH_HANDLE hash=nullptr;
        if(BCryptCreateHash(algorithm_,&hash,nullptr,0,nullptr,0,0)<0)return {};
        unsigned char digest[32]{};
        const bool ok=BCryptHashData(hash,const_cast<PUCHAR>(data),static_cast<ULONG>(size),0)>=0&&
            BCryptFinishHash(hash,digest,sizeof(digest),0)>=0;
        BCryptDestroyHash(hash);
        if(!ok)return {};
        constexpr char hex[]="0123456789abcdef";
        std::string result(64,'0');
        for(size_t i=0;i<32;++i){result[i*2]=hex[digest[i]>>4];result[i*2+1]=hex[digest[i]&15];}
        return result;
    }
};
inline uint64_t Bytes(unsigned width,unsigned height,unsigned levels) {
    uint64_t bytes=0;
    for(unsigned i=0;i<levels;++i){bytes+=uint64_t(width)*height*4;width=std::max(1u,width/2);height=std::max(1u,height/2);}
    return bytes;
}
inline unsigned Levels(unsigned width,unsigned height) {
    unsigned levels=1;while(width>1||height>1){width=std::max(1u,width/2);height=std::max(1u,height/2);++levels;}return levels;
}
inline bool SupportsMipmaps(ID3D11Device* device) {
    UINT support=0;
    constexpr UINT required=D3D11_FORMAT_SUPPORT_TEXTURE2D|D3D11_FORMAT_SUPPORT_SHADER_SAMPLE|
        D3D11_FORMAT_SUPPORT_RENDER_TARGET|D3D11_FORMAT_SUPPORT_MIP_AUTOGEN;
    return device&&SUCCEEDED(device->CheckFormatSupport(DXGI_FORMAT_R8G8B8A8_UNORM,&support))&&
        (support&required)==required;
}
struct Upload {
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    unsigned levels=0;
    uint64_t bytes=0;
};
inline Upload Create(ID3D11Device* device,const unsigned char* pixels,unsigned width,unsigned height,bool mipmaps) {
    Upload result;
    if(!device||!pixels||!width||!height||width>4096||height>4096)return result;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=width;desc.Height=height;desc.MipLevels=1;desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;
    desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    const auto levels=Levels(width,height);
    if(mipmaps&&levels>1) {
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(context.GetAddressOf());
        if(context) {
            auto chain=desc;chain.MipLevels=0;chain.Usage=D3D11_USAGE_DEFAULT;
            chain.BindFlags|=D3D11_BIND_RENDER_TARGET;chain.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
            Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
            if(SUCCEEDED(device->CreateTexture2D(&chain,nullptr,texture.GetAddressOf()))&&
               SUCCEEDED(device->CreateShaderResourceView(texture.Get(),nullptr,result.view.GetAddressOf()))) {
                context->UpdateSubresource(texture.Get(),0,nullptr,pixels,width*4,0);
                context->GenerateMips(result.view.Get());
                result.levels=levels;result.bytes=Bytes(width,height,levels);return result;
            }
            result.view.Reset();
        }
    }
    // Old devices/failed allocations still draw using the previous resource path.
    D3D11_SUBRESOURCE_DATA initial{};initial.pSysMem=pixels;initial.SysMemPitch=width*4;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    if(SUCCEEDED(device->CreateTexture2D(&desc,&initial,texture.GetAddressOf()))&&
       SUCCEEDED(device->CreateShaderResourceView(texture.Get(),nullptr,result.view.GetAddressOf()))) {
        result.levels=1;result.bytes=Bytes(width,height,1);
    }
    return result;
}
}
