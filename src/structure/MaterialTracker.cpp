// LHolo - shared material ledger. Native registry access stays on the game
// thread; the worker consumes immutable palette metadata and correction deltas.
#include "structure/MaterialTracker.h"
#include "structure/InventoryContents.h"
#include "structure/MaterialLedger.h"
#include "structure/MaterialLedgerWorker.h"
#include "structure/NativeMaterialQuantity.h"
#include "structure/MaterialObservation.h"
#include "structure/StructureLoader.h"
#include "structure/StructureSession.h"
#include "structure/StructureUiState.h"
#include "structure/PlacementTransform.h"
#include "structure/SchematicRuntime.h"
#include "structure/ClientOnlyGrab.h"
#include "projection/Projection.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/world/item/ItemStack.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <chrono>
#include <unordered_map>
#include <utility>
#include <stdexcept>

namespace lholo::structure::detail {
namespace {
namespace material = lholo::structure::detail::material;
using material::Definition;
using material::Input;
using material::Key;
using material::Ledger;
using material::Palette;
using material::ScopeCounts;
using material::buildLedger;
using material::currentLedgerResult;
constexpr std::uint64_t interval=400;
std::atomic_bool invalidated{}, inventoryRequested{};
struct PaletteBuilder;
struct Worker {
    std::unique_ptr<PersistentResultWorker<Ledger>> executor;
    std::shared_ptr<PaletteBuilder> building;
    std::optional<Ledger> baseline;
    std::shared_ptr<Palette const> palette;
    InventoryItemCounts inventory;
    bool inventoryComplete{};
    std::uint64_t nextScan{},nextInventory{},publishedToken{},publishedHudRevision{};
    bool dirty{true}, requested{};
    std::optional<Key> publishedKey;

