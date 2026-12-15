#include "ui/BlockIconRuntime.h"
#include "resourcepacks/WorldPackReloadState.h"
#include "ui/BlockIconCatalog.h"
#include "ui/BlockIconGeometry.h"
#include "app/HookLifecycle.h"
#include "app/NativeCallbackBoundary.h"
#include "app/ScopeExit.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/resources/ResourcePackManager.h"
#include "mc/resources/ResourcePackStack.h"
#include "mc/resources/PackInstance.h"
#include "mc/resources/ResourcePack.h"
#include "mc/client/renderer/TextureGroup.h"
#include "mc/deps/core/image/Image.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/file/Path.h"
#include "mc/deps/core/resource/ResourceFileSystem.h"
#include "plugin/LHolo.h"
#include "ll/api/mod/NativeMod.h"
#include <atomic>
#include <shared_mutex>

namespace lholo::ui::icons {
namespace {
bool composeInstalled{}, reloadInstalled{}, imagesInstalled{};
std::atomic_flag ticking=ATOMIC_FLAG_INIT;
// No native object is stored here: address is only a context identity token.
std::uintptr_t lastClient{};
std::uint64_t catalogGeneration{};
std::unique_ptr<Catalog> catalog;
unsigned decodeDiagnostics{};
struct ReloadPlan {std::uint64_t epoch{},serial{};std::vector<Key> keys;std::size_t queued{};bool catalogFresh{},ready{};};
std::mutex reloadMutex;
std::shared_ptr<ReloadPlan> reloadPlan;

LL_TYPE_INSTANCE_HOOK(IconPackComposeHook,ll::memory::HookPriority::Normal,
    ResourcePackManager,&ResourcePackManager::_composeFullStack,void) {
    app::hook_lifecycle::DetourGuard guard;
    if(!guard){origin();return;}
    auto mutation=resourcepacks::state().beginMutation([] {store().beginChange();});
    app::ScopeExit end{[&]() noexcept {resourcepacks::state().finishMutation(mutation,[] {store().endChange();});}};
    origin();
}
/*
 * 26.60: reloadAllTextures/reloadImages no longer have exported entry points.
 * Observe the public mutation boundaries used by the same texture owner.
 * Pack stack recomposition is still tracked by IconPackComposeHook above.
 */
LL_TYPE_INSTANCE_HOOK(IconTextureUnloadHook,ll::memory::HookPriority::Normal,
    mce::TextureGroup,&mce::TextureGroup::unloadTexture,bool,
    ResourceLocation const& location,bool assertOnFailure) {
    app::hook_lifecycle::DetourGuard guard;
    if(!guard)return origin(location,assertOnFailure);
    auto mutation=resourcepacks::state().beginMutation([] {store().beginChange();});
    app::ScopeExit end{[&]() noexcept {resourcepacks::state().finishMutation(mutation,[] {store().endChange();});}};
    return origin(location,assertOnFailure);
}
LL_TYPE_INSTANCE_HOOK(IconTextureUpdateHook,ll::memory::HookPriority::Normal,
    mce::TextureGroup,&mce::TextureGroup::updateTextureInPlace,bool,
    ResourceLocation const& location,cg::ImageBuffer image) {
    app::hook_lifecycle::DetourGuard guard;
    if(!guard)return origin(location,std::move(image));
    auto mutation=resourcepacks::state().beginMutation([] {store().beginChange();});
    app::ScopeExit end{[&]() noexcept {resourcepacks::state().finishMutation(mutation,[] {store().endChange();});}};
    return origin(location,std::move(image));
}std::string text(ResourcePackManager const& manager,char const* path) {
    std::string value;
    if(!manager.load(ResourceLocation{Core::PathView{path},ResourceFileSystem::UserPackage},value))return {};
    return value;
}
struct CatalogRead {std::unique_ptr<Catalog> value;bool busy{};std::size_t layers{};};
CatalogRead readCatalog(ResourcePackManager& manager,std::uint64_t generation) {
    struct PinnedPack {std::shared_ptr<ResourcePack> pack;int subpack{};};
    std::vector<PinnedPack> packs;
    if(!store().readable() || store().revision()!=generation)return {{},true};
    // 26.60 no longer exposes a single mFullStack. Ask the engine for
    // its current stack, pin the pack owners, then release engine control
    // before any resource IO. Never retain borrowed PackInstance references.
    bool tooMany=false;
    manager.iteratePacks([&](PackInstance const& instance) {
        if(packs.size()>=512){tooMany=true;return;}
        std::shared_ptr<ResourcePack> owned=instance.mPack.get();
        if(owned)packs.push_back({std::move(owned),instance.mSubpackIndex});
    });
    if(tooMany)return {};
    if(!store().readable() || store().revision()!=generation)return {{},true};    std::vector<MetadataLayer> layers;layers.reserve(packs.size());
    std::size_t bytes{};
    for(auto const& pinned:packs) {
        if(!store().readable() || store().revision()!=generation)return {{},true};
        MetadataLayer layer;
        if(!pinned.pack->getResource(Core::Path{"blocks.json"},layer.blocks,pinned.subpack))layer.blocks.clear();
        if(!pinned.pack->getResource(Core::Path{"textures/terrain_texture.json"},layer.terrain,pinned.subpack))layer.terrain.clear();
        bytes+=layer.blocks.size()+layer.terrain.size();
        if(layer.blocks.size()>8*1024*1024 || layer.terrain.size()>8*1024*1024 || bytes>32*1024*1024)return {};
        layers.push_back(std::move(layer));
    }
    auto const blockWinner=text(manager,"blocks.json"),terrainWinner=text(manager,"textures/terrain_texture.json");
    if(!store().readable() || store().revision()!=generation)return {{},true};
    auto merged=Catalog::fromLayers(layers,blockWinner,terrainWinner);
    return {merged?std::make_unique<Catalog>(std::move(*merged)):nullptr,false,layers.size()};
}
}
bool installHooks() {
    store().reset(false);
    composeInstalled=IconPackComposeHook::hook()==0;
    if(composeInstalled)reloadInstalled=IconTextureUnloadHook::hook()==0;
    if(reloadInstalled)imagesInstalled=IconTextureUpdateHook::hook()==0;
    if(!imagesInstalled)return false; // Kernel's tracked rollback removes partial installs.
    store().reset(true);return true;
}
bool uninstallHooks() {
    store().reset(false);
    bool ok=true;
    if(imagesInstalled) {if(IconTextureUpdateHook::unhook())imagesInstalled=false;else ok=false;}
    if(reloadInstalled) {if(IconTextureUnloadHook::unhook())reloadInstalled=false;else ok=false;}
    if(composeInstalled) {if(IconPackComposeHook::unhook())composeInstalled=false;else ok=false;}
    return ok;
}
void closeSession() {
    store().reset(false);catalog.reset();catalogGeneration=0;lastClient=0;decodeDiagnostics=0;
    std::lock_guard lock{reloadMutex};reloadPlan.reset();
}
void startResourceReload(std::uint64_t epoch,std::uint64_t serial,std::vector<Key> keys) {
    store().resetResourceEpoch(epoch);
    auto next=std::make_shared<ReloadPlan>();next->epoch=epoch;next->serial=serial;next->keys=std::move(keys);
    std::lock_guard lock{reloadMutex};reloadPlan=std::move(next);
}
bool resourceReloadReady(std::uint64_t serial) {
    std::lock_guard lock{reloadMutex};return reloadPlan && reloadPlan->serial==serial && reloadPlan->ready;
}
void tick() {
    auto& reload=resourcepacks::state();
    // Identity-only observation on the existing normal game owner. This does
    // not borrow pack/atlas/image/mesh owners and also runs while work is paused.
    auto client=ll::service::getClientInstance();
    auto* player=client?client->getLocalPlayer():nullptr;
    auto* renderer=client?client->getLevelRenderer():nullptr;
    if(!player || !renderer){if(reload.snapshot()->closed)reload.invalidate();return;}
    auto* interface=static_cast<IClientInstance*>(&*client);
    reload.observe({reinterpret_cast<std::uintptr_t>(&player->getLevel()),reinterpret_cast<std::uintptr_t>(interface),reinterpret_cast<std::uintptr_t>(renderer),reinterpret_cast<std::uintptr_t>(&player->getDimension())});
    auto checkpoint=reload.snapshot();
    bool const rebuilding=checkpoint->closed && checkpoint->reply.phase==resourcepacks::WorldPackReloadPhase::Reacquiring;
    auto lease=reload.enter(resourcepacks::Role::IconDecode,rebuilding);if(!lease)return;
    if(!store().readable() || ticking.test_and_set(std::memory_order_acquire))return;
    app::ScopeExit untick{[]() noexcept {ticking.clear(std::memory_order_release);}};
    if(!reload.mayPublish(lease))return;
    auto const identity=reinterpret_cast<std::uintptr_t>(&*client);
    if(lastClient && identity!=lastClient)store().reset(true);
    lastClient=identity;
    // Native loaders return owned strings/images. Pack pins protect ownership;
    // the SDK does not document in-place cache mutation synchronization, so
    // concurrent pack switching still needs real-client validation. Do not read BlockGraphics/ItemRenderer registries,
    // cached ImageBuffer pointers or game GPU textures during a reload.
    auto& manager=client->getResourcePackManager();
    std::shared_ptr<ReloadPlan> plan;
    if(rebuilding) {
        {std::lock_guard lock{reloadMutex};plan=reloadPlan;}
        if(!plan || plan->serial!=lease.serial || plan->epoch!=lease.epoch)return;
        if(!plan->catalogFresh) {
            auto const generation=store().revision();auto next=readCatalog(manager,generation);
            if(next.busy || !next.value)return;
            if(!reload.publishIfCurrent(lease,[&] {
                if(store().revision()!=generation || !store().readable())return false;
                catalog.swap(next.value);catalogGeneration=generation;decodeDiagnostics=0;plan->catalogFresh=true;return true;
            }))return;
        }
        while(plan->queued<plan->keys.size() && store().queueRebuild(plan->keys[plan->queued]))++plan->queued;
    }
    for(unsigned budget=0;budget<2;++budget) {
        auto const request=store().take();if(!request) {
            if(plan && plan->queued==plan->keys.size() && store().drained()) {
                std::lock_guard lock{reloadMutex};if(reloadPlan==plan)plan->ready=true;
            }
            return;
        }
        bool finished=false;
        app::ScopeExit finishRequest{[&]() noexcept {
            if(!finished)try {store().discard(*request);}catch(...) {}
        }};
        if(catalogGeneration!=request->generation) {
            auto next=readCatalog(manager,request->generation);
            if(next.busy || store().revision()!=request->generation || !store().readable()) {
                bool const retried=reload.publishIfCurrent(lease,[&] {return store().retry(*request);});
                if(!retried)store().discard(*request);finished=true;return;
            }
            if(!reload.publishIfCurrent(lease,[&] {
                if(store().revision()!=request->generation || !store().readable())return false;
                catalog.swap(next.value);catalogGeneration=request->generation;decodeDiagnostics=0;return true;
            }))return;
            LHolo::getInstance().getSelf().getLogger().info(
                "BLOCK_ICON_CATALOG generation={} layers={} order={} blocks={} terrain={} ready={}",
                catalogGeneration,next.layers,catalog?catalog->order():std::string_view{"unresolved"},
                catalog?catalog->blockCount():0,catalog?catalog->terrainCount():0,static_cast<bool>(catalog));
        }
        // Read only textures named by the active pack metadata. Keep the
        // game-owned load on the tick thread, and submit only owned pixels.
        auto const path=catalog?catalog->materialPath(request->key):std::string{};
        std::map<std::string,std::shared_ptr<Pixels const>> decoded;
        auto load=[&](std::string const& name)->std::shared_ptr<Pixels const>{
            if(name.empty())return {};
            if(auto found=decoded.find(name);found!=decoded.end())return found->second;
            auto image=manager.loadTexture(ResourceLocation{Core::PathView{name},ResourceFileSystem::UserPackage});
            unsigned const channels=image.imageFormat==mce::ImageFormat::RGBA8Unorm ? 4
                :image.imageFormat==mce::ImageFormat::RGB8Unorm ? 3 : 0;
            auto bytes=image.mImageBytes.getSpan();
            auto pixels=copyPixels(image.mWidth,image.mHeight,image.mDepth,channels,{bytes.data(),bytes.size()});
            if(decodeDiagnostics++<16)LHolo::getInstance().getSelf().getLogger().info(
                "BLOCK_ICON_DECODE block={} path={} format={} width={} height={} depth={} bytes={} ready={}",
                request->key.block,name,static_cast<unsigned>(image.imageFormat),image.mWidth,image.mHeight,image.mDepth,
                bytes.size(),static_cast<bool>(pixels));
            decoded.emplace(name,pixels);return pixels;
        };
        std::shared_ptr<Pixels const> pixels;
        auto const shape=request->key.item.empty()?IconShape::Flat:iconShape(request->key.item);
        if(catalog && shape!=IconShape::Flat) {
            auto const faces=catalog->materialFaces(request->key);
            if(faces.top.starts_with("textures/blocks/") && faces.left.starts_with("textures/blocks/") &&
                faces.right.starts_with("textures/blocks/")) {
                auto top=load(faces.top),left=load(faces.left),right=load(faces.right);
                if(top && left && right)pixels=renderInventoryBlock(shape,*top,*left,*right);
            }
        }
        if(!pixels)pixels=load(path);
        if(!pixels && decodeDiagnostics<64){
            ++decodeDiagnostics;
            LHolo::getInstance().getSelf().getLogger().info("BLOCK_ICON_MISSING block={} item={} path={}",
                request->key.block,request->key.item,path);
        }
        bool const published=request->resourceEpoch==lease.epoch
            && reload.publishIfCurrent(lease,[&] {return store().publish(*request,std::move(pixels));});
        if(!published)store().discard(*request);
        finished=true;
        if(decoded.size()>1)return;
    }
}
} // namespace lholo::ui::icons
