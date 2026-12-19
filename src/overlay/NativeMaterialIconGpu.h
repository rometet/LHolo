#pragma once
#include "ui/NativeMaterialIconQueue.h"
#include "ui/BlockIcon.h"
#include "ui/BlockIconStore.h"
#include "resourcepacks/WorldPackReloadState.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <map>
#include <cstring>
#include <cstdlib>

namespace lholo::overlay {
// finish() may retire the readback before the mapping leaves scope.
struct NativeIconUnmap {
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    NativeIconUnmap(ID3D11DeviceContext* ctx, Microsoft::WRL::ComPtr<ID3D11Texture2D> const& tex)
        : context(ctx),texture(tex) {}
    NativeIconUnmap(NativeIconUnmap const&)=delete;
    NativeIconUnmap& operator=(NativeIconUnmap const&)=delete;
    ~NativeIconUnmap(){context->Unmap(texture.Get(),0);}
};

class NativeMaterialIconGpu {
    using Key=ui::native_icons::Key;
    using Batch=ui::native_icons::Batch;
    template<class T> using Com=Microsoft::WRL::ComPtr<T>;
    struct Entry {Com<ID3D11ShaderResourceView> texture;std::uint64_t used{},retryAfter{};};
    struct Readback {Batch batch;Com<ID3D11Texture2D> texture;bool bgra{};std::uint64_t start{};};
    std::map<Key,Entry> entries;
    std::optional<Readback> readback;
    ID3D11Device* identity{};
    std::uint64_t revision{},now{};
    bool active{};
    unsigned width{},height{};
    std::uint64_t captured{},failed{};
    static constexpr std::size_t Capacity=512;
    void put(Key const& key,Com<ID3D11ShaderResourceView> texture){
        if(entries.size()>=Capacity && !entries.contains(key)){
            auto oldest=std::min_element(entries.begin(),entries.end(),[](auto const& a,auto const& b){return a.second.used<b.second.used;});
            if(oldest!=entries.end())entries.erase(oldest);
        }
        bool const ready=bool(texture);
        entries.insert_or_assign(key,Entry{std::move(texture),now,ready?0:now+2000});
    }
    void finish(bool failed){
        if(!readback)return;
        if(failed){this->failed+=readback->batch.keys.size();for(auto const& key:readback->batch.keys)put(key,{});}
        ui::native_icons::queue().complete(readback->batch);readback.reset();
    }
    void poll(ID3D11Device* device,ID3D11DeviceContext* context){
        using namespace ui::native_icons;
        if(!readback)return;
        auto& r=*readback;
        if(now-r.start>1000){finish(true);return;}
        D3D11_MAPPED_SUBRESOURCE mapped{};
        auto hr=context->Map(r.texture.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped);
        if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return;
        if(FAILED(hr)){finish(true);return;}
        NativeIconUnmap unmap{context,r.texture};
        auto const* base=static_cast<std::uint8_t const*>(mapped.pData);
        auto pixel=[&](unsigned x,unsigned y){return base+std::size_t(y)*mapped.RowPitch+x*4;};
        bool valid=base && mapped.RowPitch>=r.batch.captureWidth()*4 &&
            markerMatches(pixel(1,1),r.bgra,true) &&
            markerMatches(pixel(r.batch.captureWidth()-2,Height-2),r.bgra,false);
        std::vector<std::array<std::uint8_t,Tile*Tile*4>> images;
        std::vector<bool> useful(r.batch.keys.size());
        if(valid){
            images.resize(r.batch.keys.size());
            for(std::size_t i=0;i<images.size();++i){
                if(!r.batch.valid[i])continue;
                auto const x0=Gutter+unsigned(i)*Pitch;
                auto bg=pixel(x0+1,Gutter+1);
                unsigned differing{};
                for(unsigned y=0;y<Tile;++y)for(unsigned x=0;x<Tile;++x){
                    auto p=pixel(x0+x,Gutter+y);
                    auto* out=images[i].data()+(std::size_t(y)*Tile+x)*4;
                    out[0]=p[r.bgra?2:0];out[1]=p[1];out[2]=p[r.bgra?0:2];out[3]=255;
                    int diff=0;for(unsigned c=0;c<3;++c)diff+=std::abs(int(p[c])-int(bg[c]));
                    if(diff>24)++differing;
                }
                useful[i]=differing>=16;
            }
        }
        if(!valid){finish(true);return;}
        for(std::size_t i=0;i<r.batch.keys.size();++i){
            Com<ID3D11ShaderResourceView> view;
            if(useful[i]){
                D3D11_TEXTURE2D_DESC desc{};desc.Width=desc.Height=Tile;desc.MipLevels=desc.ArraySize=1;
                desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.Usage=D3D11_USAGE_IMMUTABLE;
                desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA data{images[i].data(),Tile*4,0};
                Com<ID3D11Texture2D> texture;
                if(SUCCEEDED(device->CreateTexture2D(&desc,&data,&texture)))
                    device->CreateShaderResourceView(texture.Get(),nullptr,&view);
            }
            if(view)++captured;else ++failed;
            put(r.batch.keys[i],std::move(view));
        }
        finish(false);
    }
public:
    void reset(){ui::native_icons::queue().reset();entries.clear();readback.reset();identity=nullptr;revision=0;active=false;width=height=0;}
    std::pair<std::uint64_t,std::uint64_t> stats() const {return {captured,failed};}
    void inactive(){ui::native_icons::queue().reset();readback.reset();active=false;}
    void beginFrame(ID3D11Device* device,ID3D11DeviceContext* context,ID3D11RenderTargetView* target,
                    bool menu,std::uint64_t time){
        using namespace ui::native_icons;
        now=time;active=false;
        auto lease=resourcepacks::state().enter(resourcepacks::Role::IconRender);
        if(!lease){queue().reset();return;}
        auto const gen=ui::icons::store().revision();
        if(identity!=device || revision!=gen){reset();identity=device;revision=gen;}
        if(!menu || !device || !context || !target){inactive();return;}
        Com<ID3D11Resource> resource;target->GetResource(&resource);
        Com<ID3D11Texture2D> back;
        if(!resource || FAILED(resource.As(&back))){inactive();return;}
        D3D11_TEXTURE2D_DESC desc{};back->GetDesc(&desc);
        bool bgra=desc.Format==DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        bool rgba=desc.Format==DXGI_FORMAT_R8G8B8A8_UNORM || desc.Format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        if((!bgra && !rgba) || desc.SampleDesc.Count!=1 || desc.Width<800 || desc.Height<600){inactive();return;}
        if(width!=desc.Width || height!=desc.Height){inactive();width=desc.Width;height=desc.Height;}
        active=true;
        queue().configure(gen,desc.Width,desc.Height,true,now);
        poll(device,context);
        if(readback)return;
        auto batch=queue().takeRendered();if(!batch)return;
        if(batch->generation!=gen || batch->width!=desc.Width || batch->height!=desc.Height ||
           now-batch->time>200 || batch->keys.empty() || batch->valid.size()!=batch->keys.size() ||
           batch->x+batch->captureWidth()>desc.Width || batch->y+Height>desc.Height){
            queue().complete(*batch);return;
        }
        if(std::none_of(batch->valid.begin(),batch->valid.end(),[](bool valid){return valid;})){
            failed+=batch->keys.size();for(auto const& key:batch->keys)put(key,{});queue().complete(*batch);return;
        }
        D3D11_TEXTURE2D_DESC staging{};staging.Width=batch->captureWidth();staging.Height=Height;
        staging.MipLevels=staging.ArraySize=1;staging.Format=desc.Format;staging.SampleDesc.Count=1;
        staging.Usage=D3D11_USAGE_STAGING;staging.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Com<ID3D11Texture2D> copy;
        if(FAILED(device->CreateTexture2D(&staging,nullptr,&copy))){
            for(auto const& key:batch->keys)put(key,{});queue().complete(*batch);return;
        }
        D3D11_BOX region{batch->x,batch->y,0,batch->x+batch->captureWidth(),batch->y+Height,1};
        context->CopySubresourceRegion(copy.Get(),0,0,0,0,back.Get(),0,&region);
        resourcepacks::state().submitted(resourcepacks::Domain::Icons);
        readback.emplace(Readback{std::move(*batch),std::move(copy),bgra,now});
    }
    ui::BlockIconView lookup(std::string_view item,int aux){
        if(!active || item.empty())return {};
        auto lease=resourcepacks::state().enter(resourcepacks::Role::IconRender);
        if(!lease || ui::icons::store().revision()!=revision)return {};
        Key key{std::string(item),aux};
        if(auto found=entries.find(key);found!=entries.end()){
            found->second.used=now;
            if(found->second.texture){
                resourcepacks::state().submitted(resourcepacks::Domain::Icons);
                return {reinterpret_cast<ImTextureID>(found->second.texture.Get()),ui::BlockIconStatus::Ready,1.f};
            }
            if(now<found->second.retryAfter)return {};
        }
        ui::native_icons::queue().request(key);
        return {{},ui::BlockIconStatus::Pending,1.f};
    }
};
inline NativeMaterialIconGpu& nativeMaterialIconGpu(){static NativeMaterialIconGpu value;return value;}
}