    void reset() {
        if(executor)executor->stop();
        executor.reset();building.reset();baseline.reset();palette.reset();
        inventory={};inventoryComplete=false;
        nextScan=nextInventory=publishedToken=publishedHudRevision=0;
        dirty=true;requested=false;publishedKey.reset();
    }
};
Worker& worker(){static Worker value;return value;}
constexpr std::size_t paletteStoredCellsPerTick=8192;
constexpr std::size_t paletteDefinitionsPerTick=32;
struct PaletteBuilder {
    std::shared_ptr<Palette> palette;
    std::map<std::string,std::size_t> identities;
    std::size_t offset{};
    explicit PaletteBuilder(std::shared_ptr<LoadedStructure const> const& loaded) {
        palette=std::make_shared<Palette>();palette->source=loaded;
    }
    void add(Block const* b){
        auto& p=palette;
        if(!b || p->definitions.contains(b))return;
        Definition def{};
        auto const name=b->getTypeName();
        auto const q=nativeMaterialQuantity(*b);
        if(!q || block::materialKey(name).empty()) {p->definitions.emplace(b,def);return;}
        MaterialRequirement row;
        row.typeName=name;
        row.autoGrab=!materialFluid(name);
        auto substitution=material_rules::substituteItem(name,{{"liquid_depth",block::serializedIntState(*b,"liquid_depth").value_or(0)}});
        if(substitution && substitution->empty()){p->definitions.emplace(b,def);return;}
        // The manual resolver retains material variants in native aux values,
        // while runtime aliases still map to their collectible item.
        auto stack=block::makeManualPlacementItem(*b);
        if(substitution)stack.reinit(*substitution,1,0);
        else if(materialDoubleSlab(name)){
            auto const aux=block::hasUsableItem(stack)?stack.getAuxValue():0;
            auto target=slabFamily(name);
            if(!block::hasUsableItem(stack) || materialDoubleSlab(stack.getTypeName()))
                stack.reinit(target,1,aux);
        }
        if(block::hasUsableItem(stack)){
            row.itemId=stack.getTypeName();row.itemAux=stack.getAuxValue();
            row.displayName=block::stripMinecraftFormatting(stack.getHoverName());
            row.stackSize=std::max(1,static_cast<int>(stack.getMaxStackSize()));
        }else {row.displayName=b->getDisplayName();row.autoGrab=false;}
        if(row.displayName.empty())row.displayName=row.typeName;
        if(materialFluid(name)){
            row.nameKey=(name=="minecraft:water" || name=="minecraft:flowing_water")?i18n::TextKey::MaterialWater:i18n::TextKey::MaterialLava;
            // A bucket can be reused. Count source cells, not a mandatory
            // number of consumable buckets; automatic acquisition is disabled.
            row.itemId.clear();row.itemAux=0;row.autoGrab=false;row.sourceCells=true;
        }
        row.key=row.itemId.empty()?block::materialKey(name):"item:"+materialInventoryKey(row.itemId,row.itemAux);
        auto [it,inserted]=identities.try_emplace(row.key,p->rows.size());
        if(inserted)p->rows.push_back(row);
        else p->rows[it->second].autoGrab &= row.autoGrab;
        def.bucket=it->second;def.quantity=q;
        if(auto upper=block::serializedBoolState(*b,"upper_block_bit")){
            def.paired=true;def.secondary=*upper;def.partner={0,*upper?-1:1,0};
        } else if(auto head=block::serializedBoolState(*b,"head_piece_bit")){
            int d=nativeMaterialDirection(*b);
            if(d>=0 && d<4){
                constexpr int x[]{0,-1,0,1},z[]{1,0,-1,0};
                int sign=*head?-1:1;def.paired=true;def.secondary=*head;def.partner={x[d]*sign,0,z[d]*sign};
            }
        }
        if(def.paired)def.family=name;
        p->definitions.emplace(b,def);
    }
    void add(StructureBlock const& cell){add(cell.block);add(cell.liquid);}
    std::shared_ptr<Palette const> finish(){return std::move(palette);}
};
MaterialListSnapshot makeView(Ledger const& l,ScopeCounts const& counts,Worker const& w,
    std::uint64_t token,std::string const& source,bool visible){
    MaterialListSnapshot view;view.scope={l.palette->source->generation,token};view.source=source;
    view.liveProgress=l.live;view.visibleScope=visible;
    for(std::size_t i=0;i<counts.rows.size();++i){
        auto const& c=counts.rows[i];if(!c.total)continue;
        auto row=l.palette->rows[i];row.count=c.total;row.placed=c.placed;row.unknown=c.unknown;row.progressKnown=true;
        view.requirements.push_back(std::move(row));
    }
    std::sort(view.requirements.begin(),view.requirements.end(),[](auto const& a,auto const& b){
        return a.count!=b.count?a.count>b.count:a.key<b.key;
    });
    for(auto const& row:view.requirements){
        if(!w.inventoryComplete || row.itemId.empty())view.available.push_back(std::nullopt);
        else {auto it=w.inventory.find(materialInventoryKey(row.itemId,row.itemAux));view.available.push_back(it==w.inventory.end()?0:it->second);}
    }
    return view;
}
void publish(Worker& w,StructureUiState& ui,bool ready){
    if(!w.baseline)return;
    auto const session=StructureSession::getInstance().snapshot();
    auto const& l=*w.baseline;
    if(session.loaded!=l.palette->source)return;
    auto token=ui.materialListToken(),hudRev=ui.materialHudRevision();
    auto whole=makeView(l,l.whole,w,token,session.lastPath,false);
    auto visible=makeView(l,l.visible,w,token,session.lastPath,true);
    if(!ready && l.live){
        // A moved or suspended projection may not expose its old observations.
        visible=whole;visible.visibleScope=true;
        for(auto* view:{&whole,&visible}){
            view->liveProgress=false;
            for(auto& row:view->requirements){row.placed=0;row.unknown=row.count;}
        }
    }
    if(!ready){
        visible.requirements.clear();visible.available.clear();visible.liveProgress=false;
    }
    if(StructureSession::getInstance().loaded()!=session.loaded)return;
    if(ui.publishMaterialLedger(std::move(whole),std::move(visible),token,hudRev,ready,w.inventoryComplete)){
        w.publishedToken=token;w.publishedHudRevision=hudRev+1;w.dirty=false;
        w.publishedKey=ready?std::optional<Key>{l.key}:std::nullopt;
    }
}
}
void requestMaterialListRefresh(){StructureUiState::getInstance().requestMaterialList();}
void requestMaterialHudAvailabilityRefresh(){
    inventoryRequested.store(true,std::memory_order_release);
    StructureUiState::getInstance().requestMaterialAvailabilityRefresh();
}
void invalidateMaterialList(){
    StructureUiState::getInstance().clearMaterials();
    invalidated.store(true,std::memory_order_release);
}
void tickMaterialTracker(LocalPlayer& player){
    auto& w=worker();auto& ui=StructureUiState::getInstance();
    auto const loaded=StructureSession::getInstance().loaded();
    bool reset=invalidated.exchange(false,std::memory_order_acq_rel);
    bool const sourceChanged=(w.palette && w.palette->source!=loaded)
        || (w.building && w.building->palette->source!=loaded);
    if(reset || sourceChanged){
        w.building.reset();w.palette.reset();w.baseline.reset();w.publishedKey.reset();
        w.requested=false;w.dirty=true;w.nextScan=0;w.nextInventory=0;
    }
    // Sample once. A completion later this tick must be collected before resubmission.
    bool const idle=!w.executor || !w.executor->busy();
    if(w.executor && idle){
        try{
            if(w.executor->consumeFailed()){w.baseline.reset();w.dirty=true;w.nextScan=0;}
            if(auto result=w.executor->poll();result && w.palette && currentLedgerResult(*result,w.palette)){
                w.baseline=std::move(*result);w.dirty=true;
            }
        }catch(...){w.baseline.reset();w.dirty=true;w.nextScan=0;}
    }
    if(!loaded)return;
    bool const requested=ui.consumeMaterialListRequest();
    w.requested |= requested;
    bool const active=requested || (w.requested && !ui.materialListReady()) || ui.guiVisible() || ui.materialHudEnabled() || clientOnlyGrabEnabled();
    if(!active)return;
    if(!w.palette){
        if(!w.building)w.building=std::make_shared<PaletteBuilder>(loaded);
        auto& builder=*w.building;
        auto const& blocks=loaded->renderBlocks;
        auto const stored=blocks.storedSize();
        if(builder.offset>stored){w.building.reset();return;}
        auto const end=builder.offset+std::min(paletteStoredCellsPerTick,stored-builder.offset);
        try{
            auto const deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(1);
            auto const limit=builder.palette->definitions.size()+paletteDefinitionsPerTick;
            while(builder.offset<end){
                builder.add(blocks.storedValue(builder.offset++));
                if(builder.palette->definitions.size()>=limit ||
                    (builder.offset%64==0 && std::chrono::steady_clock::now()>=deadline))break;
            }
        }catch(...){
            w.building.reset();
            throw;
        }
        if(builder.offset<stored)return;
        w.palette=builder.finish();
        w.building.reset();
    }
    auto key=projection::getMaterialProgressKey();
    if(key && key->structureGeneration!=loaded->generation)key.reset();
    auto now=GetTickCount64();
    bool force=inventoryRequested.exchange(false,std::memory_order_acq_rel)|ui.consumeMaterialAvailabilityRefresh();
    if(force || now>=w.nextInventory){
        bool complete{};auto inventory=countInventoryItems(player,&complete);
        w.dirty |= inventory!=w.inventory || complete!=w.inventoryComplete;
        w.inventory=std::move(inventory);w.inventoryComplete=complete;w.nextInventory=now+interval;
    }
    // Reject old layer/origin immediately even while a delta worker owns the baseline.
    if(w.publishedKey && (!key || *w.publishedKey!=*key)){
        ui.retireMaterialLedgerProgress();
        w.publishedKey.reset();w.dirty=true;
    }
    auto const currentView=ui.materialListView();
    bool ready=w.baseline && material::currentProgress(*w.baseline,key);
    // Avoid presenting an obsolete transform while a fresh baseline is in flight.
    if(currentView && currentView->liveProgress && !ready && idle){
        w.dirty=true;
    }
    if(w.baseline && (w.dirty || requested || force || w.publishedToken!=ui.materialListToken() ||
        w.publishedHudRevision!=ui.materialHudRevision()))publish(w,ui,ready);
    if(idle && now>=w.nextScan){
        bool need=!w.baseline || (key && (!w.baseline->live || w.baseline->key!=*key));
        if(need){
            std::optional<Input> input;
            if(key){
                auto prev=w.baseline && w.baseline->live ? std::optional<Key>{w.baseline->key}:std::nullopt;
                input=projection::captureMaterialProgress(*key,prev);
                if(!input){w.nextScan=now+50;return;}
            }
            auto old=input && input->incremental?std::move(w.baseline):std::optional<Ledger>{};
            if(old)w.baseline.reset();
            try{
                if(!w.executor)w.executor=std::make_unique<PersistentResultWorker<Ledger>>();
                auto palette=w.palette;
                bool const accepted=w.executor->submit([palette,input=std::move(input),old=std::move(old)]() mutable{
                    return buildLedger(std::move(palette),std::move(input),std::move(old));
                });
                w.nextScan=accepted?now+interval:now+50;
                if(!accepted)w.dirty=true;
            }catch(...){
                // A moved incremental baseline is never reused after a failed
                // submission. The next scan builds a complete baseline instead.
                w.baseline.reset();w.dirty=true;w.nextScan=0;
            }
        }
    }
}
void shutdownMaterialTracker(){
    schematic::shutdown();
    auto& w=worker();
    w.reset();
    invalidated.store(false,std::memory_order_release);inventoryRequested.store(false,std::memory_order_release);
    StructureUiState::getInstance().clearMaterials();
}
} // namespace lholo::structure::detail
