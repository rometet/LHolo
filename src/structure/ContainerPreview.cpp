#include "structure/ContainerPreview.h"
#include "ui/NativeMaterialIconQueue.h"
#include "block/BlockPlacementRules.h"
#include "app/ScopeExit.h"
#include "structure/StructureLoader.h"
#include "overlay/CompanionBridge.h"
#include "app/HookLifecycle.h"
#include "app/NativeCallbackBoundary.h"
#include "resourcepacks/WorldPackReloadState.h"
#include "plugin/LHolo.h"
#include "ll/api/mod/NativeMod.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/render/UIRenderEvent.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/gui/GuiData.h"
#include "mc/client/gui/Font.h"
#include "mc/client/gui/FontHandle.h"
#include "mc/client/gui/ScreenSizeData.h"
#include "mc/client/gui/TextMeasureData.h"
#include "mc/client/gui/CaretMeasureData.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/actor/ItemRenderer.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/core/math/Color.h"
#include "mc/deps/input/RectangleArea.h"
#include "mc/world/item/ItemStack.h"
#include <type_traits>
#include <cmath>
#include "mc/client/game/ClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/deps/nbt/ListTag.h"
#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/ShortTag.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/Tag.h"
#include "imgui.h"
#include <Windows.h>
#include <array>
#include <atomic>
#include <algorithm>
#include <optional>
#include <string_view>
#include <cstdint>
#include <cstdio>

namespace lholo::structure::container_preview {
namespace {
struct Slot { std::string name; int count{},aux{}; };
ll::event::ListenerPtr renderListener;
struct View {
    Target target;
    int size{};
    int occupied{};
    bool missing{}, malformed{}, loot{};
    std::array<Slot,54> slots{};
    std::uint64_t time{};
};
std::atomic<std::shared_ptr<View const>> snapshot;
// Present draws only foreground text and thin outlines, using the exact native
// layout receipt so it never paints an opaque panel on top of native icons.
struct DrawReceipt {
    std::shared_ptr<View const> view;
    float width{},height{},scale{},slot{},pitch{},x{},y{},panelW{},panelH{},ox{},oy{};
    int cols{};
    std::array<bool,54> icons{};
    std::uint64_t time{};
};
std::atomic<std::shared_ptr<DrawReceipt const>> receipt;
bool held() {
    if (!(GetAsyncKeyState(VK_F8)&0x8000)) return false;
    DWORD pid{};
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}
std::optional<int> number(CompoundTag const& tag, std::string_view key) {
    if (!tag.contains(key)) return {};
    auto const& v=tag.at(key);
    switch(v.index()) {
        case Tag::Byte: return static_cast<unsigned char>(v.get<ByteTag>().data);
        case Tag::Short: return v.get<ShortTag>().data;
        case Tag::Int: return v.get<IntTag>().data;
        default: return {};
    }
}
std::string nameTag(CompoundTag const& tag, std::string_view key) {
    if (!tag.contains(key) || tag.at(key).index()!=Tag::String) return {};
    auto const& s=static_cast<std::string const&>(tag.at(key).get<StringTag>());
    if (s.size()>160) return {};
    return s;
}
constexpr int gridColumns(std::string_view name, int size) {
    // Dispensers, droppers and crafters use a native 3-by-3 slot layout.
    if (name=="minecraft:dispenser" || name=="minecraft:dropper" || name=="minecraft:crafter") return 3;
    return std::clamp(size,1,9);
}
static_assert(gridColumns("minecraft:dispenser",9)==3);
static_assert(gridColumns("minecraft:dropper",9)==3);
static_assert(gridColumns("minecraft:crafter",9)==3);
static_assert(gridColumns("minecraft:chest",27)==9);
static_assert(gridColumns("minecraft:barrel",27)==9);
static_assert(gridColumns("minecraft:red_shulker_box",27)==9);
static_assert(gridColumns("minecraft:hopper",5)==5);
static_assert(gridColumns("minecraft:furnace",3)==3);
int capacity(std::string_view name) {
    if (name.ends_with("shulker_box") || name=="minecraft:chest" ||
        name=="minecraft:trapped_chest" || name=="minecraft:barrel") return 27;
    if (name=="minecraft:hopper" || name=="minecraft:brewing_stand") return 5;
    if (name=="minecraft:dispenser" || name=="minecraft:dropper" || name=="minecraft:crafter") return 9;
    if (name=="minecraft:furnace" || name=="minecraft:lit_furnace" ||
        name=="minecraft:blast_furnace" || name=="minecraft:lit_blast_furnace" ||
        name=="minecraft:smoker" || name=="minecraft:lit_smoker") return 3;
    return 0;
}
void decode(View& view) {
    view.size=capacity(view.target.name);
    if (!view.target.nbt) { view.missing=true; return; }
    auto const& tag=*view.target.nbt;
    view.loot=tag.contains("LootTable") || tag.contains("loot_table");
    auto const* items = tag.contains("Items") ? &tag.at("Items") :
        tag.contains("items") ? &tag.at("items") : nullptr;
    if (!items) {view.missing=true; return;}
    if (view.size==0) view.size=54; // unknown add-on container, bounded slot view
    if (items->index()!=Tag::List) {view.malformed=true; return;}
    auto const& list=items->get<ListTag>();
    if(list.size()>54) {view.malformed=true; return;}
    for(auto const& wrapped:list) {
        if(!wrapped || wrapped->getId()!=Tag::Compound) {view.malformed=true; continue;}
        auto const& entry=static_cast<CompoundTag const&>(*wrapped);
        auto slot=number(entry,"Slot").value_or(number(entry,"slot").value_or(-1));
        auto count=number(entry,"Count").value_or(number(entry,"count").value_or(-1));
        auto name=nameTag(entry,"Name");
        if(name.empty()) name=nameTag(entry,"id");
        if(count==0 || name=="minecraft:air") continue;
        if(slot<0 || slot>=view.size || count<1 || count>255 || name.empty()
            || view.slots[slot].count) {view.malformed=true; continue;}
        auto aux=number(entry,"Damage").value_or(0);
        view.slots[slot]={std::move(name),count,std::clamp(aux,0,32767)};
        ++view.occupied;
    }
}
std::shared_ptr<View const> current() {
    if (!held()) return {};
    auto v=snapshot.load();
    if(!v || GetTickCount64()-v->time>300) return {};
    return v;
}
}
void clear() {snapshot.store({});receipt.store({});}
void tick(LocalPlayer& player) {
    if(!held()) {clear(); return;}
    auto client=ll::service::getClientInstance();
    if(!client || client->getLocalPlayer()!=&player || !client->isInGameInputEnabled()
        || isGuiVisible() || overlay::companion::isVisible() || isHotkeyCaptureActive()) {clear();return;}
    auto target=projection::containerPreviewTarget(player);
    if(!target) {clear();return;}
    if(!capacity(target->name) && !(target->nbt &&
        (target->nbt->contains("Items") || target->nbt->contains("items")))) {clear();return;}
    auto next=std::make_shared<View>();
    next->target=std::move(*target);
    decode(*next);
    next->target.nbt.reset(); // only owned display values cross to Present
    next->time=GetTickCount64();
    snapshot.store(std::move(next));
}
namespace {
// UI callback owns all native ItemStacks and the actor render context.
// Only bounded plain slot values cross from the simulation thread.
// Draw actual inventory items in a bounded staging area that the opaque
// LHolo window covers. Present copies the tiles before compositing ImGui.
// Never retain the native render context, ItemStack or game texture handle.
void drawMaterialIcons(ll::event::AfterUIRenderEvent& event) {
    using namespace ui::native_icons;
    app::hook_lifecycle::DetourGuard guard;
    if(!guard || !isGuiVisible() || overlay::companion::isVisible())return;
    auto lease=resourcepacks::state().enter(resourcepacks::Role::IconRender);
    if(!lease)return;
    auto const screen=event.screenView().getScreenName();
    if(screen!="hud_screen" && screen!="in_game_play_screen")return;
    auto& ui=event.uiRenderContext();
    auto& client=ui.mClient;
    auto const top=client.getTopScreenName();
    if(top!="hud_screen" && top!="in_game_play_screen")return;
    auto* renderer=client.getItemRenderer();
    if(!renderer || !client.getLocalPlayer())return;
    auto const logical=client.getGuiData()->mScreenSizeData.get().clientUIScreenSize.get();
    RECT rect{};auto window=GetForegroundWindow();
    DWORD pid{};
    if(!window || !GetClientRect(window,&rect))return;
    GetWindowThreadProcessId(window,&pid);
    if(pid!=GetCurrentProcessId() || rect.right<=rect.left || rect.bottom<=rect.top ||
        !std::isfinite(logical.x) || !std::isfinite(logical.y) || logical.x<=0 || logical.y<=0)return;
    auto b=queue().takeNative(GetTickCount64());if(!b)return;
    bool published=false;
    app::ScopeExit finish{[&]() noexcept {if(!published)try{queue().complete(*b);}catch(...){}}};
    // Require 1:1 correspondence between ImGui physical pixels and backbuffer.
    if(b->width!=unsigned(rect.right-rect.left) || b->height!=unsigned(rect.bottom-rect.top))return;
    float const lx=logical.x/b->width,ly=logical.y/b->height;
    if(lx<=0 || ly<=0 || std::abs(lx/ly-1.f)>.04f)return;
    auto area=[&](unsigned x,unsigned y,unsigned w,unsigned h){
        return RectangleArea{x*lx,(x+w)*lx,y*ly,(y+h)*ly};
    };
    struct Clip {
        MinecraftUIRenderContext& ui;
        using Saved=std::remove_cvref_t<decltype(ui.mSavedOriginalClippingRectangle.get())>;
        Saved saved;bool active{};
        explicit Clip(MinecraftUIRenderContext& context):ui(context),saved(ui.mSavedOriginalClippingRectangle.get()){
            try{ui.saveCurrentClippingRectangle();active=true;ui.setFullClippingRectangle();}
            catch(...){restore();throw;}
        }
        void restore() noexcept {
            if(active){try{ui.restoreSavedClippingRectangle();}catch(...){}active=false;}
            ui.mSavedOriginalClippingRectangle.get()=saved;
        }
        ~Clip(){restore();}
    } clip{ui};
    std::array<std::unique_ptr<ItemStack>,MaxBatch> icons;
    for(std::size_t i=0;i<b->keys.size();++i){
        auto const& key=b->keys[i];
        auto stack=std::make_unique<ItemStack>();
        stack->reinit(key.item,1,key.aux);
        if(!block::hasUsableItem(*stack))continue;
        icons[i]=std::move(stack);b->valid[i]=true;
    }
    if(!std::any_of(b->valid.begin(),b->valid.end(),[](bool value){return value;})){
        // No native item form: publish the empty result so the queue can
        // back off; no actual stage drawing is needed.
        published=queue().publish(*b);return;
    }
    if(!isGuiVisible() || !resourcepacks::state().mayPublish(lease))return;
    mce::Color const background{.10f,.095f,.135f};
    ui.fillRectangle(area(b->x,b->y,b->captureWidth(),Height),background,1.f);
    ui.fillRectangle(area(b->x,b->y,Gutter,Gutter),mce::Color{1.f,0.f,1.f},1.f);
    ui.fillRectangle(area(b->x+b->captureWidth()-Gutter,b->y+Height-Gutter,Gutter,Gutter),mce::Color{0.f,1.f,0.f},1.f);
    BaseActorRenderContext context{ui.mScreenContext,client,client.getMinecraftGame_DEPRECATED()};
    for(std::size_t i=0;i<b->keys.size();++i)if(icons[i]){
        auto const x=b->x+Gutter+unsigned(i)*Pitch,y=b->y+Gutter;
        constexpr float inset=5.f;
        renderer->renderGuiItemNew(context,*icons[i],0,(x+inset)*lx,(y+inset)*ly,false,1.f,1.f,
            std::clamp((Tile-2*inset)*std::min(lx,ly)/16.f,.1f,6.f),17);
    }
    clip.restore();
    resourcepacks::state().submitted(resourcepacks::Domain::Icons);
    if(resourcepacks::state().mayPublish(lease))published=queue().publish(*b);
}

void drawNative(ll::event::AfterUIRenderEvent& event) {
    app::hook_lifecycle::DetourGuard guard;
    if(!guard || !held() || isGuiVisible() || overlay::companion::isVisible())return;
    auto lease=resourcepacks::state().enter(resourcepacks::Role::IconRender);
    if(!lease)return;
    auto view=current();if(!view)return;
    auto const& v=*view;
    auto const screen=event.screenView().getScreenName();
    if(screen!="hud_screen" && screen!="in_game_play_screen")return;
    auto& ui=event.uiRenderContext();
    auto& client=ui.mClient;
    auto const top=client.getTopScreenName();
    if(top!="hud_screen" && top!="in_game_play_screen")return;
    auto* renderer=client.getItemRenderer();
    auto* player=client.getLocalPlayer();
    if(!renderer || !player)return;
    auto const logical=client.getGuiData()->mScreenSizeData.get().clientUIScreenSize.get();
    RECT rect{};auto window=GetForegroundWindow();
    if(!window || !GetClientRect(window,&rect))return;
    float const width=float(rect.right-rect.left),height=float(rect.bottom-rect.top);
    if(width<=0 || height<=0 || !std::isfinite(logical.x) || !std::isfinite(logical.y)
        || logical.x<=0 || logical.y<=0)return;
    float const lx=logical.x/width,ly=logical.y/height;
    int const cols=gridColumns(v.target.name,v.size),rows=(v.size+cols-1)/cols;
    float const scale=std::clamp(std::min({height/1080.f,width*.82f/(cols*72.f+24.f),
        height*.46f/(rows*72.f+60.f)}),.25f,1.8f);
    float const slot=68.f*scale,gap=4.f*scale,pitch=slot+gap;
    bool const hasGrid=!v.missing && v.size>0;
    float const panelW=std::max(330.f*scale,cols*pitch-gap+24.f*scale);
    float const panelH=(hasGrid?rows*pitch-gap:0.f)+58.f*scale;
    float const x=(width-panelW)*.5f;
    float const bottom=std::max(height*.16f,logical.y>0?48.f/ly:0.f);
    float const y=std::max(4.f,height-bottom-panelH);
    auto next=std::make_shared<DrawReceipt>();
    next->view=view; next->width=width;next->height=height;next->scale=scale;
    next->slot=slot;next->pitch=pitch;next->x=x;next->y=y;next->panelW=panelW;
    next->panelH=panelH;next->cols=cols;
    auto area=[&](float px,float py,float w,float h) {
        return RectangleArea{px*lx,(px+w)*lx,py*ly,(py+h)*ly};
    };

    // Preserve both the active clip and the caller's saved clip slot.
    struct Clip {
        MinecraftUIRenderContext& ui;
        using Saved=std::remove_cvref_t<decltype(ui.mSavedOriginalClippingRectangle.get())>;
        Saved saved;
        bool active{};
        explicit Clip(MinecraftUIRenderContext& context):ui(context),saved(ui.mSavedOriginalClippingRectangle.get()) {
            try {ui.saveCurrentClippingRectangle();active=true;ui.setFullClippingRectangle();}
            catch(...) {restore();throw;}
        }
        void restore() noexcept {
            if(active) {try {ui.restoreSavedClippingRectangle();}catch(...){} active=false;}
            ui.mSavedOriginalClippingRectangle.get()=saved;
        }
        ~Clip(){restore();}
    } clip{ui};
    mce::Color const background{.15f,.10f,.20f},cellColor{.11f,.12f,.15f};
    ui.fillRectangle(area(x,y,panelW,panelH),background,1.f);
    auto const ox=x+(panelW-(cols*pitch-gap))*.5f,oy=y+46.f*scale;
    next->ox=ox;next->oy=oy;
    if(hasGrid) {
        for(int i=0;i<v.size;++i) {
            auto const sx=ox+(i%cols)*pitch,sy=oy+(i/cols)*pitch;
            ui.fillRectangle(area(sx,sy,slot,slot),cellColor,1.f);

        }
        // Render all native icons after the entire panel background, just as Praxis does.
        BaseActorRenderContext context{ui.mScreenContext,client,client.getMinecraftGame_DEPRECATED()};
        unsigned rendered=0;
        std::array<std::unique_ptr<ItemStack>,54> icons;
        for(int i=0;i<v.size;++i) {
            auto const& item=v.slots[i];if(!item.count)continue;
            auto stack=std::make_unique<ItemStack>();
            stack->reinit(item.name,1,item.aux);
            if(stack->isNull())continue;
            icons[i]=std::move(stack);
            auto const sx=ox+(i%cols)*pitch,sy=oy+(i/cols)*pitch;
            float const inset=5.f*scale;
            next->icons[i]=true;
            renderer->renderGuiItemNew(context,*icons[i],0,(sx+inset)*lx,(sy+inset)*ly,false,
                1.f,1.f,std::clamp((slot-2*inset)*std::min(lx,ly)/16.f,.1f,6.f),17);
            ++rendered;
        }

        static std::atomic_bool logged{};
        if(!logged.exchange(true)) LHolo::getInstance().getSelf().getLogger().info(
            "CONTAINER_PREVIEW_NATIVE rendered={} occupied={} slots={}",rendered,v.occupied,v.size);
    }
    clip.restore();
    next->time=GetTickCount64();
    if(resourcepacks::state().mayPublish(lease))receipt.store(std::move(next));
    resourcepacks::state().submitted(resourcepacks::Domain::Icons);
}
}
bool visible() {
    auto v=current();auto r=receipt.load();
    return v && r && GetTickCount64()-r->time<=200
        && v->target.pos==r->view->target.pos && v->target.name==r->view->target.name;
}
void draw() {
    if(!visible())return;
    auto r=receipt.load();if(!r)return;
    auto const& v=*r->view;
    auto const display=ImGui::GetIO().DisplaySize;
    if(display.x<=0||display.y<=0||r->width<=0||r->height<=0)return;
    float const sx=display.x/r->width,sy=display.y/r->height;
    float const scale=r->scale*std::min(sx,sy);
    auto pt=[&](float x,float y){return ImVec2{x*sx,y*sy};};
    auto* d=ImGui::GetForegroundDrawList();
    auto* font=ImGui::GetFont();
    auto const white=IM_COL32(245,245,250,255),muted=IM_COL32(190,186,205,255);
    auto title=v.target.name;
    if(title.starts_with("minecraft:"))title.erase(0,10);
    std::replace(title.begin(),title.end(),'_',' ');
    if(!title.empty()&&title[0]>='a'&&title[0]<='z')title[0]-=32;
    title+="  |  Blueprint";
    d->PushClipRect(pt(r->x,r->y),pt(r->x+r->panelW,r->y+r->panelH),true);
    d->AddText(font,19.f*scale,pt(r->x+12*r->scale,r->y+6*r->scale),white,title.c_str());
    std::string subtitle=v.missing?"No saved Items data":std::to_string(v.occupied)+" / "+std::to_string(v.size)+" slots";
    if(v.loot)subtitle+=" | loot table";
    if(v.malformed)subtitle+=" | incomplete";
    d->AddText(font,13.f*scale,pt(r->x+12*r->scale,r->y+27*r->scale),muted,subtitle.c_str());
    if(!v.missing)for(int i=0;i<v.size;++i) {
        float const x=r->ox+(i%r->cols)*r->pitch,y=r->oy+(i/r->cols)*r->pitch;
        auto const a=pt(x,y),b=pt(x+r->slot,y+r->slot);
        d->AddRect(a,b,IM_COL32(105,108,118,210),0.f,0,std::max(1.f,scale));
        auto const& item=v.slots[i];if(!item.count)continue;
        d->PushClipRect(a,b,true);
        if(!r->icons[i]) {
            auto label=item.name;if(label.starts_with("minecraft:"))label.erase(0,10);
            d->AddText(font,11.f*scale,{a.x+3*scale,a.y+3*scale},muted,label.c_str(),nullptr,b.x-a.x-6*scale);
        }
        if(item.count>1) {
            auto count=std::to_string(item.count);
            float const fs=19.f*scale;
            auto size=font->CalcTextSizeA(fs,10000.f,0.f,count.c_str());
            ImVec2 const p{b.x-size.x-3*scale,b.y-size.y-2*scale};
            d->AddRectFilled({p.x-2*scale,p.y-1*scale},{b.x-1,b.y-1},IM_COL32(10,12,16,190),2*scale);
            d->AddText(font,fs,{p.x+scale,p.y+scale},IM_COL32(0,0,0,255),count.c_str());
            d->AddText(font,fs,p,white,count.c_str());
        }
        d->PopClipRect();
    }
    d->PopClipRect();
}
bool install() {
    if(renderListener)return true;
    try {
        renderListener=ll::event::EventBus::getInstance().emplaceListener<ll::event::AfterUIRenderEvent>(
            [](ll::event::AfterUIRenderEvent& event) {
                app::invokeNativeCallback([&]{drawMaterialIcons(event);drawNative(event);},[](char const* reason) noexcept {
                    app::reportNativeCallbackFailure("native container preview",reason);
                });
            });
    }catch(...) {return false;}
    return bool(renderListener);
}
bool uninstall() {
    clear();
    if(!renderListener)return true;
    if(!ll::event::EventBus::getInstance().removeListener<ll::event::AfterUIRenderEvent>(renderListener))return false;
    renderListener.reset();return true;
}
} // namespace lholo::structure::container_preview
