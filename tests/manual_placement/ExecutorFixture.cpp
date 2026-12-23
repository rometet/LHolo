#define LHOLO_FIXTURE_NATIVE_SWAP 1
#include "place/DoorPlacementPlan.h"
#include "resourcepacks/WorldPackReloadState.h"
// Actual PlacementExecutor bodies with explicit offline boundary doubles.
// These doubles supply query/planner/packet results, never native/server success.
#include "place/PlacementState.h"
#include "place/HotbarPolicy.h"
#include "place/PlacementFeedback.h"
#include "place/NativeBuildPolicy.h"
#include "place/PlacementSupportPolicy.h"
#include "place/NativeBuildRouting.h"
#include "place/NativePlacementQa.h"
#include "place/NativeInventorySwap.h"
#include "place/EasyPlaceTelemetry.h"
#include "place/InventorySwapPhases.h"
#include "place/PlacementDirectionRules.h"
#include "place/ManualPlacementRules.h"
#include "place/PlacementRotation.h"
#include "place/PlacementRotationCandidates.h"
#include "place/PlacementDispatchResult.h"
#include "place/EasyPlaceBurstPolicy.h"
#include "place/VoxelRayAxis.h"
#include "place/FloorBandGeometry.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <functional>
#include <map>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>
#include <variant>
#include <stdexcept>

using uchar = unsigned char;
bool fixtureNativeSwapEnabled{};
using uint = unsigned int;
struct LHolo {
    struct Logger {
        template<class... Args> void debug(char const*, Args&&...) {}
        template<class... Args> void info(char const*, Args&&...) {}
    };
    struct Self { Logger logger; Logger& getLogger() { return logger; } } self;
    static LHolo& getInstance() { static LHolo instance; return instance; }
    Self& getSelf() { return self; }
};
struct Vec3 { float x{},y{},z{}; };
struct Vec2 { float x{},y{};bool operator==(Vec2 const&) const=default; };
bool orientationProbe{},throwOnOverride{};
bool fixtureObserverNeedsSelectedItem{};
bool fixtureSlabPredictionByHit{};
int fixtureHeldSlot{};
bool fixtureLegacySlotSetterNoop{};
int fixtureSuppliesSelectCalls{};
std::vector<std::pair<std::string,int>> fixtureWireOrder;
std::function<void()> fixtureAfterEquipment;
struct BlockPos {
    int x{},y{},z{};
    bool operator==(BlockPos const&) const = default;
    bool operator<(BlockPos const& p) const { return std::tie(x,y,z)<std::tie(p.x,p.y,p.z); }
    BlockPos operator+(BlockPos const& p) const { return {x+p.x,y+p.y,z+p.z}; }
};
struct ActorRuntimeID { std::uint64_t rawID{}; bool operator==(ActorRuntimeID const&) const=default;
    operator std::uint64_t() const { return rawID; } };
extern std::uint64_t fixtureTime;
std::optional<std::uint64_t> fixtureGameTick;
struct Tick { std::uint64_t tickID{}; };
struct Level {
    Tick getCurrentTick() const { return {fixtureGameTick.value_or(fixtureTime / 50)}; }
};
class Player;
enum class ContainerID;
struct MockSupplies {
    Player* owner{};
    bool selectSlot(int slot, ContainerID container);
};
struct MockSuppliesStorage {
    std::shared_ptr<MockSupplies> ptr=std::make_shared<MockSupplies>();
    std::shared_ptr<MockSupplies>& get() { return ptr; }
};
enum class HandSlot : int;
struct GameMode {
    bool buildBlock(BlockPos const& pos, uchar face, HandSlot hand, bool isSimTick);
};
struct MockNativeModeStorage {
    std::shared_ptr<GameMode> value = std::make_shared<GameMode>();
    std::shared_ptr<GameMode>& get() { return value; }
};
enum class BlockProperty { Door };
struct Facing {
    enum class Name { Down=0,Up=1,North=2,South=3,West=4,East=5 };
    static std::array<BlockPos,6> const& DIRECTION() {
        static std::array<BlockPos,6> const value{{{0,-1,0},{0,1,0},{0,0,-1},{0,0,1},{-1,0,0},{1,0,0}}};return value;
    }
    static std::array<uchar,6> const& OPPOSITE_FACING() {
        static std::array<uchar,6> const value{{1,0,3,2,5,4}};return value;
    }
};
struct Item {
    bool damageable{}, food{}, bucket{}, throwable{}, dye{}, fertilizer{}, pattern{};
    bool isDamageable() const { return damageable; }
    bool isFood() const { return food; }
    bool isBucket() const { return bucket; }
    bool isThrowable() const { return throwable; }
    bool isDye() const { return dye; }
    bool isFertilizer() const { return fertilizer; }
    bool isPattern() const { return pattern; }
};
struct Block;
struct ItemDescriptor {
    Item const* definition{};
    Item const* getItem() const { return definition; }
    // Boundary stand-in: production only uses this to recognise a resolved
    // block item; the fixture classifies through the item-definition flags.
    Block const* getBlock() const { return nullptr; }
};
struct ItemStack {
    int key{}, aux{}, count{};
    int netId{};
    std::string itemName{};
    bool blockItem{true};
    Block const* mBlock{};
    // Explicit boundary for the round-7 "do not evict a unique tool" policy.
    // Production reads the real Item definition through getDescriptor().
    bool nonBuildingItem{};
    std::string userData{};
    bool operator==(ItemStack const&) const = default;
    bool isNull() const { return count==0; }
    int getId() const { return key; }
    int getIdAux() const { return key; }
    int getAuxValue() const { return aux; }
    std::string getTypeName() const { return itemName; }
    ItemDescriptor getDescriptor() const {
        static Item const building{}; // no non-building flag
        static Item const utility{
            .damageable=true,.food=true,.bucket=true,.throwable=true,
            .dye=true,.fertilizer=true,.pattern=true};
        return {nonBuildingItem ? &utility : &building};
    }
};
struct Block {
    std::string name{"minecraft:stone"};
    std::map<std::string,std::string> states;
    unsigned mNetworkId{1};
    int material{1};
    bool air{}, doubleSlab{}, mismatchAllowed{};
    bool mayPlaceAllowed=true;
    bool mIsOpaqueFullBlock=true;
    bool interactive{};
    bool liquid{}, pickable{true}, replaceable{};
    struct Material { bool mLiquid; };
    Material getMaterial() const { return {liquid}; }
    template<class Region> bool mayPick(Region const&, Block const&, bool) const { return pickable; }
    unsigned replaceableBy{};
    template<class Region> bool canBeBuiltOver(Block const&, Region const&, BlockPos const&, Block const& placing) const {
        return replaceable || (replaceableBy && placing.mNetworkId==replaceableBy);
    }
    bool operator==(Block const& other) const { return mNetworkId==other.mNetworkId; }
    bool isAir() const { return air; }
    std::string const& getTypeName() const { return name; }
    Block const& getBlockType() const { return *this; }
    bool isSlabBlock() const { return name.ends_with("_slab"); }
    bool allowStateMismatchOnPlacement(Block const&,Block const&) const { return mismatchAllowed; }
    bool hasProperty(BlockProperty) const { return name.ends_with("_door"); }
    bool isInteractiveBlock() const { return interactive; }
    template<class Region> bool mayPlace(Region&,BlockPos const&) const { return mayPlaceAllowed; }
    Block const& getPlacementBlock(Player&,BlockPos const&,uchar,Vec3 const&,int) const;
};
struct BlockSource {
    Block const& getExtraBlock(BlockPos const&) const { return air; }
    Block air{.name="minecraft:air",.states={},.mNetworkId=0,.material=0,.air=true};
    std::map<BlockPos,Block> cells;
    Block const& getBlock(BlockPos const& p) const {
        auto it=cells.find(p);return it==cells.end()?air:it->second;
    }
};
struct Inventory { std::array<ItemStack,36> items{}; ItemStack const& getItem(int i) const { return items.at(i); } };
enum class GameType { Survival, Creative };
enum class HitResultType { Miss, Tile };
class Player {
public:
    struct FixtureHit {
        HitResultType mType{};
        bool mIsHitLiquid{}, mIndirectHit{};
        BlockPos mBlock{};
        Vec3 mPos{};
    } liveHit;
    FixtureHit traceRay(float, bool, bool) const { return liveHit; }
    GameType gameType{GameType::Survival};
    GameType getPlayerGameType() const { return gameType; }
    Vec2 rotation{17,0};
    Vec3 eye{}, view{1,0,0}; float reach=4;
    mutable int viewReads{};
    Inventory inventory; int selected{}, setSlotCalls{}; BlockSource region;
    MockNativeModeStorage mGameMode;
    MockSuppliesStorage mInventory;
    Inventory& getInventory() { return inventory; }
    int getSelectedItemSlot() const { return selected; }
    void setSelectedSlot(int i) {
        ++setSlotCalls;
        if (!fixtureLegacySlotSetterNoop) { selected=i; fixtureHeldSlot=i; }
    }
    Vec3 getPosition() const { return {}; }
    Vec3 getEyePos() const { return eye; }
    Vec3 getViewVector(float) const { ++viewReads; return view; }
    float getPickRange() const { return reach; }
    ActorRuntimeID getRuntimeID() const { return {555}; }
    int getDimensionId() const { return 0; }
    Level& getLevel() const { static Level testLevel; return testLevel; }
    Vec2 const& getRotation() const { return rotation; }
    BlockSource& getDimensionBlockSource() { return region; }
};
using LocalPlayer=Player;

namespace lholo::place::detail::native_inventory_swap {
// Boundary double for production local-player / mode / sender readiness; grants nothing.
bool nativeSwapEnabled(Player&) { return fixtureNativeSwapEnabled; }
}
struct PredictionInput { BlockPos cell;uchar face;Vec3 relative;int aux; };
std::vector<PredictionInput> predictionInputs;
Block const* suppliedPrediction{};
Block const* lastPredictionSource{};
Block const& Block::getPlacementBlock(Player& p,BlockPos const& cell,uchar face,Vec3 const& relative,int aux) const {
    lastPredictionSource=this;
    predictionInputs.push_back({cell,face,relative,aux});
    if(fixtureSlabPredictionByHit && isSlabBlock()) {
        // Supplied predictor result: check the production planner's use of the
        // face and support-relative hit, not native Bedrock predictor fidelity.
        static Block predicted;
        predicted=*this;
        predicted.states["minecraft:vertical_half"] =
            face==0 || (face!=1 && relative.y>=0.5f) ? "top" : "bottom";
        return predicted;
    }
    if(orientationProbe&&name.ends_with("_stairs")) {
        static Block predicted;predicted=*this;++predicted.mNetworkId;
        int dir=static_cast<int>(std::floor(std::fmod(p.rotation.y+360.F,360.F)/90.F));
        predicted.states["weirdo_direction"]=std::to_string(dir);
        predicted.states["upside_down_bit"]=relative.y>=0.5f?"1":"0";
        return predicted;
    }
    if(orientationProbe&&name.ends_with("_trapdoor")) {
        if(throwOnOverride&&p.rotation.y==0) throw std::runtime_error("supplied predictor fault");
        static Block predicted;predicted=*this;++predicted.mNetworkId;
        int direction=static_cast<int>(std::floor(std::fmod(p.rotation.y+360.0f,360.0f)/90.0f));
        predicted.states["direction"]=std::to_string(direction);
        predicted.states["upside_down_bit"]=relative.y>=0.5f?"1":"0";
        predicted.states["open_bit"]="0";
        return predicted;
    }
    if (orientationProbe && (lholo::place::detail::isGlazedTerracotta(name)
        || name == "minecraft:fence_gate" || name.ends_with("_fence_gate"))) {
        static Block predicted;
        predicted=*this;
        ++predicted.mNetworkId;
        int const quadrant=static_cast<int>(std::floor(
            std::fmod(p.rotation.y+360.F,360.F)/90.F));
        if (lholo::place::detail::isGlazedTerracotta(name))
            predicted.states["facing_direction"]=
                std::to_string(std::array<int,4>{3,4,2,5}[quadrant]);
        else predicted.states["direction"]=std::to_string(quadrant);
        return predicted; // Explicitly supplied model, not an actual native call.
    }
    if (orientationProbe && (name == "minecraft:observer"
        || name == "minecraft:piston" || name == "minecraft:sticky_piston"
        || name == "minecraft:dispenser" || name == "minecraft:dropper"
        || name == "minecraft:barrel" || name == "minecraft:crafter")) {
        // Synthetic version-independent FACE result. This fixture proves the
        // actual planner consumes a supplied native result; it does NOT claim
        // to reproduce Bedrock's exact orientation or multiplayer acceptance.
        if (throwOnOverride && p.rotation.x <= -60.F)
            throw std::runtime_error("supplied vertical predictor fault");
        static Block predicted;
        predicted = *this;
        ++predicted.mNetworkId;
        int const quadrant=static_cast<int>(std::floor(
            std::fmod(p.rotation.y+360.F,360.F)/90.F));
        int const facing=p.rotation.x<=-60.F ? 1
            : p.rotation.x>=60.F ? 0
            : std::array<int,4>{3,4,2,5}[quadrant];
        if (name == "minecraft:crafter") {
            auto const axis = p.rotation.x<=-60.F ? "up"
                : p.rotation.x>=60.F ? "down" : "horizontal";
            predicted.states["orientation"]=std::string(axis)+"_"+std::to_string(quadrant);
        } else {
            predicted.states["facing_direction"]=std::to_string(facing);
            if (fixtureObserverNeedsSelectedItem && name == "minecraft:observer"
                && p.getInventory().getItem(p.getSelectedItemSlot()).key != material)
                predicted.states["facing_direction"]="invalid-held-item";
        }
        return predicted;
    }
    return suppliedPrediction?*suppliedPrediction:*this;
}
template<class T> struct Field { T value{}; T& get() { return value; } };
enum class ContainerID { Inventory };
bool MockSupplies::selectSlot(int slot,ContainerID container) {
    ++fixtureSuppliesSelectCalls;
    if(!owner || container!=ContainerID::Inventory || slot<0 || slot>=9)
        return false;
    owner->selected=slot;fixtureHeldSlot=slot;
    ++owner->setSlotCalls;
    return true;
}
enum class InventorySourceType { ContainerInventory };
struct InventorySource {
    enum class InventorySourceFlags { NoFlag };
    InventorySourceType type;ContainerID container;InventorySourceFlags flags;
};
struct InventoryAction {
    InventorySource source;uint slot;ItemStack before,after;
};
struct InventoryTransaction {
    std::vector<InventoryAction> actions;
    void addAction(InventoryAction a) { actions.push_back(std::move(a)); }
};
struct ComplexInventoryTransaction {
    enum class Type { ItemUseTransaction,NormalTransaction };
    Type fixtureType=Type::ItemUseTransaction;
    Field<InventoryTransaction> mTransaction;
    virtual ~ComplexInventoryTransaction()=default;
    static std::unique_ptr<ComplexInventoryTransaction> fromType(Type, InventoryTransaction);
};
enum class HandSlot { Mainhand };
struct ItemUseInventoryTransaction:ComplexInventoryTransaction {
    enum class ActionType { Place }; enum class TriggerType { PlayerInput };
    enum class PredictedResult { Success }; enum class ClientCooldownState { Off };
    struct Descriptor { bool mIncludeNetIds{}; };
    Type mType{}; ActionType mActionType{}; TriggerType mTriggerType{};
    BlockPos mPos{}; uchar mFace{}; int mSlot{}; HandSlot mHand{};
    Vec3 mFromPos{},mClickPos{};
    PredictedResult mClientPredictedResult{}; ClientCooldownState mClientCooldownState{};
    unsigned mTargetBlockId{}; Field<Descriptor> mItem{}; ItemStack selected{};
    void setSelectedItem(ItemStack const& item) { selected=item; }
};
struct InventoryTransactionPacketPayload {
    std::unique_ptr<ComplexInventoryTransaction> tx;
    InventoryTransactionPacketPayload(std::unique_ptr<ComplexInventoryTransaction> p,bool):tx(std::move(p)) {}
};
enum class PlayerActionType { StartItemUseOn=28, StopItemUseOn=29 };
struct PlayerActionPacket {
    Field<ActorRuntimeID> mRuntimeId;
    PlayerActionType mAction{};
    Field<BlockPos> mPos,mResultPos;
    int mFace{};
    bool mIsFromServerPlayerMovementSystem{};
};
struct InventoryTransactionPacket {
    InventoryTransactionPacketPayload payload;
    explicit InventoryTransactionPacket(InventoryTransactionPacketPayload p):payload(std::move(p)) {}
};
struct MobEquipmentPacketPayload {
    ActorRuntimeID actor;
    ItemStack item;
    int slot,selectedSlot;
    ContainerID container;
    MobEquipmentPacketPayload(ActorRuntimeID actorId,ItemStack const& held,
        int targetSlot,int selected,ContainerID source)
        :actor(actorId),item(held),slot(targetSlot),selectedSlot(selected),container(source){}
};
struct MobEquipmentPacket {
    MobEquipmentPacketPayload payload;
    explicit MobEquipmentPacket(MobEquipmentPacketPayload p):payload(std::move(p)){}
};
struct Sent {
    BlockPos pos;Vec3 click;int slot;bool netIds;
    uchar face{};unsigned targetId{};ItemStack item{};std::uint64_t time{};
};
struct SwapSent { std::vector<InventoryAction> actions;std::uint64_t time{}; };
std::uint64_t fixtureTime{};
std::uint64_t GetTickCount64() { return fixtureTime; }
bool fixtureRightButtonDown{};
constexpr int VK_RBUTTON=0x02;
short GetAsyncKeyState(int) { return fixtureRightButtonDown ? -32768 : 0; }
std::uint32_t fixtureThreadId=1;
std::uint32_t GetCurrentThreadId() { return fixtureThreadId; }
bool fixtureLifecycleRunning=true, fixtureRuntimeReady=true;
int fixtureClientReads{};
bool factoryAvailable=true, clientAvailable=true, fixtureGui{}, heldExempt{};
bool normalFactoryAvailable=true;
int normalFactoryCalls{};
struct SentAction {PlayerActionType action;BlockPos pos;std::uint64_t time;};
std::vector<SentAction> sentActions;
std::vector<Sent> sent;
struct NativeBuildSent { BlockPos pos; uchar face; HandSlot hand; std::uint64_t time; bool isSimTick; };
std::vector<NativeBuildSent> nativeSent;
bool nativeBuildSucceeds = true;
bool nativeBuildAppliesLocally = false;
bool nativeBuildEmitsPacket = false;
std::function<void(Player&,lholo::place::detail::NativeBuildRequest const&,
    lholo::place::detail::NativeSendObservation&)> fixtureNativeReceipt;
bool fixtureThrowAfterNativeBuild{};
std::function<void()> fixtureAfterNativeBuild;
Block const* nativeBuildPlacedBlock{};
Player* fixtureNativePlayer{};
bool fixtureNativeDispatchSeen{};
bool GameMode::buildBlock(BlockPos const& pos, uchar face, HandSlot hand, bool isSimTick) {
    fixtureWireOrder.emplace_back("build",fixtureHeldSlot);
    fixtureNativeDispatchSeen = lholo::place::detail::nativeDispatchInProgress();
    nativeSent.push_back({pos,face,hand,fixtureTime,isSimTick});
    if (fixtureAfterNativeBuild) {
        auto callback=std::move(fixtureAfterNativeBuild);
        callback();
    }
    if (fixtureThrowAfterNativeBuild) {
        fixtureThrowAfterNativeBuild=false;
        throw std::runtime_error("native use may have crossed the sender");
    }
    if (nativeBuildAppliesLocally && nativeBuildPlacedBlock && fixtureNativePlayer) {
        auto const destination = pos + Facing::DIRECTION().at(face);
        fixtureNativePlayer->region.cells[destination] = *nativeBuildPlacedBlock;
    }
    return nativeBuildSucceeds;
}
namespace lholo::place::detail {
std::optional<NativeBuildRequest>& fixtureQueuedNativeBuild() {
    static std::optional<NativeBuildRequest> value;
    return value;
}
NativeBuildResult nativeBuildWithContext(
    Player& player, NativeBuildRequest const& request, bool
) {
    NativeBuildResult result{};
    NativeSendObservation observation{};
    {
        NativeSendObservationScope scope(observation);
        if (nativeBuildEmitsPacket) recordNativePlacePacket();
        auto const& gameMode=player.mGameMode.get();
        if (gameMode) {
            NativeDispatchScope dispatchScope;
            result.submitted=gameMode->buildBlock(
                BlockPos{request.supportX,request.supportY,request.supportZ},
                request.face,HandSlot::Mainhand,false);
        }
    }
    observation.expected=&request;
    if (fixtureNativeReceipt) fixtureNativeReceipt(player,request,observation);
    result.verifiedPlace=observation.verified();
    result.sendObserved=observation.placePackets!=0;
    result.localApplied=!player.region.getBlock(
        BlockPos{request.cellX,request.cellY,request.cellZ}).isAir();
    return result;
}
bool queueNativeBuild(NativeBuildRequest request) noexcept {
    auto& pending=fixtureQueuedNativeBuild();
    if (pending) return false;
    pending=request;
    return true;
}
bool nativeBuildBusy(Player const&) noexcept {
    return fixtureQueuedNativeBuild().has_value();
}
void cancelNativeBuild() noexcept { fixtureQueuedNativeBuild().reset(); }
void nativeBuildCompleted() noexcept {}
NativeBuildResult executeNativeBuildRequest(
    Player& player, NativeBuildRequest const& request
) noexcept {
    auto result=nativeBuildWithContext(player,request,request.rotationRequired);
    fixtureQueuedNativeBuild().reset();
    return result;
}
} // namespace lholo::place::detail
std::vector<SwapSent> swapSent;
int swaps{}, planned{};
std::vector<int> plannedCells;
std::map<int,bool> planOutcomes;
bool useActualPlanner{};
bool fixtureRealSupportForNative{};
bool fixtureDependentSupport{};
bool queueRotationOnPlan{};
bool fixtureApplySwapSynchronously{},fixtureTargetEchoOnly{};
bool fixtureThrowAfterUseSend{};
Player* fixtureSwapPlayer{};
struct PacketSender {
    void sendToServer(MobEquipmentPacket const& packet) {
        fixtureWireOrder.emplace_back("equip",packet.payload.selectedSlot);
        if (packet.payload.item.isNull()
            || packet.payload.slot!=packet.payload.selectedSlot
            || packet.payload.container!=ContainerID::Inventory)
            throw std::runtime_error("Malformed selected-equipment packet");
        // Test-only one-shot boundary: models another inventory owner moving
        // the stack between the equipment announcement and the use packet.
        if (fixtureAfterEquipment) {
            auto callback=std::move(fixtureAfterEquipment);
            fixtureAfterEquipment=nullptr;
            callback();
        }
    }
    void sendToServer(PlayerActionPacket const& packet) {
        sentActions.push_back({packet.mAction,packet.mPos.value,fixtureTime});
    }
    void sendToServer(InventoryTransactionPacket const& packet) {
        if(packet.payload.tx->fixtureType==ComplexInventoryTransaction::Type::NormalTransaction) {
            auto const actions=packet.payload.tx->mTransaction.value.actions;
            ++swaps;swapSent.push_back({actions,fixtureTime});
            if(fixtureApplySwapSynchronously && fixtureSwapPlayer)
                for(auto const& action:actions)
                    if (!fixtureTargetEchoOnly || action.slot==actions.back().slot)
                        fixtureSwapPlayer->inventory.items.at(action.slot)=action.after;
            return;
        }
        auto const& tx=static_cast<ItemUseInventoryTransaction const&>(*packet.payload.tx);
        fixtureWireOrder.emplace_back("send",tx.mSlot);
        sent.push_back({tx.mPos,tx.mClickPos,tx.mSlot,tx.mItem.value.mIncludeNetIds,tx.mFace,tx.mTargetBlockId,tx.selected,fixtureTime});
        if (fixtureThrowAfterUseSend) {
            fixtureThrowAfterUseSend=false;
            throw std::runtime_error("send crossed sender before reporting failure");
        }
    }
};
struct Client {
    Player* player{}; bool inputEnabled=true; PacketSender sender;
    Player* getLocalPlayer() const { return player; }
    bool isInGameInputEnabled() const { return inputEnabled; }
    PacketSender& getPacketSender() { return sender; }
} fixtureClient;
namespace ll::service { Client* getClientInstance() { ++fixtureClientReads;return clientAvailable?&fixtureClient:nullptr; } }
std::unique_ptr<ComplexInventoryTransaction> ComplexInventoryTransaction::fromType(Type type,InventoryTransaction) {
    if(type==Type::NormalTransaction) {
        ++normalFactoryCalls;
        if(!normalFactoryAvailable) return nullptr;
        auto tx=std::make_unique<ComplexInventoryTransaction>();tx->fixtureType=type;return tx;
    }
    return factoryAvailable?std::make_unique<ItemUseInventoryTransaction>():nullptr;
}
namespace lholo::place {
bool placementRuntimeReady();
bool placementRuntimeReady() { return fixtureRuntimeReady; }
namespace block {
// Manual placement deliberately differs from the neutral block->item fallback
// in production for some state-derived conversions. The fixture offset lets a
// test reproduce "backpack exact stack + hotbar neutral stack" without changing
// any production rule.
int fixtureManualPlacementAuxOffset{};
ItemStack makePlacementItem(Block const& b) { return {b.material,0,1}; }
ItemStack makeManualPlacementItem(Block const& b) {
    if (fixtureManualPlacementAuxOffset != 0 && b.name == "minecraft:hopper")
        return {b.material + fixtureManualPlacementAuxOffset,0,1};
    return makePlacementItem(b);
}
#include "BlockIdentity.inc"
}
namespace detail {
struct PlacementContext { Vec3 eye; float reachSquared; std::int64_t eyeX{},eyeY{},eyeZ{}; int viewX{},viewY{},viewZ{}; };
}
std::map<BlockPos,Block const*> fixtureAimedGhosts;
namespace projection {
struct Candidate { int x{},y{},z{};Block const* block{};bool missing=true; };
std::vector<Candidate> candidates;
std::map<BlockPos,Block const*> columnBlocks;
int rangeQueries{};
std::vector<Candidate> queryMissingCellsInRange(Player&,Vec3 const&,float) {
    ++rangeQueries;return candidates;
}
Candidate queryProjection(Player&,BlockPos const& p) {
    for(auto const& c:candidates) if(c.x==p.x&&c.y==p.y&&c.z==p.z) return c;
    return {};
}
Candidate queryPlacementProjection(Player& player,BlockPos const& p) {
    auto const projected=queryProjection(player,p);
    if (projected.block) return projected;
    auto const it=fixtureAimedGhosts.find(p);
    if (it!=fixtureAimedGhosts.end())
        return {p.x,p.y,p.z,it->second,player.region.getBlock(p).isAir()};
    return projected;
}
Candidate queryEasyPlaceColumnCell(Player& player,BlockPos const& p) {
    auto it=columnBlocks.find(p);
    if (it==columnBlocks.end()) return {};
    return {p.x,p.y,p.z,it->second,player.region.getBlock(p).isAir()};
}
namespace detail {
std::optional<std::array<int,3>> checkedVoxelRayOrigin(
    std::array<float,3> origin,std::array<float,3> dir,float reach
) {
    if (!(reach > 0) || !(std::isfinite(origin[0]) && std::isfinite(origin[1]) && std::isfinite(origin[2]))
        || !(std::isfinite(dir[0]) && std::isfinite(dir[1]) && std::isfinite(dir[2]))) return {};
    return std::array<int,3>{static_cast<int>(std::floor(origin[0])),
        static_cast<int>(std::floor(origin[1])),static_cast<int>(std::floor(origin[2]))};
}
}
}
namespace structure {
bool isGuiVisible() { return fixtureGui; }
bool shouldShowProjectedBlockName() { return false; }
}
namespace i18n {
enum class TextKey { ActionHintNoMatchingItem,ActionHintManualModeBlocked };
struct Message { TextKey key; };
}
namespace app {
namespace hook_lifecycle {
struct DetourGuard { explicit operator bool() const { return fixtureLifecycleRunning; } };
bool isRunning() noexcept { return fixtureLifecycleRunning; }
}
template<class F,class E> bool invokeNativeCallback(F&& fn,E&& error) {
    try {fn();return true;} catch(...) {error("supplied callback fault");return false;}
}
void reportNativeCallbackFailure(char const*,char const*) {}
}
namespace structure {
std::vector<i18n::TextKey> hints;
void showActionHint(i18n::Message const& m) { hints.push_back(m.key); }
}
namespace detail {
int rotatedQueueCalls{};float rotatedQueuePitch{},rotatedQueueYaw{};bool rotatedQueueStrict{};bool rotatedQueueStair{};bool rotatedQueueSneak{};
bool fixtureRotationBusy{};
bool fixtureExternalRotationBusy{};
bool fixtureOwnsCell{};
bool ownsQueuedPlacement(Player const&,BlockPos const& cell,unsigned) {return fixtureOwnsCell && cell==BlockPos{};}
bool shouldSuppressInteractivePlacementUse(Player&,BlockPos const&,unsigned);
std::optional<ItemUseInventoryTransaction> queuedUse;
bool rotationPlacementBusy(Player const&) noexcept { return fixtureRotationBusy; }
bool externalRotationPlacementBusy(Player const&) noexcept { return fixtureExternalRotationBusy; }
bool queueRotationPlacement(Player&,BlockPos const&,std::int64_t,unsigned,int,
    ItemStack const&,float pitch,float yaw,std::unique_ptr<ComplexInventoryTransaction> tx,
    bool mustMatchNative,bool mustPrimeStair,std::uint64_t,bool requiresSneak,bool explicitRotation,DoorPlacementPlan const* = nullptr) {
    queuedUse=static_cast<ItemUseInventoryTransaction const&>(*tx);
    if (mustMatchNative && !explicitRotation) return false;
    ++rotatedQueueCalls;rotatedQueuePitch=pitch;rotatedQueueYaw=yaw;
    rotatedQueueStrict=mustMatchNative;rotatedQueueStair=mustPrimeStair;rotatedQueueSneak=requiresSneak;
    return true;
}
enum class ManualTargetStatus { None,Ready,MissingMaterial };
ManualTargetStatus fixtureTargetStatus=ManualTargetStatus::None;
ManualTargetStatus manualTargetStatusUnderCrosshair(Player&) { return fixtureTargetStatus; }
}
namespace {
using detail::PlacementContext;
auto& placementState() { return detail::PlacementState::getInstance(); }
#include "ConstantsBody.inc"
struct ProjectionTarget { BlockPos cell,at;uchar face{};Block const* block{};Vec3 clickPos{};std::optional<detail::PlacementInteractionAngles> interactionRotation{};
    bool requireNativeRotationSync{}; bool floorBand{};
    detail::NativeOrientationClass orientationClass{detail::NativeOrientationClass::Unknown};
    bool itemSpecificPrediction{}; std::optional<BlockPos> rayAnchor{};
    std::optional<detail::DoorPlacementPlan> door{}; };
std::optional<ProjectionTarget> aimed;
std::vector<ProjectionTarget> aimedSequence;
std::size_t aimedSequenceIndex{};
std::vector<Vec3> fixtureRayDirections;
bool useActualRay{};
// The existing geometry regression cases explicitly retain the legacy strategy.
bool fixtureFarRay = false;
int lastRayDepth{-1};
bool lastRayFloorBand{};
[[maybe_unused]] bool lastRayPick{};
bool validFace(uchar f) { return f<6; }
BlockPos neighborOf(BlockPos const& p,uchar f) { return p+Facing::DIRECTION().at(f); }
uchar oppositeFace(uchar f) { return Facing::OPPOSITE_FACING().at(f); }
uchar faceToward(Vec3 const& v) {
    float x=std::abs(v.x),y=std::abs(v.y),z=std::abs(v.z);
    if(x>=y&&x>=z) return v.x>0?5:4;
    if(y>=z) return v.y>0?1:0;
    return v.z>0?3:2;
}
std::string serializedState(Block const& b,char const* k) {
    auto it=b.states.find(k);return it==b.states.end()?"":it->second;
}
bool sameSerializedState(Block const& p,Block const& g,char const* k) {
    auto v=serializedState(g,k);return !v.empty()&&serializedState(p,k)==v;
}
bool sameFirstPresentSerializedState(Block const& p,Block const& g,char const* a,char const* b) {
    return sameSerializedState(p,g,serializedState(g,a).empty()?b:a);
}
bool placementDirectionMatches(Block const& p,Block const& g) {
    return detail::placementDirectionStatesMatch(detail::placementDirectionRule(g.name),
        [&](char const* k){return serializedState(p,k);},[&](char const* k){return serializedState(g,k);});
}
bool isTwoBlockDoor(Block const& b) { return b.name.ends_with("_door")&&!serializedState(b,"upper_block_bit").empty(); }
bool isDoubleSlab(Block const& b) { return b.doubleSlab; }
bool manualSerializedPlacementMatches(Block const& p,Block const& g) {
    return detail::manualPlacementStateMapsMatch(g.name,g.states,p.states);
}
bool isFastOpaquePlacementCandidate(Block const& b) { return b.name=="minecraft:stone" || b.name=="minecraft:polished_blackstone_bricks" || b.name=="minecraft:cobbled_deepslate" || b.name=="minecraft:stone_bricks"; }
std::optional<uchar> deterministicSupportDirection(Block const& b) {
    auto facing=serializedState(b,"facing_direction");
    if(facing.empty()) facing=serializedState(b,"minecraft:facing_direction");
    return detail::deterministicSupportFace(b.name,facing,serializedState(b,"torch_facing_direction"));
}
bool slabTrialEnabled() { return false; }
bool singleForDouble(Block const& single,Block const& full) {
    return single.isSlabBlock() && !single.doubleSlab && full.doubleSlab && single.material==full.material;
}
bool slabPair(Block const& single,Block const& full,ItemStack const& held) {
    return single.isSlabBlock() && !single.doubleSlab && full.doubleSlab
        && single.material==full.material && held.key==full.material;
}
bool wouldMergeClickedSlab(Block const& a,Block const& b) {
    return a.isSlabBlock()&&b.isSlabBlock()&&!a.doubleSlab&&!b.doubleSlab&&a.material==b.material;
}
bool placementPredictionMatches(Block const&,Block const&,Block const*);
// Rename only the entry symbol; the extracted production planner body and all
// its decisions stay unchanged. Scheduling tests above supply planner outcomes;
// routing tests below call this actual body with a controlled predictor result.
std::int64_t packBlockPos(BlockPos const&);
bool coverageGlass(std::string_view);
bool coverageFullSupport(Block const&);
bool coverageExpansion(std::string_view);
bool coverageMatches(Block const&, Block const&);
#define resolveOrientedPlacement resolveOrientedPlacementActual
#include "PlannerBody.inc"
#undef resolveOrientedPlacement
// Existing offline tests call the pre-item argument shape. Keep that boundary
// explicit and route it through the production body with no item override.
bool resolveOrientedPlacementActual(Player& player,BlockSource& region,
    PlacementContext const& context,BlockPos const& cell,Block const& ghost,
    int aux,ProjectionTarget& out) {
    return resolveOrientedPlacementActual(player,region,context,cell,ghost,aux,
        nullptr,out);
}
// Include unchanged production Voxel DDA/column chooser, not a handwritten mock.
// Its recent-placement guard is defined in the extracted ExecutorBodies section.
bool recentlyPlaced(BlockPos const& cell,std::uint64_t now);
#define findProjectionTarget findProjectionTargetActual
#include "RaycastBody.inc"
#undef findProjectionTarget
template<class Stack> int swapCount(Stack const& stack);
#include "SwapBody.inc"
#include "EasyMultiZeroSwapMock.h"
std::int64_t packBlockPos(BlockPos const& p);
#include "ResumeBody.inc"
auto coverageStates(Block const& b) { return &b.states; }
bool coverageFullSupport(Block const& b) { return isFastOpaquePlacementCandidate(b); }
#include "NativeRouteBody.inc"
bool resolveOrientedPlacement(Player& player,BlockSource& region,PlacementContext const& context,BlockPos const& cell,
    Block const& b,int aux,Block const* itemBlock,ProjectionTarget& target) {
    ++planned;plannedCells.push_back(cell.x);
    target.orientationClass=detail::NativeOrientationClass::Stable;
    target.itemSpecificPrediction=itemBlock!=nullptr;
    if(useActualPlanner) return resolveOrientedPlacementActual(player,region,context,cell,b,aux,itemBlock,target);
    if(!planOutcomes[cell.x]) {
        target.orientationClass=detail::NativeOrientationClass::NoLegalCandidate;
        return false;
    }
    target={cell,cell,1,&b,{static_cast<float>(cell.x)+0.5f,0.25f,0.5f}};
    target.orientationClass=detail::NativeOrientationClass::Stable;
    target.itemSpecificPrediction=itemBlock!=nullptr;
    if (fixtureRealSupportForNative) {
        BlockPos const support{cell.x,cell.y,cell.z+1};
        region.cells[support]=b;
        target.at=support;
        target.face=static_cast<uchar>(Facing::Name::North);
        // The real planner chooses a point on the shared face. Give the route
        // policy a reachable, visible click point instead of the synthetic
        // low-Y point used for pure scheduling tests.
        target.clickPos={static_cast<float>(cell.x)+0.5f,
            static_cast<float>(cell.y)+0.5f,static_cast<float>(cell.z)+1.0f};
    }
    if (fixtureDependentSupport && cell.x>0) {
        // Model a prior locally predicted block; this is not server ACK.
        target.at={cell.x-1,cell.y,cell.z};
        target.face=static_cast<uchar>(Facing::Name::East);
        region.cells[target.at]=b;
        target.clickPos={static_cast<float>(cell.x),static_cast<float>(cell.y)+0.5f,
            static_cast<float>(cell.z)+0.5f};
    }
    if (queueRotationOnPlan && b.name=="minecraft:piston") {
        target.interactionRotation=detail::PlacementInteractionAngles{17.F,90.F};
        target.orientationClass=detail::NativeOrientationClass::NeedsRotation;
        target.requireNativeRotationSync=true;
    }
    return true;
}
PlacementContext makePlacementContext(Vec3 const& eye,Vec3 const&,float range) { return {eye,range*range}; }
void consumeBrokenProjectionCells(Player&,std::uint64_t) {}
void updateAimedProjectedBlockName(Block const*) {}
std::optional<ProjectionTarget> findProjectionTarget(Player& player,Vec3 const& origin,Vec3 const& dir,float distance,int depth = 1,
    bool floorBandEnabled = false, std::vector<BlockPos> const* skippedFloorCells = nullptr,
    bool pickMode = false, bool farRayEnabled = false) {
    lastRayDepth=depth;lastRayFloorBand=floorBandEnabled;lastRayPick=pickMode;
    fixtureRayDirections.push_back(dir);
    if (useActualRay) return findProjectionTargetActual(player,origin,dir,distance,depth,floorBandEnabled,skippedFloorCells,pickMode,farRayEnabled && fixtureFarRay);
    if (!aimedSequence.empty()) {
        auto const result=aimedSequenceIndex >= aimedSequence.size()
            ? aimedSequence.back() : aimedSequence[aimedSequenceIndex++];
        fixtureAimedGhosts[result.cell]=result.block;
        return result;
    }
    if (aimed) fixtureAimedGhosts[aimed->cell]=aimed->block;
    return aimed;
}
bool isManualPlacementHeldItemAllowed(Player&) { return heldExempt; }
#include "ExecutorBodies.inc"
struct FixtureGameMode;
bool isLocalManualBuild(FixtureGameMode&);
bool aimedBlockAcceptsRightClick(FixtureGameMode&,BlockPos const&);
void cancelPendingManualPress() { placementState().cancelManualPress(); }
struct FixtureGameMode {
    Player& mPlayer;bool local=true;int origins{};
    void origin(BlockPos const&,uchar,HandSlot) { ++origins; }
    void run(BlockPos const& pos,uchar face,HandSlot handSlot) {
#include "StartBuildBody.inc"
    }
};
bool isLocalManualBuild(FixtureGameMode& gm) { return gm.local&&placementState().manualMode(); }
bool aimedBlockAcceptsRightClick(FixtureGameMode& gm,BlockPos const& pos) {
    return detail::isInteractivePlacementSupport(gm.mPlayer.getDimensionBlockSource().getBlock(pos));
}
} // namespace
namespace detail {
#include "InteractiveUseBody.inc"
#include "NotifyBody.inc"
}
} // namespace lholo::place

int checks{},failures{};
void check(bool ok,char const* message) {
    ++checks;if(!ok) { ++failures;std::fprintf(stderr,"FAIL: %s\n",message); }
}
using namespace lholo::place;
void reset(Player& p) {
    detail::queuedUse.reset();detail::fixtureOwnsCell=false;
    placementState().resetWorldSession();placementState().setEasyPlaceMaxPerTick(1);
    p=Player{};p.mInventory.get()->owner=&p;
    fixtureSwapPlayer=&p;
    fixtureTargetEchoOnly=false;fixtureApplySwapSynchronously=false;fixtureThrowAfterUseSend=false;
    fixtureNativeSwapEnabled=false;fixtureNativeSwapReject=false;fixtureNativeSwapAmbiguous=false;
    fixtureNativeSwapAttempts=0;fixtureNativeSwapSlots.clear();fixtureDuringNativeSwap=nullptr;
    fixtureNativeSwapFault=0;fixtureNativeSwapReassignsNetId=true;
    detail::native_inventory_swap::failed=false;detail::native_inventory_swap::normalSends=0;
    fixtureClient.player=&p;fixtureClient.inputEnabled=true;
    fixtureHeldSlot=0;fixtureLegacySlotSetterNoop=false;
    fixtureSuppliesSelectCalls=0;fixtureWireOrder.clear();fixtureAfterEquipment=nullptr;
    fixtureTime=1000;fixtureRightButtonDown=true;fixtureGameTick.reset();factoryAvailable=true;clientAvailable=true;fixtureGui=false;heldExempt=false;
    fixtureThreadId=1;fixtureLifecycleRunning=true;fixtureRuntimeReady=true;fixtureClientReads=0;
    gGameTickThread.store(0);gTickActive.store(false);tEventResumeActive=false;
    sent.clear();sentActions.clear();nativeSent.clear();nativeBuildSucceeds=true;gPendingBdsStops.clear();swaps=0;planned=0;plannedCells.clear();planOutcomes.clear();projection::candidates.clear();projection::columnBlocks.clear();projection::rangeQueries=0;aimed.reset();aimedSequence.clear();aimedSequenceIndex=0;fixtureRayDirections.clear();fixtureAimedGhosts.clear();useActualRay=false;fixtureFarRay=false;lastRayDepth=-1;lastRayFloorBand=false;lastRayPick=false;
    predictionInputs.clear();suppliedPrediction=nullptr;lastPredictionSource=nullptr;
    fixtureNativeReceipt={};nativeBuildAppliesLocally=false;nativeBuildPlacedBlock=nullptr;fixtureNativePlayer=&p;fixtureNativeDispatchSeen=false;nativeBuildEmitsPacket=false;fixtureThrowAfterNativeBuild=false;fixtureAfterNativeBuild=nullptr;
    detail::setQaPlacementSettingsForTest({});
    detail::fixtureQueuedNativeBuild().reset();
    useActualPlanner=false;fixtureRealSupportForNative=false;fixtureDependentSupport=false;queueRotationOnPlan=false;
    orientationProbe=false;throwOnOverride=false;fixtureObserverNeedsSelectedItem=false;fixtureSlabPredictionByHit=false;detail::fixtureRotationBusy=false;detail::fixtureExternalRotationBusy=false;detail::rotatedQueueCalls=0;detail::rotatedQueuePitch=0;
    detail::rotatedQueueYaw=0;detail::rotatedQueueStrict=false;detail::rotatedQueueStair=false;detail::rotatedQueueSneak=false;
    normalFactoryAvailable=true;normalFactoryCalls=0;swapSent.clear();structure::hints.clear();detail::fixtureTargetStatus=detail::ManualTargetStatus::None;
}
#include "DeliveryChecks.h"
#include "CoverageChecks.h"
#include "OrientationChecks.h"
#include "StairStrictChecks.h"
#include "LatencyChecks.h"
#include "InventoryResumeChecks.h"
#include "ZeroTickSwapChecks.h"
#include "SmoothPlacementChecks.h"
#include "Round7SwapChecks.h"
#include "Round8AimChecks.h"
#include "TelemetryChecks.h"
#include "NativeBuildPolicyChecks.h"
#include "NativeQaChecks.h"
#include "EasyMultiZeroSwapChecks.h"
int main() {
    Player player;Block stone;reset(player);
    {
        ProjectionTarget plan{{0,0,0},{0,-1,0},1,&stone,{.5f,0,.5f}};
        plan.orientationClass=detail::NativeOrientationClass::Stable;
        plan.itemSpecificPrediction=true;
        player.eye={.5f,2,.5f};player.region.cells[plan.at]=stone;
        ItemStack live{};live.count=2;
        for (auto name : {"minecraft:glass","minecraft:tinted_glass","minecraft:light_blue_stained_glass"}) {
            Block glass=stone; glass.name=name; live.mBlock=&glass; plan.block=&glass;
            suppliedPrediction=&glass;
            check(coverageGlass(name) && coveragePrediction(player,plan,live),"exact live glass");
            Block wrong=glass; wrong.states["color"]="blue"; suppliedPrediction=&wrong;
            check(!coveragePrediction(player,plan,live),"extra deterministic state");
            wrong=glass; ++wrong.mNetworkId;
            check(!coveragePrediction(player,plan,live),"different glass permutation");
            live.mBlock=nullptr;
            check(!coveragePrediction(player,plan,live),"ghost only");
        }
        check(!coverageGlass("minecraft:ice") && !coverageGlass("other:glass")
            && !coverageGlass("minecraft:custom_stained_glass"),"glass allowlist");
        suppliedPrediction=nullptr;reset(player);
    }
    {
        for (auto name : {"minecraft:oak_fence","minecraft:glass_pane","minecraft:iron_bars",
                          "minecraft:red_stained_glass_pane","minecraft:cobblestone_wall"}) {
            Block expected=stone; expected.name=name;
            auto key=expected.name.ends_with("_wall") ? "wall_post_bit" : "connection_east";
            expected.states={{key,"0"},{"variant","a"}};
            Block observed=expected; ++observed.mNetworkId;
            check(!coverageMatches(expected,observed),"unexplained ID change");
            observed.states[key]="1";
            check(coverageMatches(expected,observed),"derived connection only");
            observed.states["variant"]="b"; observed.mismatchAllowed=true;
            check(!coverageMatches(expected,observed),"official mismatch cannot promote variant");
            observed.states.erase("variant");
            check(!coverageMatches(expected,observed),"missing variant");
        }
        check(!coverageConnection("other:oak_fence") && !coverageConnection("minecraft:wall")
            && !coverageConnection("minecraft:oak_fence_gate"),"connection family boundary");
    }
    {
        detail::NativeBuildRequest req{};
        req.supportX=-4; req.clickX=-3.5f; req.face=1; req.slot=2; req.supportNetworkId=77;
        detail::NativeSendObservation observation{}; observation.expected=&req;
        check(observation.matches(-4,0,0,1,2,77,.5f,0,0),"exact packet");
        check(!observation.matches(-3,0,0,1,2,77,.5f,0,0)
            && !observation.matches(-4,0,0,1,3,77,.5f,0,0)
            && !observation.matches(-4,0,0,1,2,77,.6f,0,0),"wrong packet");
        observation.placePackets=1;
        check(!observation.verified(),"sender did not return");
        observation.matchingReturns=1;
        check(observation.verified(),"single matching return");
        observation.placePackets=2;
        check(!observation.verified(),"duplicate packet");
    }
    {
        for (auto name : {"minecraft:oak_stairs","minecraft:iron_trapdoor","minecraft:oak_fence_gate"}) {
            Block b=stone;b.name=name; ItemStack live{};live.count=2;live.mBlock=&b;
            ProjectionTarget plan{{0,0,0},{-1,0,0},5,&b,{0,.75f,.5f}};
            plan.orientationClass=detail::NativeOrientationClass::Stable;
            plan.itemSpecificPrediction=plan.requireNativeRotationSync=true;
            plan.interactionRotation=detail::PlacementInteractionAngles{player.rotation.x,player.rotation.y};
            suppliedPrediction=&b;
            check(currentInputPlan(player,plan,live),"stable exact queue admission");
            plan.clickPos.y=.5f;
            check(currentInputPlan(player,plan,live)==b.name.ends_with("_gate"),"only half-sensitive midpoint waits");
            plan.clickPos.y=.75f; ++plan.interactionRotation->yaw;
            check(!currentInputPlan(player,plan,live),"orientation changed");
        }
        suppliedPrediction=nullptr;reset(player);
    }
    {
        Block full=stone;full.name="minecraft:double_stone_slab";full.doubleSlab=true;
        Block half=stone;half.name="minecraft:stone_slab";half.states["top_slot_bit"]="0";
        ItemStack stack{};stack.key=1;stack.count=2;
        check(verifiedBottomSlab(half,full,stack),"legal lower intermediate");
        reset(player);
        placementState().setPlacementMode(PlacementMode::Easy);
        player.region.cells[{0,-1,0}]=stone;
        ProjectionTarget plan{};
        auto resolveSlab=[&] {
            return resolveOrientedPlacementActual(player,player.region,makePlacementContext({.5f,2,.5f},{0,-1,0},5),
                {},full,0,&half,plan);
        };
        check(resolveSlab() && plan.at!=plan.cell,"double slab starts with a single slab on real support");
        placementState().observePlacementTick(20);
        markSubmittedPlacement(plan,fixtureTime);
        player.region.cells[{}]=half;
        projection::candidates={{0,0,0,&full,false}};
        auto aimHalf=[&]{return findProjectionTargetActual(player,{.5f,2.5f,.5f},{0,-1,0},5,1);};
        check(!aimHalf(),"same tick cannot submit two slab clicks");
        placementState().observePlacementTick(21);
        fixtureTime+=50;
        player.region.cells[{}].material=2;
        check(!aimHalf() && recentlyPlaced({},fixtureTime),"wrong half keeps first click locked");
        player.region.cells[{}]=half;
        Block changed=full;
        ++changed.mNetworkId;
        projection::candidates={{0,0,0,&changed,false}};
        check(!aimHalf() && recentlyPlaced({},fixtureTime),"different projection cannot unlock first click");
        projection::candidates={{0,0,0,&full,false}};
        auto aimedSlab=aimHalf();
        check(aimedSlab && aimedSlab->cell==BlockPos{} && aimedSlab->block==&full,
              "ray selects an occupied half despite non-missing correction");
        check(resolveSlab() && plan.at==plan.cell && plan.face==1 && plan.clickPos.y==.5f,
              "second slab uses exposed upper face");
        stack.mBlock=&half;
        player.inventory.items[0]=stack;
        check(detail::isPlacementSent(placeBlock(player,plan,0,stack)),"second slab dispatched");
        markSubmittedPlacement(plan,fixtureTime);
        placementState().observePlacementTick(22);
        fixtureTime+=50;
        check(!aimHalf() && recentlyPlaced({},fixtureTime),"unconfirmed merge cannot submit a third click");
        player.region.cells[{}].states["top_slot_bit"]="1";
        check(placeBlock(player,plan,0,stack)==detail::PlacementDispatchResult::Rejected,
              "stale slab face cannot dispatch");
        check(resolveSlab() && plan.face==0,"upper half merges on its underside");
        player.region.cells[{}].material=2;
        check(!resolveSlab(),"wrong slab material cannot merge");
        player.region.cells[{}]=full;
        check(!resolveSlab(),"completed double slab stops");
        reset(player);
        half.states["minecraft:vertical_half"]="top";
        check(!verifiedBottomSlab(half,full,stack),"contradictory half");
        half.states["minecraft:vertical_half"]="bottom";half.material=2;
        check(!verifiedBottomSlab(half,full,stack),"different slab variant");
        detail::DoorPlacementPlan snapshot{},fresh{};
        BlockPos lower{0,0,0};
        check(detail::captureDoorNeighbors(player.region,lower,snapshot),"door pair free");
        player.region.cells[{1,1,0}]=stone;
        check(detail::captureDoorNeighbors(player.region,lower,fresh) && fresh!=snapshot,"hinge neighbor changed");
        player.region.cells[{0,1,0}]=stone;
        check(!detail::captureDoorNeighbors(player.region,lower,fresh),"door upper blocked");
        reset(player);
    }
    {
        Block glass=stone; glass.name="minecraft:glass";glass.material=2;glass.mNetworkId=2;
        Block fence=glass; fence.name="minecraft:oak_fence";fence.material=3;fence.mNetworkId=3;
        Block torch=glass;torch.name="minecraft:torch";torch.material=4;torch.mNetworkId=4;
        torch.states["torch_facing_direction"]="top";
        auto setup=[&](int fault) {
            reset(player);placementState().setPlacementMode(PlacementMode::EasyMulti);
            placementState().setEasyPlaceMaxPerTick(4);
            fixtureNativeSwapEnabled=useActualPlanner=nativeBuildEmitsPacket=true;
            player.eye={.5f,2,.5f};player.reach=6;
            int i=0;
            for (auto* block : {&stone,&glass,&fence,&torch}) {
                auto& item=player.inventory.items[i];item={block->material,0,3};item.mBlock=block;
                int x=3-i++;
                player.region.cells[{x,-1,0}]=stone;
                aimedSequence.push_back(ProjectionTarget{{x,0,0},{},1,block});
            }
            fixtureNativeReceipt=[fault](Player& p,detail::NativeBuildRequest const& req,
                                         detail::NativeSendObservation& obs) {
                auto& held=p.inventory.items[req.slot];
                if (obs.matches(req.cellX,-1,0,1,req.slot,1,.5f,1,.5f)) ++obs.matchingReturns;
                if (fault==1 && req.slot==1) ++obs.placePackets;
                if (!(fault==2 && req.slot==1)) --held.count;
                p.region.cells[{req.cellX,0,0}]=*held.mBlock;
                if (fault==3 && req.slot==1) ++p.inventory.items[0].netId;
            };
        };
        setup(0);tickEasyPlaceImpl(player);
        check(nativeSent.size()==3 && sent.size()==1 && sent.front().slot==3
            && sent.front().face==1 && sent.front().targetId==1,"real planner stone glass fence torch tail");
        for (auto name : {"minecraft:oak_log","minecraft:deepslate","minecraft:stone_slab"}) {
            setup(0);
            Block axis=fence;axis.name=name;
            if (axis.isSlabBlock()) axis.states["minecraft:vertical_half"]="bottom";
            else axis.states["pillar_axis"]="y";
            aimedSequence[2].block=&axis;
            player.inventory.items[2].mBlock=&axis;
            tickEasyPlaceImpl(player);
            check(nativeSent.size()==3 && sent.size()==1 && player.inventory.items[2].count==2,
                "glass to slab, log or deepslate uses the actual stack");
        }
        for (int fault : {1,2,3}) {
            setup(fault);tickEasyPlaceImpl(player);
            check(nativeSent.size()==2 && sent.empty(),"duplicate, missing debit or replaced generation stops mixed chain");
        }
        reset(player);
    }
    {
        Block full=stone;full.name="minecraft:double_stone_slab";full.doubleSlab=true;full.mNetworkId=19;
        Block half=stone;half.name="minecraft:stone_slab";half.states["minecraft:vertical_half"]="bottom";
        half.mNetworkId=18;
        for (int fault : {0,1,2,3,4}) {
            reset(player);placementState().setPlacementMode(PlacementMode::EasyMulti);
            placementState().setEasyPlaceMaxPerTick(2);player.eye={.5f,2,.5f};
            projection::candidates={{0,0,0,&full}};
            player.region.cells[{0,-1,0}]=stone;
            auto& held=player.inventory.items[0];held={1,0,fault==1?1:2};held.mBlock=&half;
            nativeBuildEmitsPacket=true;
            fixtureNativeReceipt=[&](Player& p,detail::NativeBuildRequest const& req,
                                      detail::NativeSendObservation& obs) {
                bool const merge=req.supportY==0;
                if (obs.matches(0,req.supportY,0,1,0,merge?18:1,.5f,merge?.5f:1.f,.5f)) ++obs.matchingReturns;
                auto& cell=p.region.cells[{0,0,0}];cell=merge?full:half;
                if (fault==2) cell.states["minecraft:vertical_half"]="top";
                if (fault!=3) --held.count;
                if (fault==4) ++obs.placePackets;
            };
            trialDoubleSlab(player,ProjectionTarget{{0,0,0},{},1,&full},makePlacementContext(player.eye,player.view,4));
            check(nativeSent.size()==(fault==0?2u:fault==1?0u:1u),"merge requires two items and exact first receipt");
            if (!fault) check(held.isNull() && nativeSent.back().pos==BlockPos{0,0,0}
                && recentlyPlaced({0,0,0},fixtureTime),"merge consumes two on distinct supports under cell lock");
        }
        reset(player);
    }
    {
        for (auto name : {"minecraft:stone_slab","minecraft:oak_log","minecraft:deepslate"}) {
            reset(player);placementState().setPlacementMode(PlacementMode::EasyMulti);
            player.eye={-2,1,.5f};
            Block shape=stone;shape.name=name;
            if (shape.isSlabBlock()) shape.states["minecraft:vertical_half"]="top";
            else shape.states["pillar_axis"]="x";
            player.region.cells[{1,0,0}]=stone;
            auto& held=player.inventory.items[0];held={1,0,2};held.mBlock=&shape;
            ProjectionTarget plan{};
            check(resolveOrientedPlacementActual(player,player.region,makePlacementContext(player.eye,player.view,4),
                {0,0,0},shape,0,&shape,plan) && plan.face==4
                && (!shape.isSlabBlock() || plan.clickPos.y==.75f)
                && coveragePrediction(player,plan,held),"exact upper slab or horizontal axis on side support");
            Block wrong=shape;
            if (shape.isSlabBlock()) wrong.states["minecraft:vertical_half"]="bottom";
            else wrong.states["pillar_axis"]="z";
            suppliedPrediction=&wrong;
            check(!coveragePrediction(player,plan,held),"changed half or axis blocks fresh dispatch");
        }
        reset(player);
    }
    for (auto name : {"minecraft:spruce_leaves", "minecraft:azalea_leaves_flowered"}) {
        reset(player);
        placementState().setPlacementMode(PlacementMode::Easy);
        Block ghost=stone;
        ghost.name=name;
        ghost.states={{"persistent_bit","1"},{"update_bit","1"}};
        Block predicted=ghost;
        predicted.mNetworkId=301;
        predicted.states={{"persistent_bit","0"},{"update_bit","0"}};
        check(placementPredictionMatches(predicted,ghost) && coverageMatches(ghost,predicted),
              "leaf decay flags are not required for placement or confirmation");
        auto& held=player.inventory.items[2];
        held={55,4,8};
        held.itemName=name;
        held.mBlock=&predicted;
        check(findItemSlot(player,ghost).slot==2 && findItemSlot(snapshotInventory(player),ghost).slot==2,
              "leaf species selects inventory material independently of decay flags");
        player.region.cells[{0,-1,0}]=stone;
        ProjectionTarget plan{};
        check(resolveOrientedPlacementActual(player,player.region,makePlacementContext({}, {},5),
              {},ghost,4,&predicted,plan),"easy placement accepts leaf update differences");
        predicted.states["variant"]="other";
        check(!placementPredictionMatches(predicted,ghost) && !coverageMatches(ghost,predicted),
              "unknown leaf states remain strict");
        predicted=ghost;
        predicted.name=held.itemName="minecraft:oak_leaves";
        check(!placementPredictionMatches(predicted,ghost) && findItemSlot(player,ghost).slot<0,
              "leaf species must match");
    }
    // The planner must reject even a permissive predictor when the real
    // clicked face cannot produce the requested axis or signed direction.
    for(auto name:{"minecraft:birch_log","minecraft:stripped_spruce_log","minecraft:end_rod"}) {
        bool const rod=std::string_view(name)=="minecraft:end_rod";
        for(uchar wanted=0;wanted<6;++wanted) {
            Block ghost=stone;ghost.name=name;ghost.mNetworkId=100+wanted;
            ghost.mismatchAllowed=true;
            if(rod) ghost.states["facing_direction"]=std::to_string(wanted);
            else ghost.states["pillar_axis"]=wanted<2?"y":wanted<4?"z":"x";
            Block wrong=ghost;
            if(rod) wrong.states["facing_direction"]=std::to_string(wanted^1);
            else wrong.states["pillar_axis"]=wanted<2?"z":"y";
            check(!placementPredictionMatches(wrong,ghost),"orientation beats permissive runtime mismatch");
            for(uchar face=0;face<=6;++face) {
                reset(player);placementState().setPlacementMode(PlacementMode::Easy);
                if(face<6)player.region.cells[neighborOf({},oppositeFace(face))]=stone;
                ProjectionTarget plan{};
                bool ok=resolveOrientedPlacementActual(player,player.region,
                    makePlacementContext({}, {}, 5),{},ghost,0,&ghost,plan);
                bool expect=rod ? face==wanted : face/2==wanted/2;
                check(ok==expect && (!ok || (plan.face==face && plan.at!=plan.cell)),
                    "axis and rod require an adjacent support with the right face");
            }
            if(rod) {
                reset(player);
                Block tip=ghost;tip.states["facing_direction"]=std::to_string(wanted^1);
                player.region.cells[neighborOf({},wanted)]=tip;
                ProjectionTarget plan{};
                check(resolveOrientedPlacementActual(player,player.region,
                    makePlacementContext({}, {}, 5),{},ghost,0,&ghost,plan) && plan.face==(wanted^1),
                    "end rods on matching tips reverse only with matching prediction");
                suppliedPrediction=&wrong;
                check(!resolveOrientedPlacementActual(player,player.region,
                    makePlacementContext({}, {}, 5),{},ghost,0,&ghost,plan),
                    "rod cannot use mismatch tolerance or air fallback");
            }
        }
    }
    reset(player);
    // A liquid or replaceable neighbor is not a real click support, even
    // when the native predictor returns exactly the requested permutation.
    {
        BlockPos cell{0,0,0}, west{-1,0,0}, below{0,-1,0};
        auto& region=player.region;
        region.cells[below]=stone;
        for (auto name : {"minecraft:water","minecraft:flowing_water",
                          "minecraft:lava","minecraft:flowing_lava",
                          "minecraft:short_grass","minecraft:snow_layer"}) {
            Block bad=stone;
            bad.name=name;
            bad.liquid=bad.name.ends_with("water") || bad.name.ends_with("lava");
            bad.replaceable=!bad.liquid;
            region.cells[west]=bad;
            check(!detail::isValidPlacementSupport(region,west,stone),"invalid support rejected");
            auto target=selectPlacementTarget(region,cell,{1,0,0},&stone);
            check(target.at==below && target.face==1,"skip invalid preferred neighbor");
            check(!detail::placementSupportStillValid(region,west,5,cell,stone),
                "send boundary rejects replacement support");
            ProjectionTarget stale{cell,west,5,&stone,Vec3{0.0f,0.5f,0.5f}};
            check(placeBlock(player,stale,0,{1,0,64})==detail::PlacementDispatchResult::Rejected
                && sent.empty() && nativeSent.empty() && detail::rotatedQueueCalls==0,
                "actual dispatch never sends through invalid support");
            suppliedPrediction=&stone;
            ProjectionTarget resolved;
            check(resolveOrientedPlacementActual(player,region,
                makePlacementContext({-2.0f,0.5f,0.5f},{1,0,0},4),cell,stone,0,&stone,resolved)
                && resolved.at==below && resolved.face==1,
                "actual oriented planner chooses alternative support");
        }
        Block unpickable=stone; unpickable.pickable=false;
        region.cells[west]=unpickable;
        check(!detail::isValidPlacementSupport(region,west,stone),"unpickable support rejected");
        Block interactive=stone; interactive.interactive=true;
        region.cells[west]=interactive;
        check(detail::placementSupportStillValid(region,west,5,cell,stone),
            "interactive support remains eligible for its existing route");
        check(!detail::placementSupportStillValid(region,west,4,cell,stone),
            "wrong face cannot resolve to planned cell");
        check(detail::placementSupportStillValid(region,cell,5,cell,stone),
            "explicit air target remains eligible");
        region.cells[cell]=stone;
        check(!detail::placementSupportStillValid(region,cell,5,cell,stone),
            "stale air target rejected");
        reset(player);
    }

    {
        for (auto name: {"minecraft:chest","minecraft:oak_trapdoor","minecraft:oak_fence_gate",
                         "minecraft:unpowered_repeater","minecraft:hopper"}) {
            reset(player);
            Block support=stone; support.name=name; // SDK false negative is intentional.
            player.region.cells[{-1,0,0}]=support;
            ProjectionTarget target{{0,0,0},{-1,0,0},5,&stone,Vec3{0.0f,0.5f,0.5f}};
            check(detail::isInteractivePlacementSupport(support),"interactive family recognized");
            check(placeBlock(player,target,0,{1,0,64})==detail::PlacementDispatchResult::Queued
                && detail::rotatedQueueCalls==1 && detail::rotatedQueueSneak
                && sent.empty() && nativeSent.empty(),"interactive support queues sneak, never raw use");
        }
        Block fence=stone;fence.name="minecraft:oak_fence";
        check(!detail::isInteractivePlacementSupport(fence),"ordinary fence not interaction family");
        reset(player);
        // Native right-click arbitration must be narrowly scoped to the
        // exact adjacent ready ghost, not all interactions with containers.
        Block chest=stone; chest.name="minecraft:chest";
        BlockPos support{-1,0,0}, cell{0,0,0};
        player.region.cells[support]=chest;
        player.inventory.items[0]={1,0,64,101};
        aimed=ProjectionTarget{cell,support,5,&stone,Vec3{0.0f,0.5f,0.5f}};
        check(!detail::shouldSuppressInteractivePlacementUse(player,support,5),
            "disabled placement leaves ordinary chest interaction");
        placementState().setEnabled(true);
        planOutcomes[0]=true;
        check(!detail::shouldSuppressInteractivePlacementUse(player,support,5),
            "candidate alone does not steal ordinary use before scheduler admission");
        detail::fixtureOwnsCell=true;
        check(detail::shouldSuppressInteractivePlacementUse(player,support,5),
            "ready ghost owns exact clicked support face");
        check(!detail::shouldSuppressInteractivePlacementUse(player,support,4),
            "another face preserves ordinary use");
        aimed.reset();
        check(!detail::shouldSuppressInteractivePlacementUse(player,support,5),
            "no projection preserves ordinary use");
        aimed=ProjectionTarget{cell,support,5,&stone,Vec3{0.0f,0.5f,0.5f}};
        player.inventory.items[0]={};
        check(!detail::shouldSuppressInteractivePlacementUse(player,support,5),
            "missing material preserves ordinary use");
        player.inventory.items[0]={1,0,64,101};
        fixtureGui=true;
        check(!detail::shouldSuppressInteractivePlacementUse(player,support,5),
            "GUI preserves ordinary use");
        fixtureGui=false;
        placementState().setManualMode(true);heldExempt=true;
        check(!detail::shouldSuppressInteractivePlacementUse(player,support,5),
            "manual exempt item preserves ordinary use");
        reset(player);placementState().setManualMode(true);
        player.region.cells[support]=chest;
        setupCrosshair(player,stone);
        FixtureGameMode gm{player};
        gm.run(support,4,HandSlot::Mainhand);
        check(gm.origins==1 && !placementState().manualPlaceRequested(),"manual wrong face stays vanilla");
        detail::fixtureRotationBusy=true;
        check(!detail::shouldSuppressInteractivePlacementUse(player,support,5),"busy unrelated request stays vanilla");
        detail::fixtureRotationBusy=false;
        Block base=stone;base.mNetworkId=88;
        player.inventory.items[0].mBlock=&base;
        player.region.cells[support].replaceableBy=88;
        check(!detail::shouldSuppressInteractivePlacementUse(player,support,5),"support evaluated against stack block");
        player.region.cells[support].replaceableBy=0;
        useActualPlanner=true;
        Block door=stone;door.name="minecraft:oak_door";door.states["upper_block_bit"]="0";
        player.region.cells[{0,1,0}]=stone;
        setupCrosshair(player,door);suppliedPrediction=&door;
        check(!detail::shouldSuppressInteractivePlacementUse(player,support,5),"blocked door leaves chest usable");
        check(!detail::queuedPredictionMatches(player,cell,door,player.inventory.items[0],1,{.5f,1,.5f},17,90),
            "delayed door cannot place through occupied upper half");
        player.region.cells.erase({0,1,0});
        Block lichen=stone;lichen.name="minecraft:glow_lichen";lichen.states["multi_face_direction_bits"]="63";
        setupCrosshair(player,lichen);player.inventory.items[0].itemName=lichen.name;suppliedPrediction=&lichen;
        check(!detail::shouldSuppressInteractivePlacementUse(player,support,5),"lichen cannot claim chest support");
        setupCrosshair(player,stone);useActualPlanner=false;
        auto const savedLook=player.rotation;
        check(!detail::queuedPredictionMatches(player,cell,stone,player.inventory.items[0],5,{1,.5f,.5f},17,90)
            && player.rotation.x==savedLook.x && player.rotation.y==savedLook.y,
            "changed prediction cancels shifted placement and restores look");
        check(detail::shouldSuppressInteractivePlacementUse(player,support,5)
            && !detail::shouldSuppressInteractivePlacementUse(player,support,5),"failed second manual press stays vanilla");
        reset(player);
    }
    // Protected utility names win even when the SDK's generic flags miss them.
    {
        reset(player);
        for(int i=0;i<9;++i)player.inventory.items[i]={i+1,0,64};
        placementState().setPlacementMode(PlacementMode::Easy);
        auto const now=GetTickCount64();
        auto use=[&](int slot){placementState().recordMaterialUse(player.inventory.items[slot].getIdAux(),now);};
        use(1);use(2);use(1);use(2);
        check(chooseHotbarSwapTarget(player,true)==3,"retain alternating A/B over one-off C");
        placementState().resetDimensionSession();
        check(chooseHotbarSwapTarget(player,true)==1,"world reset forgets recurring materials");
        player.inventory.items[0].itemName="minecraft:firework_rocket";
        check(chooseHotbarSwapTarget(player,false)==1 && chooseHotbarSwapTarget(player,true)!=0,
            "full bar never evicts selected rocket in either exchange policy");
        for(int i=1;i<9;++i)player.inventory.items[i].nonBuildingItem=true;
        check(chooseHotbarSwapTarget(player,false)==-1 && chooseHotbarSwapTarget(player,true)==-1,
            "all utility bar refuses exchange rather than evicting tools");
        player.inventory.items[5]={};
        check(chooseHotbarSwapTarget(player,false)==5,"empty slot remains eligible");
        fast::protectedSlots=1<<5;
        check(chooseHotbarSwapTarget(player,false)==-1 && chooseHotbarSwapTarget(player,true)==-1,
            "locked empty slot is not a destination");
        fast::protectedSlots=0;
    }
    for(uchar sf=0;sf<6;++sf) {
        reset(player);
        int const bit=detail::glowLichenSupportBit(sf);
        Block lichen{.name="minecraft:glow_lichen",.states={{"multi_face_direction_bits",std::to_string(bit)}},.mNetworkId=2};
        suppliedPrediction=&lichen;
        auto at=neighborOf({},sf);
        player.region.cells[at]=stone;
        ProjectionTarget target;
        check(resolveOrientedPlacementActual(player,player.region,makePlacementContext({.5f,.5f,.5f}, {},4),{},lichen,0,&lichen,target)
            && target.at==at && target.face==oppositeFace(sf),"lichen face matches real support");
        Block expected=lichen;expected.states["multi_face_direction_bits"]=std::to_string(bit|detail::glowLichenSupportBit(oppositeFace(sf)));
        player.region.cells[{}]=lichen;
        player.region.cells[neighborOf({},oppositeFace(sf))]=stone;
        suppliedPrediction=&expected;
        check(resolveOrientedPlacementActual(player,player.region,makePlacementContext({.5f,.5f,.5f}, {},4),{},expected,0,&lichen,target)
            && target.face==sf,"add a missing face without removing existing faces");
        check(!canAddGlowLichenFace(stone,expected) && !canAddGlowLichenFace(expected,expected),
            "lichen cannot replace foreign or complete block");
    }
    reset(player);
    // Native predictor boundary inputs, all support faces and +/-section edges.
    // A matching predictor output is SUPPLIED, not claimed to be engine-proven.
    for(auto cell:{BlockPos{-17,64,16},BlockPos{16,-4,-17}}) for(uchar sf=0;sf<6;++sf) {
        reset(player);Block trapdoor{.name="minecraft:oak_trapdoor",.states={{"direction","2"},{"upside_down_bit","1"},{"open_bit","0"}},.mNetworkId=2};
        Block predicted=trapdoor;suppliedPrediction=&predicted;
        auto support=neighborOf(cell,sf);player.region.cells[support]=stone;
        PlacementContext context{{static_cast<float>(cell.x)+0.5f,static_cast<float>(cell.y)+0.5f,static_cast<float>(cell.z)+0.5f},64};
        ProjectionTarget target;
        check(resolveOrientedPlacementActual(player,player.region,context,cell,trapdoor,7,&trapdoor,target),"actual planner admits supplied matching support prediction");
        check(target.at==support&&target.face==oppositeFace(sf),"actual planner chooses clicked support and opposite face");
        check(!predictionInputs.empty()&&predictionInputs.front().cell==cell&&predictionInputs.front().aux==7,"native prediction receives target cell and actual stack aux");
        auto const& input=predictionInputs.front();
        check(input.relative.x>=0&&input.relative.x<=1&&input.relative.y>=0&&input.relative.y<=1&&input.relative.z>=0&&input.relative.z<=1,"predictor receives support-relative hit across world heights");
        auto const action=placeBlock(player,target,0,{1,7,64});
        check(action==detail::PlacementDispatchResult::Queued
            && sent.empty() && detail::rotatedQueueStrict,
            "R19 trapdoor use carries native matched input rather than independent legacy");
        check(target.at==support && target.face==oppositeFace(sf),
            "R19 transaction keeps the validated support face");
        std::printf("planner cell=(%d,%d,%d) support=(%d,%d,%d) face=%u aux=%d hit=(%.2f,%.2f,%.2f) predicted=supplied-match send=called apply=NOT_RUN\n",
            cell.x,cell.y,cell.z,support.x,support.y,support.z,static_cast<unsigned>(input.face),input.aux,
            input.relative.x,input.relative.y,input.relative.z);
        player.region.cells[cell]=stone;
        check(!resolveOrientedPlacementActual(player,player.region,context,cell,trapdoor,7,&trapdoor,target),"stale occupied target rejected before predictor");
    }
    // If a legacy send throws after crossing its sender, the transmission is
    // uncertain. Reserve only that cell before entering the send boundary;
    // another target is not subject to a global retry wait.
    {
        reset(player);placementState().setPlacementMode(PlacementMode::Easy);
        Block torch{.name="minecraft:redstone_torch",.states={},.mNetworkId=71,.material=1};
        BlockPos const cell{0,1,0};player.region.cells[{0,0,0}]=stone;
        ProjectionTarget target{cell,{0,0,0},static_cast<uchar>(Facing::Name::Up),
            &torch,Vec3{0.5f,1.0f,0.5f}};
        fixtureThrowAfterUseSend=true;
        bool threw=false;
        try { (void)placeBlock(player,target,0,{1,0,64}); }
        catch (std::runtime_error const&) { threw=true; }
        check(threw && sent.size()==1,"fixture models send observed then uncertain exception");
        check(recentlyPlaced(cell,fixtureTime),"uncertain send locks only its own cell");
        check(!recentlyPlaced({1,1,0},fixtureTime),"uncertain send does not delay another target");
    }
    // The planner must ask the actual selected item's block type, not only the
    // projected ghost type. The fixture records which object received the
    // prediction call.
    {
        reset(player);
        Block itemSource{.name="minecraft:item_source",.states={},.mNetworkId=90};
        Block trapdoor{.name="minecraft:oak_trapdoor",
            .states={{"direction","2"},{"upside_down_bit","1"},{"open_bit","0"}},
            .mNetworkId=91};
        suppliedPrediction=&trapdoor;
        player.region.cells[{0,-1,0}]=stone;
        ProjectionTarget target;
        check(resolveOrientedPlacementActual(player,player.region,
                makePlacementContext({}, {}, 4),{0,0,0},trapdoor,0,&itemSource,target),
            "actual item-source prediction can satisfy a supplied matching result");
        check(lastPredictionSource==&itemSource&&target.itemSpecificPrediction,
            "planner uses the real item block type and records item-specific prediction");
    }
    check(detail::suppressRepeatedTrapdoorUse(true,false,false,true,"minecraft:oak_trapdoor"),
        "continued use on freshly assisted trapdoor is consumed");
    check(!detail::suppressRepeatedTrapdoorUse(true,true,false,true,"minecraft:oak_trapdoor")
        && !detail::suppressRepeatedTrapdoorUse(true,false,true,true,"minecraft:oak_trapdoor")
        && !detail::suppressRepeatedTrapdoorUse(true,false,false,false,"minecraft:oak_trapdoor")
        && !detail::suppressRepeatedTrapdoorUse(false,false,false,true,"minecraft:oak_trapdoor")
        && !detail::suppressRepeatedTrapdoorUse(true,false,false,true,"minecraft:chest"),
        "fresh presses, native dispatch, old blocks and unrelated interactions pass");
    // Ladder is wall-mounted, with facing pointing away from its support.
    for(int face=2;face<6;++face) {
        reset(player);
        Block ladder{.name="minecraft:ladder",.states={{"facing_direction",std::to_string(face)}},.mNetworkId=2};
        auto sf=oppositeFace(static_cast<uchar>(face));
        player.region.cells[neighborOf({},sf)]=stone;
        ProjectionTarget target;
        check(resolveOrientedPlacementActual(player,player.region,makePlacementContext({}, {}, 4),{},ladder,0,&ladder,target)
            && target.face==face && target.at==neighborOf({},sf) && !target.requireNativeRotationSync,
            "ladder requires the correct real wall face without yaw synchronization");
        player.region.cells.clear();player.region.cells[neighborOf({},static_cast<uchar>(face))]=stone;
        check(!resolveOrientedPlacementActual(player,player.region,makePlacementContext({}, {}, 4),{},ladder,0,&ladder,target),
            "ladder refuses wrong wall or air fallback");
    }
    reset(player);
    {
        Block trapdoor{.name="minecraft:oak_trapdoor",.states={{"direction","0"},{"upside_down_bit","0"},{"open_bit","0"}},.mNetworkId=2};
        suppliedPrediction=&trapdoor;ProjectionTarget target;
        check(!resolveOrientedPlacementActual(player,player.region,makePlacementContext({}, {}, 4),{},trapdoor,0,&trapdoor,target),
            "trapdoor refuses synthetic air support");
        Block interactive=trapdoor;interactive.interactive=true;
        player.region.cells[{-1,0,0}]=interactive;
        check(resolveOrientedPlacementActual(player,player.region,makePlacementContext({}, {}, 4),{},trapdoor,0,&trapdoor,target)
            && target.at==BlockPos{-1,0,0},"trapdoor can plan against interactive support");
        check(placeBlock(player,target,0,{1,0,64})==detail::PlacementDispatchResult::Queued
            && detail::rotatedQueueSneak && sent.empty() && nativeSent.empty(),
            "trapdoor against trapdoor uses protected queue rather than toggle");
        player.region.cells[{1,0,0}]=stone;
        check(resolveOrientedPlacementActual(player,player.region,makePlacementContext({}, {}, 4),{},trapdoor,0,&trapdoor,target)
            && target.at==BlockPos{1,0,0} && target.clickPos.y==0.25f,
            "trapdoor uses noninteractive support and exact lower hit");
    }
    reset(player);
    // Existing deterministic hopper/torch route intentionally bypasses the
    // predictor. Record that boundary rather than treating it as native success.
    for(auto facing:{"0","2","3","4","5"}) {
        reset(player);Block hopper{.name="minecraft:hopper",.states={{"facing_direction",facing}},.mNetworkId=2};
        auto sf=*deterministicSupportDirection(hopper);player.region.cells[neighborOf({0,0,0},sf)]=stone;
        ProjectionTarget target;
        check(resolveOrientedPlacementActual(player,player.region,makePlacementContext({}, {}, 4),{},hopper,0,&hopper,target),"deterministic hopper support route retained");
        check(predictionInputs.empty(),"hopper deterministic shortcut is explicitly not native-prediction evidence");
    }
    reset(player);
    // Same material in hotbar and backpack. Real snapshot insertion + lookup.
    player.inventory.items[2]={1,0,64};player.inventory.items[19]={1,0,64};
    auto found=findItemSlot(snapshotInventory(player),stone);
    std::printf("inventory duplicate material selected slot=%d\n",found.slot);
    check(found.slot==2,"range lookup preserves hotbar preference");
    projection::candidates={{0,0,0,&stone}};planOutcomes[0]=true;
    tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    check(sent.size()==1&&swaps==0,"range sends available hotbar item without a swap");

    // Regression: an actual vanilla sticky-piston stack may differ from the
    // block-derived combined item/aux key. Its canonical item name is unique;
    // a normal piston must never satisfy a sticky-piston projection.
    {
        reset(player);
        Block sticky{.name="minecraft:sticky_piston",
            .states={{"facing_direction","3"}},.mNetworkId=80,.material=2};
        Block ordinary{.name="minecraft:piston",
            .states={{"facing_direction","3"}},.mNetworkId=81,.material=3};
        Block observer{.name="minecraft:observer",
            .states={{"facing_direction","3"}},.mNetworkId=82,.material=4};
        player.inventory.items[1]={3,0,64};
        player.inventory.items[1].itemName="minecraft:piston";
        player.inventory.items[4]={999,9,64}; // deliberately different getIdAux
        player.inventory.items[4].itemName="minecraft:sticky_piston";
        check(findItemSlot(player,sticky).slot==4,
            "sticky piston fallback finds canonical item despite ID/aux mismatch");
        check(findItemSlot(snapshotInventory(player),sticky).slot==4,
            "range snapshot finds sticky piston despite ID/aux mismatch");
        check(findItemSlot(player,ordinary).slot==1,
            "vanilla piston remains distinct inventory material");
        Block stickyIdCollision=sticky;
        stickyIdCollision.material=3; // bogus block conversion aliases plain piston
        check(findItemSlot(player,stickyIdCollision).slot==4
            && findItemSlot(snapshotInventory(player),stickyIdCollision).slot==4,
            "a colliding block-derived piston ID cannot shadow the sticky item");
        check(findItemSlot(player,observer).slot<0,
            "observer does not inherit sticky-piston name fallback");
        player.selected=4;
        check(findItemSlot(player,sticky).slot==4
            && findItemSlot(snapshotInventory(player),sticky,{4,&player.inventory.items[4]}).slot==4,
            "selected sticky piston stays preferred despite ID/aux mismatch");
        placementState().setManualMode(true);
        check(findItemSlot(player,sticky).slot==4,
            "manual sticky piston uses same canonical fallback");
        reset(player);
        player.inventory.items[1]={3,0,64};
        player.inventory.items[1].itemName="minecraft:piston";
        check(findItemSlot(player,sticky).slot<0
            && findItemSlot(snapshotInventory(player),sticky).slot<0,
            "plain piston never satisfies missing sticky piston");
    }

    // Round 4: a compatible stack already in the hotbar must win over an exact
    // identity stack in the backpack. Manual placement is the production case
    // where exact and neutral identities can differ; choosing the backpack used
    // to force a server inventory exchange plus its retry floor.
    {
        reset(player);
        placementState().setManualMode(true);
        Block hopper{.name="minecraft:hopper",.states={{"facing_direction","1"}},
            .mNetworkId=90,.material=21};
        player.inventory.items[2]={21,0,64};        // hotbar neutral identity
        player.inventory.items[20]={21+1000,0,64};  // backpack exact identity
        block::fixtureManualPlacementAuxOffset=1000;
        check(findItemSlot(player,hopper).slot==2,
            "hotbar neutral stack wins over backpack exact stack");
        check(findItemSlot(snapshotInventory(player),hopper).slot==2,
            "range snapshot also prefers the compatible hotbar stack");
        player.inventory.items[2]={};
        check(findItemSlot(player,hopper).slot==20,
            "backpack exact stack remains available when the hotbar has no match");
        block::fixtureManualPlacementAuxOffset=0;
        reset(player);
    }

    // Round 4: a completed backpack swap whose incoming stack was already used
    // (so its count no longer matches the receipt) must not hold the 200 ms
    // retry floor. An unreflected swap must still be throttled.
    {
        reset(player);
        auto& state=placementState();
        player.inventory.items[19]={1,0,64};
        player.inventory.items[3]={2,0,5};
        state.setNextSwapAt(0);
        state.recordInventorySwap({19,3,1,64,2,5,fixtureTime,fixtureTime+200});
        check(!canSendAnotherInventorySwap(player,fixtureTime+10,false),
            "unreflected swap still respects the retry floor");
        player.inventory.items[19]={2,0,5};
        player.inventory.items[3]={1,0,63}; // one item placed since the echo
        check(canSendAnotherInventorySwap(player,fixtureTime+20,false),
            "completed swap with a used stack is observed without waiting");
        reset(player);
    }

    // A queued observer owns the currently selected inventory stack while
    // AuthInput completes its native facing warmup. No second plan/equipment
    // may run until the queue is consumed, canceled or expired.
    {
        reset(player);placementState().setEnabled(true);
        player.inventory.items[1]={1,0,64};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
        planOutcomes[0]=true;
        detail::fixtureRotationBusy=true;
        tickEasyPlaceImpl(player);
        check(planned==0 && fixtureSuppliesSelectCalls==0 && sent.empty()
            && detail::rotatedQueueCalls==0,
            "pending rotation blocks any speculative planning or slot changes");
        detail::fixtureRotationBusy=false;
        tickEasyPlaceImpl(player);
        check(planned>=1,
            "after rotation completion, normal placement planning can resume");
    }

    // Permanently impossible prefix exceeds 16 * (250/50) candidates.
    reset(player);Block oriented{.name="minecraft:piston",.states={},.mNetworkId=2};
    player.inventory.items[0]={1,0,64};
    for(int i=0;i<100;++i) projection::candidates.push_back({i,0,0,&oriented});
    planOutcomes[95]=true;
    for(int i=0;i<200&&sent.empty();++i) { fixtureTime=1000+50*i;tickRangePlaceImpl(player,makePlacementContext({}, {}, 4)); }
    auto highest=plannedCells.empty()?-1:*std::max_element(plannedCells.begin(),plannedCells.end());
    std::printf("range impossible-prefix highest planned=%d, send calls=%zu, plans=%d, last tick=%llu\n",highest,sent.size(),planned,static_cast<unsigned long long>(fixtureTime));
    check(sent.size()==1,"range eventually reaches valid tail beyond failed-plan cache cycle");

    // R13: costly direction+pitch probing must not starve ordinary blocks.
    reset(player);placementState().setRangeEnabled(true);
    player.inventory.items[0]={1,0,64};
    for(int i=0;i<40;++i) projection::candidates.push_back({i,0,0,&oriented});
    for(int i=40;i<46;++i) projection::candidates.push_back({i,0,0,&stone});
    planOutcomes[43]=true;
    tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    auto directionPlans=std::count_if(plannedCells.begin(),plannedCells.end(),
        [](int x) {return x<40;});
    auto cheapPlans=std::count_if(plannedCells.begin(),plannedCells.end(),
        [](int x) {return x>=40;});
    check(directionPlans<=4,
        "R13 limits high-cost rotation candidates to four per range tick");
    check(cheapPlans>=4 && sent.size()==1,
        "R13 ordinary full blocks continue despite impossible oriented prefix");
    check(sent.empty() || sent[0].pos.x==43,
        "R13 fast path reaches the requested full-block target");
    // A separate fast budget must not drag the complex resume point backwards.
    reset(player);player.inventory.items[0]={1,0,64};
    for(int i=0;i<100;++i) projection::candidates.push_back({i,0,0,&oriented});
    for(int i=100;i<170;++i) projection::candidates.push_back({i,0,0,&stone});
    planOutcomes[95]=true;bool budgetPreserved=true;
    for(int i=0;i<200&&sent.empty();++i) {
        auto prior=plannedCells.size();fixtureTime=1000+50*i;
        tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
        int complex=0,fast=0;
        for(auto p=prior;p<plannedCells.size();++p) { if(plannedCells[p]<100) ++complex;else ++fast; }
        budgetPreserved=budgetPreserved&&complex<=16&&fast<=64;
    }
    check(sent.size()==1,"mixed fast/complex plans eventually reach valid complex tail");
    check(budgetPreserved,"range retains 16 complex and 64 fast per tick budgets");
    // Empty/shrunk lists retire safely; the persistent cursor is modulo current size.
    projection::candidates.clear();tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    projection::candidates={{7,0,0,&stone}};planOutcomes[7]=true;fixtureTime+=50;
    tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    check(sent.size()==2,"range tolerates empty and shrunk candidate lists");

    // One native callback per logical press; repeated callbacks cannot requeue.
    reset(player);auto& state=placementState();state.setManualMode(true);
    check(state.beginManualPress(1000,state.manualInputEpoch()),"first manual press accepted");
    state.setManualPlaceRequested(false);
    check(!state.beginManualPress(1050,state.manualInputEpoch())&&!state.manualPlaceRequested(),"held callback stays single press");
    auto oldEpoch=state.manualInputEpoch();state.setRangeEnabled(true);
    check(!state.manualHeld()&&!state.manualPlaceRequested(),"range transition clears manual input");
    check(state.manualInputEpoch()!=oldEpoch,"range transition advances input epoch");
    check(!state.beginManualPress(1100,oldEpoch),"range transition rejects late native press");
    reset(player);state.setManualMode(true);check(state.beginManualPress(1000,state.manualInputEpoch()),"manual press before menu mode apply");
    auto mode=state.modes();mode.range=true;check(state.applyModes(mode),"fresh mode choice applied");
    check(!state.manualHeld()&&!state.manualPlaceRequested(),"atomic mode apply clears unchanged manual flag input");
    reset(player);state.setManualMode(true);check(state.beginManualPress(1000,state.manualInputEpoch()),"press before easy mode transition");
    oldEpoch=state.manualInputEpoch();state.setEnabled(true);
    check(!state.manualHeld()&&!state.manualPlaceRequested()&&state.manualInputEpoch()!=oldEpoch,"easy transition cancels old press publication");

    // GUI/pause prevents an old held action from resuming after input returns.
    reset(player);state.setManualMode(true);check(state.beginManualPress(1000,state.manualInputEpoch()),"press before input suspension");
    fixtureClient.inputEnabled=false;tickEasyPlaceImpl(player);
    check(!state.manualHeld()&&!state.manualPlaceRequested(),"game input suspension cancels queued and held manual action");
    reset(player);state.setManualMode(true);check(state.beginManualPress(1000,state.manualInputEpoch()),"press before LHolo GUI");
    fixtureGui=true;tickEasyPlaceImpl(player);
    check(!state.manualHeld()&&!state.manualPlaceRequested(),"LHolo GUI cancels manual action");

    // Quick tap survives release and sends once. Held repeats preserve policy.
    reset(player);state.setManualMode(true);player.inventory.items[0]={1,0,64};planOutcomes[0]=true;
    aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{0.5f,0.25f,0.5f}};
    check(state.beginManualPress(1000,state.manualInputEpoch()),"quick tap admitted");state.releaseManualPress();
    tickEasyPlaceImpl(player);fixtureTime=1050;tickEasyPlaceImpl(player);
    check(sent.size()==1&&!state.manualPlaceRequested(),"quick tap sends once after release");

    {
        reset(player);
        placementState().setPlacementMode(PlacementMode::Easy);
        player.eye={2.5f,67.5f,1.5f}; player.view={0,0,1};
        projection::columnBlocks[{2,67,4}]=&stone;
        projection::candidates={{2,67,4,&stone}};
        player.region.cells[{2,67,2}].name="minecraft:oak_fence";
        player.region.cells[{2,67,5}]=stone;
        auto pick=[&]{return findProjectionTargetActual(player,player.eye,player.view,5);};
        check(!pick(),"partial block stays opaque without native hit evidence");
        player.liveHit={HitResultType::Tile,false,false,{2,67,5},{2.5f,67.5f,5.f}};
        auto through=pick();
        check(through && through->cell==BlockPos{2,67,4},"native hit through fence gap");
        player.liveHit.mPos.x+=.2f;
        check(!pick(),"off-axis hit cannot bypass fence");
        player.liveHit.mPos.x=2.5f;
        player.region.cells[{2,67,2}]=stone;
        check(!pick(),"solid wall stays opaque");
    }
    // The production raycaster (not the test's aimedSequence double) must
    // translate a top Y-layer crosshair hit into bottom->top column cells.
    // A solid support wall is present one block behind the hidden projection.
    {
        reset(player);
        player.eye={2.5f,67.5f,1.5f};player.view={0,0,1};player.reach=5;
        for(int y=64;y<=67;++y) {
            projection::columnBlocks[{2,y,4}]=&stone;
            player.region.cells[{2,y,5}]=stone;
        }
        projection::candidates={{2,67,4,&stone}};
        for(int y=64;y<=67;++y) {
            auto target=findProjectionTargetActual(player,player.eye,player.view,5,4);
            check(target.has_value() && target->cell==BlockPos{2,y,4},
                "production ray picks same column bottom to top, even before server confirmation");
            if(target) markPlaced(target->cell,fixtureTime);
        }
        check(!findProjectionTargetActual(player,player.eye,player.view,5,4),
            "production ray does not resubmit four in-flight column cells");
        // ACK of the bottom two cells never changes the ordering of later cells.
        reset(player);
        player.eye={2.5f,67.5f,1.5f};player.view={0,0,1};player.reach=5;
        projection::candidates={{2,67,4,&stone}};
        for(int y=64;y<=67;++y) {
            projection::columnBlocks[{2,y,4}]=&stone;
            player.region.cells[{2,y,5}]=stone;
        }
        player.region.cells[{2,64,4}]=stone;
        player.region.cells[{2,65,4}]=stone;
        auto partial=findProjectionTargetActual(player,player.eye,player.view,5,4);
        check(partial.has_value() && partial->cell==BlockPos{2,66,4},
            "server-acknowledged bottom cells skip to the next higher cell");
        // Complete upper anchor (non-air) may still uncover unfinished lower cells.
        player.region.cells[{2,67,4}]=stone;
        partial=findProjectionTargetActual(player,player.eye,player.view,5,4);
        check(partial.has_value() && partial->cell==BlockPos{2,66,4},
            "placed upper block remains a valid column anchor");
        Block wrong{.name="minecraft:dirt",.states={},.mNetworkId=777};
        player.region.cells[{2,67,4}]=wrong;
        check(!findProjectionTargetActual(player,player.eye,player.view,5,4),
            "unrelated solid at upper position cannot unlock hidden-column placement");
        player.region.cells.erase({2,67,4});
        partial=findProjectionTargetActual(player,player.eye,player.view,5,1);
        check(partial.has_value() && partial->cell==BlockPos{2,67,4},
            "depth one preserves top-only placement");
        // No hidden-column lookup in wrong Y/X/Z or different XZ columns.
        projection::columnBlocks.clear();
        partial=findProjectionTargetActual(player,player.eye,player.view,5,4);
        check(partial.has_value() && partial->cell==BlockPos{2,67,4},
            "disabled hidden-cell lookup cannot escape visible top layer");
        projection::candidates.clear();
        check(!findProjectionTargetActual(player,player.eye,player.view,5,4),
            "unrelated wall cannot anchor an invisible column");
    }

    // Creative projection Pick Block: the production ray must resolve only the
    // first visible ghost under the ordinary crosshair. Pick mode must never
    // open the floor band, a hidden column, range candidates or a recent-cell
    // suppression. A real block/occluded cell/reach cap keeps vanilla behavior.
    {
        reset(player);
        player.eye={2.5f,67.5f,1.5f};player.view={0,0,1};player.reach=5;
        projection::candidates={{2,67,3,&stone}};
        auto pick=findProjectionTargetActual(player,player.eye,player.view,5,1,false,nullptr,true);
        check(pick.has_value() && pick->cell==BlockPos{2,67,3},
            "creative pick selects the visible projected ghost cell");
        check(pick && pick->face==static_cast<uchar>(Facing::Name::North),
            "creative pick uses the crosshair ray entry face");
        // A just-placed ghost remains pickable; placement's 500ms burst lock
        // belongs to placement, not to the contextual pick action.
        markPlaced(BlockPos{2,67,3},fixtureTime);
        pick=findProjectionTargetActual(player,player.eye,player.view,5,1,false,nullptr,true);
        check(pick.has_value() && pick->cell==BlockPos{2,67,3},
            "creative pick ignores the placement recent-cell lock");
        // A real block first is a vanilla middle-click target, not a ghost.
        projection::candidates.clear();
        player.region.cells[{2,67,3}]=stone;
        check(!findProjectionTargetActual(player,player.eye,player.view,5,1,false,nullptr,true),
            "creative pick rejects a real block under the crosshair");
        // A ghost behind a real block is occluded and must not be picked.
        projection::candidates={{2,67,4,&stone}};
        check(!findProjectionTargetActual(player,player.eye,player.view,5,1,false,nullptr,true),
            "creative pick rejects an occluded ghost behind a real block");
        // Ray reach caps the pick exactly like the game's pick range.
        player.region.cells.erase({2,67,3});
        player.reach=2;
        check(!findProjectionTargetActual(player,player.eye,player.view,2,1,false,nullptr,true),
            "creative pick rejects a ghost beyond the native pick range");
        player.reach=5;
        // Even when a caller supplies a column depth, pick mode returns the
        // aimed upper ghost instead of the lower hidden-column candidate.
        projection::columnBlocks[{2,66,3}]=&stone;
        projection::candidates={{2,67,3,&stone}};
        pick=findProjectionTargetActual(player,player.eye,player.view,5,4,false,nullptr,true);
        check(pick.has_value() && pick->cell==BlockPos{2,67,3},
            "creative pick never expands to a hidden column");
        // The first ghost wins; a second projected cell ahead is not scanned.
        projection::candidates={{2,67,3,&stone},{2,67,4,&stone}};
        pick=findProjectionTargetActual(player,player.eye,player.view,5,4,true,nullptr,true);
        check(pick.has_value() && pick->cell==BlockPos{2,67,3},
            "creative pick never opens the floor band");
    }

    // Exercise the production far ray and the production tick together.
    for (int cap : {1,2}) {
        reset(player);
        state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(cap);
        useActualRay=fixtureFarRay=fixtureRealSupportForNative=true;
        player.eye={.5f,.5f,.5f}; player.view={1,0,0}; player.reach=6;
        Block absent=stone; absent.material=8; absent.mNetworkId=8;
        projection::candidates={{1,0,0,&stone},{2,0,0,&stone},{3,0,0,&stone},
            {4,0,0,&absent},{6,0,0,&stone},{4,0,1,&stone}};
        player.region.cells[{5,0,0}]=stone;
        player.inventory.items[0]={1,0,4};
        planOutcomes[1]=planOutcomes[2]=planOutcomes[4]=planOutcomes[6]=true;
        tickEasyPlaceImpl(player);
        check(plannedCells==(cap==1 ? std::vector<int>{3,2} : std::vector<int>{3,2,1})
            && nativeSent.size()==static_cast<std::size_t>(cap) && nativeSent.front().pos.x==2,
            "missing far material and rejected plan cost no sends, stay on ray before occluder");
    }
    {
        reset(player);
        player.eye={.5f,2.5f,.5f}; player.view={0,-.8f,.6f};
        auto cast=[&](int depth,bool floor,std::vector<BlockPos> const& skip) {
            return findProjectionTargetActual(player,player.eye,player.view,6,depth,floor,&skip,false,true);
        };
        projection::candidates={{0,0,1,&stone},{1,0,1,&stone},{0,0,2,&stone}};
        player.region.cells[{0,0,1}]=stone;
        auto floor=cast(1,true,{});
        check(floor && floor->floorBand && floor->cell==BlockPos{0,0,2}
            && !cast(1,false,{}), "only an enabled top-face floor strip opens forward");
        player.region.cells[{0,1,2}]=stone;
        check(!cast(1,true,{}),"blocked strip cannot place behind occlusion");
        player.region.cells.clear();
        player.region.cells[{0,0,1}]=stone;
        projection::candidates.erase(projection::candidates.begin()+1);
        check(!cast(1,true,{}),"one-axis row cannot open a floor band");
        reset(player);
        player.eye={.5f,3.5f,.5f}; player.view={0,0,1};
        projection::candidates={{0,3,3,&stone}};
        for(int y=0;y<=3;++y) projection::columnBlocks[{0,y,3}]=&stone;
        auto direct=cast(4,true,{});
        auto lower=cast(4,true,{{0,3,3}});
        auto next=cast(4,true,{{0,3,3},{0,0,3}});
        check(direct && direct->cell==BlockPos{0,3,3} && lower && lower->cell==BlockPos{0,0,3}
            && next && next->cell==BlockPos{0,1,3} && !cast(1,true,{{0,3,3}}),
            "direct ray first, then enabled anchored column bottom-up with exclusions");
        player.region.cells[{0,3,3}]=stone;
        check(cast(4,true,{}).has_value(),"matching completed upper anchor opens a visible column");
        player.region.cells[{0,3,3}].mNetworkId=10;
        check(!cast(4,true,{}),"unrelated solid cannot open a hidden layer");
        player.region.cells[{0,3,3}]=stone;
        for(int y=0;y<=3;++y) player.region.cells[{0,y,2}]=stone;
        check(!cast(4,true,{}),"occluded column anchor is unavailable");
    }
    for (int fault=0;fault<4;++fault) {
        reset(player);
        state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);
        useActualRay=fixtureFarRay=fixtureRealSupportForNative=true;
        player.eye={.5f,.5f,.5f};player.view={1,0,0};player.reach=6;
        player.inventory.items[1]={1,0,4};
        projection::candidates={{1,0,0,&stone},{3,0,0,&stone}};
        planOutcomes[1]=planOutcomes[3]=true;
        if (fault==0) state.suppressAutoPlacement(packBlockPos({3,0,0}),2000);
        if (fault==1) fixtureAfterEquipment=[&]{player.region.cells[{2,0,0}]=stone;};
        if (fault==2) fixtureAfterEquipment=[&]{player.view={0,0,1};};
        if (fault==3) { nativeBuildEmitsPacket=true; nativeBuildSucceeds=false; }
        tickEasyPlaceImpl(player);
        check(sent.empty() && planned==(fault==0?0:1)
            && (fault==3 ? nativeSent.size()==1 && recentlyPlaced({3,0,0},fixtureTime)
                         : nativeSent.empty()),
            "suppression, changed occlusion/view and uncertain native send forbid nearer retry");
    }
    // Exact production far-ray body: nearest solid is an occluder, and a
    // successful local placement advances the target toward the eye.
    {
        reset(player);
        player.eye={2.5f,67.5f,0.5f};player.view={0,0,1};player.reach=6;
        for(int z=1;z<=5;++z) projection::candidates.push_back({2,67,z,&stone});
        player.region.cells[{2,67,5}]=stone;
        for(int z=4;z>=1;--z) {
            auto target=findProjectionTargetActual(player,player.eye,player.view,6,4,true,nullptr,false,true);
            check(target && target->cell==BlockPos{2,67,z},"far ray advances toward eye after local apply");
            if(target) player.region.cells[target->cell]=stone;
        }
        check(!findProjectionTargetActual(player,player.eye,player.view,6,4,true,nullptr,false,true),
            "far ray cannot select through the nearest placed block");
        reset(player);
        player.eye={2.5f,67.5f,0.5f};player.view={0,0,1};player.reach=6;
        projection::candidates={{2,67,1,&stone},{2,67,4,&stone}};
        player.region.cells[{2,67,2}]=stone;
        auto target=findProjectionTargetActual(player,player.eye,player.view,6,4,true,nullptr,false,true);
        check(target && target->cell==BlockPos{2,67,1},"far ray stops at unrelated real block");
        auto pick=findProjectionTargetActual(player,player.eye,player.view,6,4,true,nullptr,true,true);
        check(pick && pick->cell==BlockPos{2,67,1},"pick remains nearest even with far flag");
    }

    // Trial scheduler: the actual DDA ray and actual tick loop run together.
    // The boundary double locally applies each native placement; no BDS ACK.
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);state.setEasyPlaceColumnDepth(4);
        useActualRay=true;fixtureFarRay=true;fixtureRealSupportForNative=true;
        nativeBuildAppliesLocally=true;nativeBuildEmitsPacket=true;
        nativeBuildPlacedBlock=&stone;
        player.inventory.items[0]={1,0,4};
        player.eye={2.5f,67.5f,0.5f};player.view={0,0,1};player.reach=6;
        for(int z=1;z<=4;++z) projection::candidates.push_back({2,67,z,&stone});
        player.region.cells[{2,67,5}]=stone;
        planOutcomes[2]=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==4 && sent.empty(),"far ray tick dispatches four native placements");
        if(nativeSent.size()==4) {
            bool correct=true;
            for(int i=0;i<4;++i)
                correct=correct && nativeSent[i].pos==BlockPos{2,67,5-i}
                    && nativeSent[i].time==1000 && nativeSent[i].face==2;
            check(correct,"far ray native support progresses 5,4,3,2 in one tick");
        }
        for(int z=1;z<=4;++z)
            check(player.region.getBlock({2,67,z}).mNetworkId==stone.mNetworkId,
                "far ray locally applied target matches stone");
        reset(player);
    }

    // EasyMulti runs only during a physical RMB hold. Release prevents new
    // planning/placement, and the next distinct hold rearms the route.
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);state.setEasyPlaceColumnDepth(4);
        useActualRay=true;fixtureFarRay=true;fixtureRealSupportForNative=true;
        nativeBuildAppliesLocally=true;nativeBuildEmitsPacket=true;
        nativeBuildPlacedBlock=&stone;
        player.inventory.items[0]={1,0,4};
        player.eye={2.5f,67.5f,0.5f};player.view={0,0,1};player.reach=6;
        for(int z=1;z<=4;++z) projection::candidates.push_back({2,67,z,&stone});
        player.region.cells[{2,67,5}]=stone;
        planOutcomes[2]=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==4 && sent.empty() && planned>0,
            "held physical RMB runs EasyMulti planning and placement");

        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);state.setEasyPlaceColumnDepth(4);
        useActualRay=true;fixtureFarRay=true;fixtureRealSupportForNative=true;
        nativeBuildAppliesLocally=true;nativeBuildEmitsPacket=true;
        nativeBuildPlacedBlock=&stone;
        player.inventory.items[0]={1,0,4};
        player.eye={2.5f,67.5f,0.5f};player.view={0,0,1};player.reach=6;
        for(int z=1;z<=4;++z) projection::candidates.push_back({2,67,z,&stone});
        player.region.cells[{2,67,5}]=stone;
        planOutcomes[2]=true;
        fixtureRightButtonDown=false;
        tickEasyPlaceImpl(player);
        check(nativeSent.empty() && sent.empty() && planned==0,
            "released physical RMB prevents EasyMulti planning or placement");
        fixtureRightButtonDown=true;fixtureTime=1050;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==4 && sent.empty(),
            "the next physical RMB hold rearms EasyMulti");

        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        fixtureRealSupportForNative=true;player.inventory.items[0]={1,0,64};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.5f,1.f}};
        planOutcomes[0]=true;
        fixtureRightButtonDown=false;
        auto const releasedDispatch=placeBlock(player,*aimed,0,player.inventory.items[0]);
        check(releasedDispatch==detail::PlacementDispatchResult::Rejected
            && nativeSent.empty() && sent.empty(),
            "final dispatch rechecks RMB instead of sending after release");

        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        fixtureRealSupportForNative=true;player.inventory.items[0]={1,0,64};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.5f,1.f}};
        planOutcomes[0]=true;
        state.noteEasyMultiExternalRequest(true);
        tickEasyPlaceImpl(player);
        check(nativeSent.empty() && sent.empty() && planned==0,
            "an admitted Flexible request owns the rest of the RMB hold");
        fixtureRightButtonDown=false;
        tickEasyPlaceImpl(player);
        fixtureRightButtonDown=true;detail::fixtureExternalRotationBusy=true;fixtureTime=1075;
        tickEasyPlaceImpl(player);
        check(nativeSent.empty() && sent.empty() && planned==0,
            "a pending Flexible quick tap blocks legacy resume and planning after latch release");
        detail::fixtureExternalRotationBusy=false;fixtureTime=1100;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1 && sent.empty(),
            "RMB release clears the Flexible hold arbitration");
        reset(player);
    }

    // Creative may repeatedly use the same nonempty item; survival may not.
    for(bool creative : {false,true}) {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);state.setEasyPlaceColumnDepth(4);
        player.gameType=creative?GameType::Creative:GameType::Survival;
        useActualRay=true;fixtureFarRay=true;fixtureRealSupportForNative=true;
        nativeBuildAppliesLocally=true;nativeBuildEmitsPacket=true;
        nativeBuildPlacedBlock=&stone;
        player.inventory.items[0]={1,0,1};
        player.eye={2.5f,67.5f,0.5f};player.view={0,0,1};player.reach=6;
        for(int z=1;z<=4;++z) projection::candidates.push_back({2,67,z,&stone});
        player.region.cells[{2,67,5}]=stone;
        planOutcomes[2]=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==(creative?4u:1u) && sent.empty(),
            "far ray single-item count respects creative vs survival");
        check(player.inventory.items[0].count==1,"burst does not synthesize inventory count");
    }
    // Alternating two single-item hotbar stacks reproduces the reported 2/tick cap.
    // The old geometry fixture here isolates the count policy from ray selection.
    for(bool creative : {false,true}) {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);state.setEasyPlaceColumnDepth(4);
        player.gameType=creative?GameType::Creative:GameType::Survival;
        fixtureRealSupportForNative=true;useActualRay=true;
        Block alternate{.name="minecraft:polished_blackstone_bricks",
            .states={},.mNetworkId=22,.material=2};
        player.inventory.items[0]={1,0,1};player.inventory.items[1]={2,0,1};
        player.eye={2.5f,67.5f,1.5f};player.view={0,0,1};player.reach=5;
        for(int y=64;y<=67;++y) {
            projection::columnBlocks[{2,y,4}]=(y%2==0?&stone:&alternate);
            player.region.cells[{2,y,5}]=stone;
        }
        projection::candidates={{2,67,4,&alternate}};
        planOutcomes[2]=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==(creative?4u:2u) && sent.empty(),
            "alternating single-item stacks: creative four, survival two");
    }
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);fixtureRealSupportForNative=true;
        player.gameType=GameType::Creative;player.inventory.items[0]={1,0,1};
        for(int x=0;x<4;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
                {static_cast<float>(x)+.5f,.25f,.5f}});
        }
        fixtureAfterNativeBuild=[&]{player.gameType=GameType::Survival;};
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1,"creative to survival mode change aborts burst");
    }
    reset(player);

    // End-to-end offline scheduler: production ray returns lower Y each time,
    // producer marks it in-flight, and all four use transactions retain X/Z.
    // Server acceptance is still a separate live BDS measurement.
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceColumnDepth(4);state.setEasyPlaceMaxPerTick(4);useActualRay=true;
        player.inventory.items[0]={1,0,4};
        player.eye={2.5f,67.5f,1.5f};player.view={0,0,1};player.reach=5;
        projection::candidates={{2,67,4,&stone}};
        for(int y=64;y<=67;++y) {
            projection::columnBlocks[{2,y,4}]=&stone;
            player.region.cells[{2,y,5}]=stone;
        }
        planOutcomes[2]=true;
        fixtureRealSupportForNative=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==4 && sent.empty(),
            "source ray + native build submit exactly four real-game actions");
        if(nativeSent.size()==4) {
            bool correct=true;
            for(int i=0;i<4;++i)
                correct=correct && nativeSent[i].pos==BlockPos{2,64+i,5}
                    && nativeSent[i].time==1000 && !nativeSent[i].isSimTick;
            check(correct,"native build preserves bottom-to-top Y64..Y67 in one tick");
        }
    }

    // Experimental opaque full blocks delegate to the REAL client GameMode
    // rather than handwritten inventory transactions. This tests actual
    // source scheduling and stubbed virtual dispatch, not a real BDS ACK.
    reset(player);
    state.setPlacementMode(PlacementMode::EasyMulti);
    state.setEasyPlaceMaxPerTick(4);
    player.inventory.items[0]={1,0,4};
    fixtureRealSupportForNative=true;
    for (int x=0; x<4; ++x) {
        planOutcomes[x]=true;
        aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
            {static_cast<float>(x)+.5f,.25f,.5f}});
    }
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==4 && sent.empty() && sentActions.empty(),
        "four distinct opaque cells dispatch through native GameMode");
    if(nativeSent.size()==4) {
        bool distinct=true,sameTick=true;
        for(int i=0;i<4;++i) {
            distinct=distinct && nativeSent[i].pos==BlockPos{i,0,1}
                && nativeSent[i].hand==HandSlot::Mainhand && nativeSent[i].face==2;
            sameTick=sameTick && nativeSent[i].time==1000
                && !nativeSent[i].isSimTick;
        }
        check(distinct,"native call preserves position/face/hand for every cell");
        check(sameTick,"four native build attempts occur in one game tick");
    }
    check(player.viewReads==7,
        "each native burst attempt re-reads view and later sends recheck before dispatch");
    fixtureTime=1050;
    aimedSequenceIndex=0;
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==4,"native placement duplicate lock survives next tick");
    fixtureTime=1150;tickEasyPlaceImpl(player);
    check(sentActions.empty(),"native placement emits no synthetic BDS stop actions");
    // A fresh ray is mandatory: changing view during the first native action
    // must stop rather than replay the originally captured direction.
    for (int cap : {1,2,4}) {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(cap);fixtureRealSupportForNative=true;
        player.inventory.items[0]={1,0,4};
        for(int x=0;x<4;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
                {static_cast<float>(x)+.5f,.25f,.5f}});
        }
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==static_cast<std::size_t>(cap)
            && player.viewReads==2*cap-1,
            "explicit EasyMulti count bounds independently re-rayed actions");
    }
    reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
    state.setEasyPlaceMaxPerTick(4);fixtureRealSupportForNative=true;
    player.inventory.items[0]={1,0,4};
    for(int x=0;x<4;++x) {
        planOutcomes[x]=true;
        aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
            {static_cast<float>(x)+.5f,.25f,.5f}});
    }
    fixtureAfterNativeBuild=[&]{player.view={0,0,0};};
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==1 && player.viewReads==2,
        "invalid fresh ray halts burst after first local submission");
    reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
    state.setEasyPlaceMaxPerTick(2);fixtureRealSupportForNative=true;
    player.inventory.items[0]={1,0,2};
    for(int x=0;x<2;++x) {
        planOutcomes[x]=true;
        aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
            {static_cast<float>(x)+.5f,.25f,.5f}});
    }
    fixtureAfterNativeBuild=[&]{player.view={0,0,1};};
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==2 && fixtureRayDirections.size()==2
        && fixtureRayDirections[0].x==1 && fixtureRayDirections[1].z==1,
        "changed nonzero view is passed to a fresh target query");
    for (int change=0;change<3;++change) {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);fixtureRealSupportForNative=true;
        player.inventory.items[0]={1,0,4};
        for(int x=0;x<4;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
                {static_cast<float>(x)+.5f,.25f,.5f}});
        }
        fixtureAfterNativeBuild=[&,change]{
            if (change==0) fixtureClient.inputEnabled=false;
            if (change==1) state.resetWorldSession();
            if (change==2) state.setPlacementMode(PlacementMode::Easy);
        };
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1,
            "input loss, world reset or mode change halts native burst");
    }

    reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
    state.setEasyPlaceMaxPerTick(2);fixtureRealSupportForNative=true;
    fixtureDependentSupport=true;player.inventory.items[0]={1,0,2};
    for(int x=0;x<2;++x) {
        planOutcomes[x]=true;
        aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
            {static_cast<float>(x)+.5f,.25f,.5f}});
    }
    nativeBuildAppliesLocally=true;nativeBuildPlacedBlock=&stone;
    nativeBuildEmitsPacket=true;
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==2 && nativeSent[1].pos==BlockPos{0,0,0},
        "native success and exact local block permit dependent support in one tick (not BDS ACK)");
    // The planner may invent a support in this fixture, but a native result
    // without a real local update cannot prove a subsequent chain action.
    reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
    state.setEasyPlaceMaxPerTick(2);fixtureRealSupportForNative=true;
    fixtureDependentSupport=true;player.inventory.items[0]={1,0,2};
    for(int x=0;x<2;++x) {
        planOutcomes[x]=true;
        aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
            {static_cast<float>(x)+.5f,.25f,.5f}});
    }
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==1,
        "fixture-invented support without native local update cannot advance burst");
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(2);fixtureRealSupportForNative=true;
        fixtureDependentSupport=true;player.inventory.items[0]={1,0,2};
        Block wrong{.name="minecraft:dirt",.states={},.mNetworkId=87,.material=2};
        nativeBuildAppliesLocally=true;nativeBuildPlacedBlock=&wrong;
        for(int x=0;x<2;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
                {static_cast<float>(x)+.5f,.25f,.5f}});
        }
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1,"wrong local native block is not dependent support proof");
    }
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(2);fixtureRealSupportForNative=true;
        fixtureDependentSupport=true;player.inventory.items[0]={1,0,2};
        nativeBuildSucceeds=false;nativeBuildAppliesLocally=true;nativeBuildPlacedBlock=&stone;
        for(int x=0;x<2;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
                {static_cast<float>(x)+.5f,.25f,.5f}});
        }
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1,"false native result cannot prove dependent support despite local update");
    }
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(2);fixtureRealSupportForNative=true;
        fixtureDependentSupport=true;player.inventory.items[0]={1,0,2};
        nativeBuildAppliesLocally=true;nativeBuildPlacedBlock=&stone;
        for(int x=0;x<2;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
                {static_cast<float>(x)+.5f,.25f,.5f}});
        }
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1,"unobserved native packet cannot prove dependent support");
    }
    for(int cap : {2,4}) {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(cap);fixtureRealSupportForNative=true;
        fixtureDependentSupport=true;player.inventory.items[0]={1,0,cap};
        player.eye={4.5f,0.5f,0.5f};player.view={-1,0,0};player.reach=8;
        nativeBuildAppliesLocally=true;nativeBuildPlacedBlock=&stone;
        nativeBuildEmitsPacket=true;
        for(int x=0;x<cap;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
                {static_cast<float>(x)+.5f,.25f,.5f}});
        }
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==static_cast<std::size_t>(cap),
            "two/four successive native local blocks may support bounded chain");
    }
    // No invented inventory mutation; prevent oversubscribing the hotbar.
    reset(player);
    state.setPlacementMode(PlacementMode::EasyMulti);
    state.setEasyPlaceMaxPerTick(4);fixtureRealSupportForNative=true;
    player.inventory.items[0]={1,0,1};
    for(int x=0;x<4;++x) {
        planOutcomes[x]=true;
        aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
            {static_cast<float>(x)+.5f,.25f,.5f}});
    }
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==1,"one remaining item allows one native placement");

    // A failed native virtual call NEVER falls through to the manual legacy
    // packet (otherwise failed attempts could double-place).
    reset(player);
    state.setPlacementMode(PlacementMode::EasyMulti);
    state.setEasyPlaceMaxPerTick(4);fixtureRealSupportForNative=true;
    player.inventory.items[0]={1,0,5};
    aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    planOutcomes[0]=true;nativeBuildSucceeds=false;
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==1 && sent.empty() && sentActions.empty(),
        "failed native build does not send synthetic packet");
    fixtureTime=1050;tickEasyPlaceImpl(player);
    check(nativeSent.size()==2,"false native result does not permanently lock the cell");

    reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
    state.setEasyPlaceMaxPerTick(4);fixtureRealSupportForNative=true;
    player.inventory.items[0]={1,0,4};
    for(int x=0;x<2;++x) {
        planOutcomes[x]=true;
        aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
            {static_cast<float>(x)+.5f,.25f,.5f}});
    }
    nativeBuildSucceeds=false;nativeBuildEmitsPacket=true;
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==1 && sent.empty()
        && state.recentPlacementActive(packBlockPos({0,0,0}),fixtureTime),
        "uncertain native send halts EasyMulti and reserves only its cell");
    fixtureTime=1050;aimedSequenceIndex=0;tickEasyPlaceImpl(player);
    check(nativeSent.size()==1,
        "uncertain native submission cannot replay same cell next tick");

    // Missing GameMode is fail-closed; neither dereference nor fallback.
    reset(player);
    state.setPlacementMode(PlacementMode::EasyMulti);
    state.setEasyPlaceMaxPerTick(4);fixtureRealSupportForNative=true;
    player.inventory.items[0]={1,0,5};
    aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    planOutcomes[0]=true;
    player.mGameMode.value.reset();
    tickEasyPlaceImpl(player);
    check(nativeSent.empty() && sent.empty(),"missing GameMode is fail-closed");

    // Floating opaque placement cannot use GameMode::buildBlock against an air
    // support; the explicit-use route remains the deterministic choice.
    reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
    state.setEasyPlaceMaxPerTick(4);
    player.inventory.items[0]={1,0,5};
    aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    planOutcomes[0]=true;
    tickEasyPlaceImpl(player);
    check(nativeSent.empty() && sent.size()==1,
        "floating ordinary block uses the explicit-use route");

    // 2026-11-13 LIVE BUG: Player::setSelectedSlot can be ineffective on
    // the client, while Player::getSelectedItemSlot reads the supplies field.
    // Verify the REAL production helper bypasses the faulty setter and changes
    // the exact field GameMode::buildBlock uses, even in the same tick.
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);
        fixtureLegacySlotSetterNoop=true;
        fixtureRealSupportForNative=true;
        player.inventory.items[1]={1,0,4};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
        planOutcomes[0]=true;
        tickEasyPlaceImpl(player);
        check(player.selected==1 && fixtureSuppliesSelectCalls==1,
            "real supplies selectSlot fixes broken Player setter");
        check(nativeSent.size()==1 && sent.empty(),
            "real supplies selection permits same-tick native build");
        check(fixtureWireOrder==
            std::vector<std::pair<std::string,int>>({{"equip",1},{"build",1}}),
            "real selection precedes equipment then native build");
    }

    // A nonnative/floating target must still send a real equipment change
    // and then attempt legacy placement on the following tick. Previously
    // the automatic mode changed the slot locally but returned with no
    // equipment packet; BDS could keep the old (stone) item indefinitely.
    {
        reset(player);
        state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);
        player.inventory.items[1]={1,0,4};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
        planOutcomes[0]=true;
        tickEasyPlaceImpl(player);
        check(sent.empty() && nativeSent.empty()
            && fixtureWireOrder==std::vector<std::pair<std::string,int>>(
                 {{"equip",1}}),
            "nonnative automatic slot change sends equipment before deferring");
        fixtureTime=1050;
        tickEasyPlaceImpl(player);
        check(sent.size()==1 && nativeSent.empty() && player.selected==1,
            "nonnative deferred cell is sent with correct selected item next tick");
    }

    // Default 1/tick retains historical legacy transaction behaviour.
    reset(player);
    state.setEnabled(true);state.setEasyPlaceMaxPerTick(1);
    player.inventory.items[0]={1,0,64};
    for(int x=0;x<4;++x) {
        planOutcomes[x]=true;
        aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
            {static_cast<float>(x)+.5f,.25f,.5f}});
    }
    tickEasyPlaceImpl(player);
    check(sent.size()==1 && nativeSent.empty(),
        "default one/tick retains server ItemUse transaction");

    // Fast mixed-material wall: four DIFFERENT hotbar selections must
    // submit in the SAME client tick, each equipment message immediately
    // before its corresponding native GameMode::buildBlock call.
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);
        state.setEasyPlaceColumnDepth(4);
        fixtureRealSupportForNative=true;useActualRay=true;
        Block blackstone{.name="minecraft:polished_blackstone_bricks",
            .states={},.mNetworkId=22,.material=2};
        Block deepslate{.name="minecraft:cobbled_deepslate",
            .states={},.mNetworkId=23,.material=3};
        player.inventory.items[0]={1,0,2};
        player.inventory.items[1]={2,0,1};
        player.inventory.items[2]={3,0,1};
        player.eye={2.5f,67.5f,1.5f};
        player.view={0,0,1};player.reach=5;
        for (int y=64;y<=67;++y) {
            Block const* b=(y==65?&blackstone:(y==67?&deepslate:&stone));
            projection::columnBlocks[{2,y,4}]=b;
            player.region.cells[{2,y,5}]=stone;
        }
        projection::candidates={{2,67,4,&deepslate}};
        planOutcomes[2]=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==4 && sent.empty(),
            "mixed wall sends four native builds in one client tick");
        if(nativeSent.size()==4) {
            bool correct=true;
            for(int i=0;i<4;++i)
                correct &= nativeSent[i].pos==BlockPos{2,64+i,5}
                    && nativeSent[i].time==1000;
            check(correct,"mixed wall native targets stay bottom-up in same tick");
        }
        auto const expected=std::vector<std::pair<std::string,int>>{
            {"build",0},{"equip",1},{"build",1},
            {"equip",0},{"build",0},{"equip",2},{"build",2}};
        check(fixtureWireOrder==expected,
            "wire order alternates equipment and native placement per material");
        check(player.selected==2 && player.setSlotCalls==3,
            "hotbar changes are bounded and match final selected material");
    }

    // Another owner can appear inside native dispatch or equipment delivery.
    // The burst must not send a second build after that ownership change.
    for (int owner=0;owner<4;++owner) {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(2);fixtureRealSupportForNative=true;
        Block alternate{.name="minecraft:polished_blackstone_bricks",
            .states={},.mNetworkId=22,.material=2};
        player.inventory.items[0]={1,0,4};player.inventory.items[1]={2,0,4};
        for (int x=0;x<2;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,
                x==0?&stone:&alternate,{static_cast<float>(x)+.5f,.25f,.5f}});
        }
        auto registerOwner=[&,owner]{
            if (owner%2==0) detail::fixtureRotationBusy=true;
            else detail::fixtureQueuedNativeBuild().emplace();
        };
        if (owner<2) fixtureAfterNativeBuild=registerOwner;
        else fixtureAfterEquipment=registerOwner;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1,
            "reentrant native or rotation owner blocks a second burst build");
    }

    // Equipment delivery is a reentrant boundary even AFTER the fresh ray.
    // If the second material's equipment callback retires the session, no
    // second native build may follow that announcement.
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);fixtureRealSupportForNative=true;
        Block alternate{.name="minecraft:polished_blackstone_bricks",
            .states={},.mNetworkId=22,.material=2};
        player.inventory.items[0]={1,0,4};player.inventory.items[1]={2,0,4};
        for(int x=0;x<2;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,
                x==0?&stone:&alternate,{static_cast<float>(x)+.5f,.25f,.5f}});
        }
        fixtureAfterEquipment=[&]{state.resetWorldSession();};
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1 && fixtureWireOrder==
            std::vector<std::pair<std::string,int>>({{"build",0},{"equip",1}}),
            "world reset in second equipment callback prevents stale native build");
    }

    // The equipment callback can alter aim without changing session or stack.
    // An already planned second target must not be sent under that stale ray.
    for (int change=0;change<4;++change) {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(2);fixtureRealSupportForNative=true;
        Block alternate{.name="minecraft:polished_blackstone_bricks",
            .states={},.mNetworkId=22,.material=2};
        player.inventory.items[0]={1,0,4};player.inventory.items[1]={2,0,4};
        for(int x=0;x<2;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,
                x==0?&stone:&alternate,{static_cast<float>(x)+.5f,.25f,.5f}});
        }
        fixtureAfterEquipment=[&,change]{
            if (change==0) player.view={0,0,1};
            if (change==1) player.eye.x+=1;
            if (change==2) player.reach-=1;
            if (change==3) player.view.z=1e-7f; // even a tiny turn may cross a voxel edge
        };
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1,
            "equipment callback changing view (even slightly), eye or range stops stale second build");
    }

    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(2);fixtureRealSupportForNative=true;
        Block alternate{.name="minecraft:polished_blackstone_bricks",
            .states={},.mNetworkId=22,.material=2};
        player.inventory.items[0]={1,0,4};player.inventory.items[1]={2,0,4};
        for(int x=0;x<2;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,
                x==0?&stone:&alternate,{static_cast<float>(x)+.5f,.25f,.5f}});
        }
        fixtureAfterEquipment=[&]{player.inventory.items[1]={1,0,4};};
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1,
            "equipment callback replacing second material stops stale burst");
    }

    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(2);fixtureRealSupportForNative=true;
        Block alternate{.name="minecraft:polished_blackstone_bricks",
            .states={},.mNetworkId=22,.material=2};
        player.inventory.items[0]={1,0,4};player.inventory.items[1]={2,0,4};
        for(int x=0;x<2;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,
                x==0?&stone:&alternate,{static_cast<float>(x)+.5f,.25f,.5f}});
        }
        fixtureAfterEquipment=[&]{player.inventory.items[1].count=0;};
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1,
            "equipment callback consuming second stack stops stale burst");
    }

    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(2);fixtureRealSupportForNative=true;
        Block alternate{.name="minecraft:polished_blackstone_bricks",
            .states={},.mNetworkId=22,.material=2};
        player.inventory.items[0]={1,0,4};player.inventory.items[1]={2,0,4};
        for(int x=0;x<2;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,
                x==0?&stone:&alternate,{static_cast<float>(x)+.5f,.25f,.5f}});
        }
        fixtureAfterEquipment=[&]{projection::candidates={{1,0,0,&stone,true}};};
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1,
            "changed projection material after equipment halts second native build");
    }

    // Observer regression: the native predictor sees the actual held item.
    // The observer is present in slot 1 but stone is selected in slot 0.
    // Simulate the held-item-sensitive native boundary; never equate this
    // fixture with proof of server placement in a real Minecraft world.
    for (bool manual : {false, true}) {
        reset(player);
        if (manual) state.setManualMode(true); else state.setEnabled(true);
        Block observer{.name="minecraft:observer",
            .states={{"facing_direction","3"},{"powered_bit","0"}},
            .mNetworkId=24,.material=2};
        player.inventory.items[0]={1,0,64};
        player.inventory.items[1]={2,0,64};
        player.region.cells[{0,-1,0}]=stone;
        aimed=ProjectionTarget{{0,0,0},{0,-1,0},1,&observer,{.5f,0.f,.5f}};
        orientationProbe=true;
        fixtureObserverNeedsSelectedItem=true;
        useActualPlanner=true;
        if (manual) check(state.beginManualPress(fixtureTime,state.manualInputEpoch()),
            "manual observer starts with nonselected material");
        tickEasyPlaceImpl(player);
        check(player.selected==1 && fixtureSuppliesSelectCalls==1,
            "observer prediction selects real inventory slot before native predictor");
        check(fixtureWireOrder==std::vector<std::pair<std::string,int>>({{"equip",1}})
            && detail::rotatedQueueCalls==0,
            "observer initial selection sends equipment and defers rotated use");
        fixtureTime=1050;
        tickEasyPlaceImpl(player);
        check(detail::rotatedQueueCalls==1 && detail::rotatedQueueStrict,
            "observer rotated placement queues on next tick after equipment sync");
    }
    {
        reset(player);state.setEnabled(true);
        Block impossible{.name="minecraft:observer",
            .states={{"facing_direction","99"}},.mNetworkId=25,.material=2};
        player.inventory.items[0]={1,0,64};
        player.inventory.items[1]={2,0,64};
        player.region.cells[{0,-1,0}]=stone;
        aimed=ProjectionTarget{{0,0,0},{0,-1,0},1,&impossible,{.5f,0.f,.5f}};
        orientationProbe=true;fixtureObserverNeedsSelectedItem=true;
        useActualPlanner=true;
        tickEasyPlaceImpl(player);
        // The predictor requires the real item. A rejected probe restores
        // the original slot locally and announces neither selection.
        check(player.selected==0 && fixtureSuppliesSelectCalls==2
            && fixtureWireOrder.empty() && detail::rotatedQueueCalls==0,
            "failed observer prediction restores the hand without equipment or placement");
    }

    // A one-item stack cannot be spent twice even if selected away and back
    // to it within a burst. No speculative inventory count mutation.
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);
        fixtureRealSupportForNative=true;
        Block blackstone{.name="minecraft:polished_blackstone_bricks",
            .states={},.mNetworkId=22,.material=2};
        player.inventory.items[0]={1,0,1};
        player.inventory.items[1]={2,0,2};
        for(auto const& [x,b]:std::vector<std::pair<int,Block const*>>{
            {0,&stone},{1,&blackstone},{2,&stone},{3,&blackstone}}) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,b,
                {static_cast<float>(x)+.5f,.25f,.5f}});
        }
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==2,
            "per-slot budget refuses second use of a 1-item stone stack");
        check(player.inventory.items[0].count==1
            && player.inventory.items[1].count==2,
            "fixture inventory is never speculatively decremented");
    }

    // A matching live predictor may admit a stable real-support slab/pillar;
    // a queued rotation, double slab or air support must not inherit that proof.
    {
        Block slab{.name="minecraft:stone_slab",.states={{"minecraft:vertical_half","top"}},.mNetworkId=40};
        ProjectionTarget candidate{{1,0,0},{0,0,0},5,&slab,{.5f,.75f,.5f}};
        candidate.orientationClass=detail::NativeOrientationClass::Stable;
        check(canNativeBurstPlace(candidate),"stable top slab can use native candidate route");
        slab.states["minecraft:vertical_half"]="bottom";
        check(canNativeBurstPlace(candidate),"stable bottom slab can use native candidate route");
        candidate.requireNativeRotationSync=true;
        check(!canNativeBurstPlace(candidate),"slab requiring genuine rotation cannot join immediate native burst");
        candidate.requireNativeRotationSync=false;
        slab.doubleSlab=true;
        check(!canNativeBurstPlace(candidate),"double slab is not an air-cell native burst target");
        slab.doubleSlab=false;
        candidate.at=candidate.cell;
        check(!canNativeBurstPlace(candidate),"slab air support is not a native build candidate");
        Block pillar{.name="minecraft:oak_log",.states={{"pillar_axis","x"}},.mNetworkId=41};
        candidate.block=&pillar;candidate.at={0,0,0};
        check(canNativeBurstPlace(candidate),"stable exact-predicted pillar may use native support");
    }
    // A fresh supported stable slab can follow an independent opaque native
    // block within the bounded EasyMulti tick; the mock world is not BDS.
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(2);fixtureRealSupportForNative=true;
        Block slab{.name="minecraft:stone_slab",
            .states={{"minecraft:vertical_half","top"}},.mNetworkId=42,.material=2};
        player.inventory.items[0]={1,0,4};player.inventory.items[1]={2,0,4};
        aimedSequence.push_back(ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}});
        aimedSequence.push_back(ProjectionTarget{{1,0,0},{1,0,0},1,&slab,{1.5f,.75f,.5f}});
        planOutcomes[0]=planOutcomes[1]=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==2 && sent.empty(),
            "independent stable slab can follow native cube with fresh plan");
    }
    // A continuation cannot start a backpack swap after a submitted native
    // action, even if the next exact-predicted family would otherwise qualify.
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);fixtureRealSupportForNative=true;
        Block slab{.name="minecraft:stone_slab",
            .states={{"minecraft:vertical_half","top"}},.mNetworkId=42,.material=2};
        player.inventory.items[0]={1,0,4};player.inventory.items[10]={2,0,4};
        aimedSequence.push_back(ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}});
        aimedSequence.push_back(ProjectionTarget{{1,0,0},{1,0,0},1,&slab,{1.5f,.75f,.5f}});
        planOutcomes[0]=planOutcomes[1]=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1 && swapSent.empty(),
            "native burst does not start backpack exchange for next slab");
    }
    // Orientation-sensitive blocks must not be mixed into a prior opaque
    // native burst when the new plan needs a genuine rotation.
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);fixtureRealSupportForNative=true;
        Block stair{.name="minecraft:stone_stairs",
            .states={{"weirdo_direction","0"}},.mNetworkId=33,.material=2};
        player.inventory.items[0]={1,0,4};player.inventory.items[1]={2,0,4};
        aimedSequence.push_back(ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}});
        aimedSequence.push_back(ProjectionTarget{{1,0,0},{1,0,0},1,&stair,{1.5f,.25f,.5f}});
        planOutcomes[0]=planOutcomes[1]=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1 && sent.empty() && player.selected==0,
            "opaque then stair does not attempt mixed native/legacy burst");
    }

    // A different initial selected item must switch before the first native
    // build too, not just during slot changes later in the burst.
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);fixtureRealSupportForNative=true;
        Block blackstone{.name="minecraft:polished_blackstone_bricks",
            .states={},.mNetworkId=22,.material=2};
        player.inventory.items[1]={2,0,4};
        planOutcomes[0]=true;
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&blackstone,{.5f,.25f,.5f}};
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1 && fixtureWireOrder==
            std::vector<std::pair<std::string,int>>({{"equip",1},{"build",1}}),
            "initial nonselected item is equipped before same-tick native build");
    }

    // Connectivity blocks still use the existing start/transaction/stop
    // path rather than imposing GameMode builds on view-sensitive material.
    reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
    state.setEasyPlaceMaxPerTick(4);
    Block wall{.name="minecraft:cobblestone_wall",.states={},.mNetworkId=5,.material=1};
    player.inventory.items[0]={1,0,4};
    for(int x=0;x<4;++x) {
        planOutcomes[x]=true;
        aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&wall,
            {static_cast<float>(x)+.5f,.25f,.5f}});
    }
    tickEasyPlaceImpl(player);
    check(sent.size()==4 && sentActions.size()==4 && nativeSent.empty(),
        "connectivity wall retains staged BDS ItemUse path");
    if(sent.size()==4) {
        bool counts=true;
        for(int i=0;i<4;++i)
            counts=counts && sent[i].item.count==4-i && sent[i].time==1000;
        check(counts,"legacy connectivity burst retains predicted stack limits");
    }
    fixtureTime=1050;tickEasyPlaceImpl(player);
    check(sentActions.size()==4,"BDS stop actions remain delayed at 50ms");
    fixtureTime=1150;tickEasyPlaceImpl(player);
    check(sentActions.size()==8,"BDS legacy stops are emitted at 150ms");
    if(sentActions.size()==8) for(int i=0;i<4;++i) {
        check(sentActions[4+i].action==PlayerActionType::StopItemUseOn,
            "legacy use lifecycle finishes each placement");
    }

    // Real send guard + unchanged 500ms window, next tick inventory boundary.
    reset(player);player.inventory.items[19]={1,0,64};projection::candidates={{0,0,0,&stone}};planOutcomes[0]=true;
    tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    check(swaps==1&&sent.empty(),"backpack swap never places in same tick");
    fixtureTime=1050;tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    check(swaps==1&&sent.empty(),"unreflected swap respects 200ms retry floor");
    player.inventory.items[0]=player.inventory.items[19];player.inventory.items[19]={};
    tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    check(sent.size()==1,"reflected inventory can send on later tick");
    fixtureTime=1549;tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    check(sent.size()==1,"same cell remains locked at 499ms");
    fixtureTime=1550;tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    check(sent.size()==2,"unapplied cell retries at 500ms; send is not acknowledgement");
    player.region.cells[{0,0,0}]=stone;fixtureTime=2200;tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    check(sent.size()==2,"observed occupied cell cannot send again");
    check(sent[0].netIds&&sent[0].click.x==0.5f&&sent[0].click.y==0.25f,"wire descriptor includes net id and relative click");

    // Each supplied state transition is comparison-only, never a native result.
    for(auto name:{"minecraft:hopper","minecraft:piston","minecraft:sticky_piston","minecraft:observer","minecraft:dispenser","minecraft:dropper"}) {
        for(int f=0;f<6;++f) {
            if(std::string_view(name)=="minecraft:hopper"&&f==1) continue;
            Block ghost{.name=name,.states={{"facing_direction",std::to_string(f)},{"powered_bit","1"}},.mNetworkId=2};
            Block predicted=ghost;predicted.mNetworkId=3;predicted.states["powered_bit"]="0";
            check(placementPredictionMatches(predicted,ghost),"directional family permits post-placement signal difference");
            predicted.states["facing_direction"]=std::to_string((f+1)%6);
            check(!placementPredictionMatches(predicted,ghost),"directional family rejects wrong facing");
        }
    }
    for(auto name:{"minecraft:unpowered_repeater","minecraft:unpowered_comparator"}) {
        for(int d=0;d<4;++d) {
            Block ghost{.name=name,.states={{"direction",std::to_string(d)},{"repeater_delay","3"},{"output_subtract_bit","1"}},.mNetworkId=2};
            Block predicted=ghost;predicted.mNetworkId=3;predicted.states["repeater_delay"]="0";predicted.states["output_subtract_bit"]="0";
            check(placementPredictionMatches(predicted,ghost),"redstone direction permits post-use delay and mode");
            predicted.states["direction"]=std::to_string((d+1)%4);
            check(!placementPredictionMatches(predicted,ghost),"redstone direction remains strict");
        }
    }
    for(int d=0;d<4;++d) for(int half=0;half<2;++half) {
        for(auto name:{"minecraft:oak_stairs","minecraft:oak_trapdoor"}) {
            auto key=std::string_view(name).ends_with("_stairs")?"weirdo_direction":"direction";
            Block ghost{.name=name,.states={{key,std::to_string(d)},{"upside_down_bit",std::to_string(half)},{"open_bit","1"}},.mNetworkId=2};
            Block predicted=ghost;predicted.mNetworkId=3;predicted.states["open_bit"]="0";
            check(placementPredictionMatches(predicted,ghost),"stairs/trapdoor direction and half match");
            predicted.states["upside_down_bit"]=std::to_string(1-half);
            check(!placementPredictionMatches(predicted,ghost),"stairs/trapdoor reject wrong half");
        }
    }
    for(auto half:{"bottom","top"}) {
        Block ghost{.name="minecraft:stone_slab",.states={{"minecraft:vertical_half",half}},.mNetworkId=2};
        Block predicted=ghost;predicted.mNetworkId=3;
        check(placementPredictionMatches(predicted,ghost),"slab correct half accepted");
        predicted.states["minecraft:vertical_half"]=std::string_view(half)=="top"?"bottom":"top";
        check(!placementPredictionMatches(predicted,ghost),"slab wrong half rejected");
    }
    // Use the extracted production search with a hit-dependent supplied slab
    // prediction. A half is never inferred from a constant predictor result.
    {
        reset(player);fixtureSlabPredictionByHit=true;
        Block top{.name="minecraft:stone_slab",.states={{"minecraft:vertical_half","top"}},.mNetworkId=2,.material=1};
        Block bottom=top;bottom.states["minecraft:vertical_half"]="bottom";
        BlockPos const cell{2,0,2};
        auto const context=makePlacementContext(Vec3{2.5f,0.8f,2.5f},Vec3{1,0,0},6);
        player.region.cells[{2,0,1}]=bottom; // north: upper side is empty
        ProjectionTarget target;
        check(!resolveOrientedPlacementActual(player,player.region,context,cell,top,1,&top,target),
            "top slab cannot click the empty upper side of a lower slab or air mPos");
        check(!predictionInputs.empty() && predictionInputs.front().relative.y==0.25f,
            "lower slab side only permits an interior hit on its physical half");
        predictionInputs.clear();player.region.cells[{2,0,3}]=stone;
        check(resolveOrientedPlacementActual(player,player.region,context,cell,top,1,&top,target)
            && target.at==BlockPos{2,0,3} && target.face==static_cast<uchar>(Facing::Name::North)
            && target.clickPos.y==0.75f,
            "top slab falls back to the next real support and high side hit");
        check(!predictionInputs.empty() && predictionInputs.back().relative.y==0.75f
            && predictionInputs.back().cell==cell,
            "slab predictor receives target cell and native support-relative hit");
        check(target.at!=target.cell,"slab transaction retains a real clicked support mPos");
        // This is a support-geometry constraint, not a slab-item constraint.
        // The fast opaque shortcut also proposes a center-plane side hit;
        // reject that ambiguous/empty hit and search the occupied half.
        reset(player);
        Block solid{.name="minecraft:stone",.states={},.mNetworkId=17,.material=1};
        player.region.cells[{2,0,1}]=bottom;
        check(resolveOrientedPlacementActual(player,player.region,context,cell,solid,1,&solid,target)
            && target.at==BlockPos{2,0,1} && target.clickPos.y==0.25f,
            "full block skips half-slab center/empty side and uses occupied lower hit");
        reset(player);
        player.region.cells[{2,0,1}]=top;
        check(resolveOrientedPlacementActual(player,player.region,context,cell,solid,1,&solid,target)
            && target.at==BlockPos{2,0,1} && target.clickPos.y==0.75f,
            "full block uses occupied upper hit on half-slab support");
        reset(player);fixtureSlabPredictionByHit=true;
        player.region.cells[{2,0,1}]=top;
        check(resolveOrientedPlacementActual(player,player.region,context,cell,top,1,&top,target)
            && target.at==BlockPos{2,0,1} && target.clickPos.y==0.75f,
            "top slab may click occupied upper side of same-material slab");
        reset(player);fixtureSlabPredictionByHit=true;
        Block legacyTop=top;legacyTop.states={{"top_slot_bit","1"}};
        player.region.cells[{2,0,1}]=legacyTop;
        check(resolveOrientedPlacementActual(player,player.region,context,cell,top,1,&top,target)
            && target.at==BlockPos{2,0,1} && target.clickPos.y==0.75f,
            "legacy top_slot_bit upper slab retains a legal high side hit");
        reset(player);fixtureSlabPredictionByHit=true;
        player.region.cells[{2,-1,2}]=bottom;player.region.cells[{2,0,3}]=stone;
        check(resolveOrientedPlacementActual(player,player.region,context,cell,top,1,&top,target)
            && target.at==BlockPos{2,0,3},
            "same-material vertical slab merge is skipped in favor of alternate support");
        reset(player);fixtureSlabPredictionByHit=true;
        player.region.cells[{2,1,2}]=stone;
        check(resolveOrientedPlacementActual(player,player.region,context,cell,top,1,&top,target)
            && target.at==BlockPos{2,1,2} && target.face==static_cast<uchar>(Facing::Name::Down),
            "upper slab can click the real underside of overhead support");
    }
    for(auto face:{"top","north","south","east","west"}) {
        Block ghost{.name="minecraft:redstone_torch",.states={{"torch_facing_direction",face}},.mNetworkId=2};
        Block predicted=ghost;predicted.mNetworkId=3;
        check(placementPredictionMatches(predicted,ghost),"torch matching support state accepted");
        predicted.states["torch_facing_direction"]="unknown";
        check(!placementPredictionMatches(predicted,ghost),"torch wrong support state rejected");
    }
    reset(player);
    for(int d=0;d<4;++d) for(int hinge=0;hinge<2;++hinge) {
        Block ghost{.name="minecraft:oak_door",.states={{"direction",std::to_string(d)},{"upper_block_bit","0"},{"open_bit","1"}},.mNetworkId=2};
        Block upper=ghost;upper.states["upper_block_bit"]="1";upper.states["door_hinge_bit"]=std::to_string(hinge);
        Block predicted=ghost;predicted.mNetworkId=3;predicted.states["open_bit"]="0";predicted.states["door_hinge_bit"]=std::to_string(hinge);
        check(placementPredictionMatches(predicted,ghost,&upper),"door post-use open state does not block easy/range plan");
        predicted.states["door_hinge_bit"]=std::to_string(1-hinge);
        check(!placementPredictionMatches(predicted,ghost,&upper),"door hinge remains strict");
    }
    // Ordinary Easy Place must stay a single visible crosshair target and a
    // single placement even when an old config still carries the formerly
    // always-on burst/depth values. This supplied target has no real support,
    // so it deterministically uses the explicit-use route.
    {
        reset(player);state.setPlacementMode(PlacementMode::Easy);
        state.setEasyPlaceMaxPerTick(4);state.setEasyPlaceColumnDepth(4);
        player.inventory.items[0]={1,0,64};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
        planOutcomes[0]=true;
        tickEasyPlaceImpl(player);
        check(lastRayDepth==1&&!lastRayFloorBand,
            "ordinary Easy Place requests one ray target and no floor-band scan");
        check(sent.size()==1&&nativeSent.empty(),
            "ordinary Easy Place sends one explicit-use placement per tick despite legacy burst settings");
        check(state.placementMode()==PlacementMode::Easy&&!state.easyMultiMode(),
            "legacy burst/depth values never auto-select the high-speed mode");
    }
    // The unified native engine routes a normal vanilla interaction against a
    // real, visible support through GameMode::buildBlock for ordinary Easy
    // Place too. It is not a post-failure fallback: this target is eligible
    // before any action is taken.
    {
        reset(player);state.setPlacementMode(PlacementMode::Easy);
        state.setEasyPlaceMaxPerTick(4);state.setEasyPlaceColumnDepth(4);
        fixtureRealSupportForNative=true;
        player.inventory.items[0]={1,0,64};
        for(int x=0;x<2;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
                {static_cast<float>(x)+.5f,.25f,.5f}});
        }
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1,
            "ordinary Easy Place uses the unified native GameMode build route");
        check(sent.empty(),
            "ordinary Easy Place sends no synthetic ItemUse for a native-eligible cell");
        check(nativeSent.size()==1&&nativeSent[0].pos==BlockPos{0,0,1},
            "ordinary native build clicks the supplied real support");
        check(state.placementMode()==PlacementMode::Easy,
            "ordinary native placement does not change the selected mode");
    }
    // A slot change before an ordinary native placement must select the real
    // hotbar slot, announce it once, and build in the SAME tick. The old
    // explicit path deferred only high-speed/nonnative sends by a tick.
    {
        reset(player);state.setPlacementMode(PlacementMode::Easy);
        fixtureRealSupportForNative=true;
        player.inventory.items[0]={1,0,64};
        player.inventory.items[3]={1,0,64};
        player.selected=0;
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
        planOutcomes[0]=true;
        // Make slot 0 unusable for the ghost and slot 3 the match.
        player.inventory.items[0]={2,0,64};
        tickEasyPlaceImpl(player);
        check(player.selected==3,
            "ordinary Easy Place selects the real hotbar slot through PlayerInventory");
        check(fixtureWireOrder==std::vector<std::pair<std::string,int>>(
                {{"equip",3},{"build",3}}),
            "ordinary Easy Place announces equipment then native-builds in one tick");
        check(nativeSent.size()==1&&nativeSent[0].pos==BlockPos{0,0,1},
            "ordinary same-tick native build uses the newly selected slot");
        check(sent.empty(),
            "ordinary same-tick native build does not also send a synthetic packet");
    }
    // The same native GameMode route is reachable from all four assisted modes.
    // The route does not inspect the mode; only the per-mode scheduling and
    // per-tick cap differ. This is a source-level routing check, not BDS proof.
    for (auto mode : {PlacementMode::Easy, PlacementMode::Manual,
                      PlacementMode::EasyMulti, PlacementMode::Range}) {
        reset(player);
        state.setPlacementMode(mode);
        fixtureRealSupportForNative=true;
        player.inventory.items[0]={1,0,64};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
        planOutcomes[0]=true;
        if (mode==PlacementMode::Manual)
            check(state.beginManualPress(fixtureTime,state.manualInputEpoch()),
                "manual mode admits the press for the unified native route");
        if (mode==PlacementMode::Range) {
            projection::candidates={{0,0,0,&stone}};
            tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
        } else {
            tickEasyPlaceImpl(player);
        }
        check(nativeSent.size()==1&&sent.empty(),
            "unified native build route is used by Easy/Manual/EasyMulti/Range");
        check(fixtureNativeDispatchSeen,
            "unified native dispatch marks its own GameMode call for input-hook bypass");
    }
    // Range uses the same verified selection/equipment handoff before its
    // native build. Player::setSelectedSlot alone is not trusted.
    {
        reset(player);state.setPlacementMode(PlacementMode::Range);
        fixtureRealSupportForNative=true;fixtureLegacySlotSetterNoop=true;
        player.selected=0;
        player.inventory.items[0]={2,0,64};
        player.inventory.items[3]={1,0,64};
        projection::candidates={{0,0,0,&stone}};
        planOutcomes[0]=true;
        tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
        check(player.selected==3&&fixtureSuppliesSelectCalls==1,
            "range native route uses the verified PlayerInventory selector");
        check(fixtureWireOrder==std::vector<std::pair<std::string,int>>(
                {{"equip",3},{"build",3}}),
            "range native route announces equipment before GameMode build");
        check(nativeSent.size()==1&&sent.empty(),
            "range native route sends one build and no duplicate transaction");
    }
    // A native build needs a visible support face. If a real block hides the
    // face, the engine chooses the explicit-use route instead; it must not call
    // buildBlock and then send a second packet as a fallback.
    {
        reset(player);state.setPlacementMode(PlacementMode::Easy);
        fixtureRealSupportForNative=true;
        player.inventory.items[0]={1,0,64};
        player.eye={0,0,5};player.reach=6;
        player.region.cells[{0,0,4}]=stone; // occludes the support at z=1
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.5f,1.f}};
        planOutcomes[0]=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.empty()&&sent.size()==1,
            "occluded native support face uses exactly one explicit-use action");
    }
    // A false native return with a locally applied prediction is a local
    // success observation, not a reason to send a second action. The engine
    // must mark the cell and suppress the retry.
    {
        reset(player);state.setPlacementMode(PlacementMode::Easy);
        fixtureRealSupportForNative=true;
        player.inventory.items[0]={1,0,64};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
        planOutcomes[0]=true;
        nativeBuildSucceeds=false;
        nativeBuildAppliesLocally=true;
        nativeBuildPlacedBlock=&stone;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1&&sent.empty(),
            "false native return with local application sends no duplicate transaction");
        check(state.recentPlacementActive(packBlockPos({0,0,0}),fixtureTime),
            "false native return with local application locks the cell as sent");
        fixtureTime+=50;tickEasyPlaceImpl(player);
        check(nativeSent.size()==1,
            "locally applied native result prevents the same-cell retry");
    }

    // Reach is still authoritative for the ordinary visible target.
    {
        reset(player);state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[0]={1,0,64};
        player.eye={0.5f,0.5f,0.5f};player.view={1,0,0};player.reach=2;
        projection::candidates={{5,0,0,&stone}};useActualRay=true;
        tickEasyPlaceImpl(player);
        check(sent.empty()&&!lastRayFloorBand,
            "ordinary Easy Place rejects a projected cell beyond actual reach");
        reset(player);state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[0]={1,0,64};
        player.eye={0.5f,0.5f,0.5f};player.view={1,0,0};player.reach=6;
        projection::candidates={{4,0,0,&stone}};useActualRay=true;useActualPlanner=true;
        tickEasyPlaceImpl(player);
        check(sent.size()==1,"a visible in-reach target is still placed");
    }
    // A real block between the eye and a projected cell occludes it.
    {
        reset(player);state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[0]={1,0,64};
        player.eye={0.5f,0.5f,0.5f};player.view={1,0,0};player.reach=6;
        player.region.cells[{1,0,0}]=stone;
        projection::candidates={{2,0,0,&stone}};useActualRay=true;
        tickEasyPlaceImpl(player);
        check(sent.empty(),"ordinary Easy Place never targets an occluded projection cell");
    }
    // The high-speed variant's floor/column candidates use the same visible-face
    // rule. A slab disables the air-mPos fallback, so its only legal support
    // face here is the block directly below, hidden behind a wall.
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        Block slab{.name="minecraft:stone_slab",
            .states={{"minecraft:vertical_half","bottom"}},.mNetworkId=2,.material=1};
        suppliedPrediction=&slab;
        player.eye={0.5f,0.5f,0.5f};player.reach=6;
        player.region.cells[{2,-1,2}]=stone;
        auto context=makePlacementContext(player.eye,player.view,6);
        ProjectionTarget visible;
        check(resolveOrientedPlacementActual(player,player.region,context,
            {2,0,2},slab,1,&slab,visible),
            "Fast Easy Place accepts a visible support face in reach");
        player.region.cells[{1,0,1}]=stone;
        ProjectionTarget occluded;
        check(!resolveOrientedPlacementActual(player,player.region,context,
            {2,0,2},slab,1,&slab,occluded),
            "Fast Easy Place rejects a floor/column click face hidden behind a block");
    }
    // The explicit high-speed mode is the only path that requests the
    // floor/column scan and the larger per-tick cap.
    {
        reset(player);state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(4);state.setEasyPlaceColumnDepth(4);
        player.inventory.items[0]={1,0,4};
        fixtureRealSupportForNative=true;
        for(int x=0;x<2;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,&stone,
                {static_cast<float>(x)+.5f,.25f,.5f}});
        }
        tickEasyPlaceImpl(player);
        check(lastRayDepth==4&&lastRayFloorBand,
            "Fast Easy Place requests the configured column depth and floor-band scan");
        check(nativeSent.size()==2,"Fast Easy Place may submit multiple validated targets in one tick");
    }
    // ---- QA-native-only routes -------------------------------------------
    {
        auto setQa = [&](bool legacy, detail::NativeRotationRoute route) {
            detail::QaPlacementSettings settings{};
            settings.compiled = true;
            settings.nativeOnly = true;
            settings.legacyComparator = legacy;
            settings.rotationRoute = route;
            detail::setQaPlacementSettingsForTest(settings);
        };

        // Simple target: same engine, immediate native build.
        reset(player);setQa(false,detail::NativeRotationRoute::FixedTwoPrime);
        state.setPlacementMode(PlacementMode::Easy);
        fixtureRealSupportForNative=true;player.inventory.items[0]={1,0,64};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.5f,1.f}};
        planOutcomes[0]=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1&&sent.empty()
            &&!detail::fixtureQueuedNativeBuild().has_value(),
            "QA native-only simple target uses the shared immediate build");
        check(fixtureNativeDispatchSeen,
            "QA native-only build carries the engine-owned input-hook marker");

        // Directional target: queue one conservative native build after a
        // genuine-input rotation; no legacy transaction and no immediate action.
        reset(player);setQa(false,detail::NativeRotationRoute::FixedTwoPrime);
        state.setPlacementMode(PlacementMode::Easy);
        fixtureRealSupportForNative=true;queueRotationOnPlan=true;
        Block piston{.name="minecraft:piston",.states={},.mNetworkId=44,.material=9};
        player.inventory.items[0]={9,0,64};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&piston,{.5f,.5f,1.f}};
        planOutcomes[0]=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.empty()&&sent.empty()
            &&detail::fixtureQueuedNativeBuild().has_value(),
            "QA directional target queues one native build, not legacy ItemUse");
        if (auto const& queued=detail::fixtureQueuedNativeBuild()) {
            check(queued->rotationRequired
                && queued->orientation==detail::NativeOrientationClass::NeedsRotation
                && queued->route==detail::NativeRotationRoute::FixedTwoPrime,
                "QA directional queue preserves rotation requirement, class and route");
            check(queued->pitch==17.f&&queued->yaw==90.f,
                "QA directional queue carries the planner-matched native angles");
        }

        // The same queue decision is reachable from all four modes.
        for (auto mode : {PlacementMode::Easy, PlacementMode::Manual,
                          PlacementMode::EasyMulti, PlacementMode::Range}) {
            reset(player);setQa(false,detail::NativeRotationRoute::FixedTwoPrime);
            state.setPlacementMode(mode);
            fixtureRealSupportForNative=true;queueRotationOnPlan=true;
            player.inventory.items[0]={9,0,64};
            aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&piston,{.5f,.5f,1.f}};
            planOutcomes[0]=true;
            if (mode==PlacementMode::Manual)
                check(state.beginManualPress(fixtureTime,state.manualInputEpoch()),
                    "QA manual directional press admitted");
            if (mode==PlacementMode::Range) {
                projection::candidates={{0,0,0,&piston}};
                tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
            } else {
                tickEasyPlaceImpl(player);
            }
            check(nativeSent.empty()&&sent.empty()
                &&detail::fixtureQueuedNativeBuild().has_value(),
                "QA native-only directional queue is shared by all four modes");
        }

        // Unsupported/air target: fail closed, not silent legacy.
        reset(player);setQa(false,detail::NativeRotationRoute::FixedTwoPrime);
        state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[0]={1,0,64};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
        planOutcomes[0]=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.empty()&&sent.empty()
            &&!detail::fixtureQueuedNativeBuild().has_value(),
            "QA native-only air target fails closed without legacy fallback");

        // Directional target with a missing predictor class must also fail
        // closed instead of being sent as an unproven native action.
        reset(player);setQa(false,detail::NativeRotationRoute::FixedTwoPrime);
        state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[0]={1,0,64};
        player.region.cells[{0,0,1}]=stone;
        ProjectionTarget missingRotation{{0,0,0},{0,0,1},2,&stone,{.5f,.5f,1.f}};
        missingRotation.interactionRotation=detail::PlacementInteractionAngles{17.f,90.f};
        missingRotation.orientationClass=detail::NativeOrientationClass::MissingPredictor;
        auto const missingResult=placeBlock(player,missingRotation,0,player.inventory.items[0]);
        check(missingResult==detail::PlacementDispatchResult::Rejected
            &&nativeSent.empty()&&sent.empty(),
            "QA missing-predictor directional target fails closed with no packet");

        // Explicit legacy A/B comparator: same target and mode, explicit use.
        reset(player);setQa(true,detail::NativeRotationRoute::FixedTwoPrime);
        state.setPlacementMode(PlacementMode::Easy);
        fixtureRealSupportForNative=true;player.inventory.items[0]={1,0,64};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.5f,1.f}};
        planOutcomes[0]=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.empty()&&sent.size()==1
            &&!detail::fixtureQueuedNativeBuild().has_value(),
            "QA legacy comparator is explicit and sends no native build");

        // Stable QA route: a current-rotation match may build immediately even
        // when the planner also recorded a synchronization angle, but only
        // under the explicit stable route.
        reset(player);setQa(false,detail::NativeRotationRoute::Stable);
        state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[0]={1,0,64};
        player.region.cells[{0,0,1}]=stone;
        ProjectionTarget stableTarget{{0,0,0},{0,0,1},2,&stone,{.5f,.5f,1.f}};
        stableTarget.interactionRotation=detail::PlacementInteractionAngles{17.f,90.f};
        stableTarget.orientationClass=detail::NativeOrientationClass::Stable;
        auto const stableResult=placeBlock(player,stableTarget,0,player.inventory.items[0]);
        check(stableResult==detail::PlacementDispatchResult::Sent
            &&nativeSent.size()==1&&sent.empty()
            &&!detail::fixtureQueuedNativeBuild().has_value(),
            "QA stable route builds immediately only for a stable orientation");

        // The same stable-class target under fixed2 stays conservative and is
        // queued rather than being silently treated as immediate.
        reset(player);setQa(false,detail::NativeRotationRoute::FixedTwoPrime);
        state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[0]={1,0,64};
        player.region.cells[{0,0,1}]=stone;
        ProjectionTarget fixedTarget{{0,0,0},{0,0,1},2,&stone,{.5f,.5f,1.f}};
        fixedTarget.interactionRotation=detail::PlacementInteractionAngles{17.f,90.f};
        fixedTarget.orientationClass=detail::NativeOrientationClass::Stable;
        auto const fixedResult=placeBlock(player,fixedTarget,0,player.inventory.items[0]);
        check(fixedResult==detail::PlacementDispatchResult::Queued
            &&nativeSent.empty()&&sent.empty()
            &&detail::fixtureQueuedNativeBuild().has_value(),
            "QA fixed2 route keeps a rotation-required stable target queued");

        // A false native return with an observed Place packet is a successful
        // local send observation, never a reason for a legacy duplicate.
        reset(player);setQa(false,detail::NativeRotationRoute::FixedTwoPrime);
        state.setPlacementMode(PlacementMode::Easy);
        fixtureRealSupportForNative=true;player.inventory.items[0]={1,0,64};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.5f,1.f}};
        planOutcomes[0]=true;nativeBuildSucceeds=false;nativeBuildEmitsPacket=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1&&sent.empty()
            &&state.recentPlacementActive(packBlockPos({0,0,0}),fixtureTime),
            "QA false native return with observed send is not duplicated by legacy");

        // False native return with neither observation nor local application
        // is rejected and remains retryable, still with no legacy action.
        reset(player);setQa(false,detail::NativeRotationRoute::FixedTwoPrime);
        state.setPlacementMode(PlacementMode::Easy);
        fixtureRealSupportForNative=true;player.inventory.items[0]={1,0,64};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.5f,1.f}};
        planOutcomes[0]=true;nativeBuildSucceeds=false;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1&&sent.empty()
            &&!state.recentPlacementActive(packBlockPos({0,0,0}),fixtureTime),
            "QA unobserved native rejection stays retryable without a legacy fallback");

        // Native GameMode may throw after a Place crossed the sender; lack of
        // a completed result is not evidence of rejection. Other cells remain
        // free of this one-cell uncertainty lock.
        reset(player);setQa(false,detail::NativeRotationRoute::PostOrigin);
        state.setPlacementMode(PlacementMode::Easy);
        fixtureRealSupportForNative=true;player.inventory.items[0]={1,0,64};
        aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.5f,1.f}};
        planOutcomes[0]=true;fixtureThrowAfterNativeBuild=true;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1&&sent.empty()
            &&state.recentPlacementActive(packBlockPos({0,0,0}),fixtureTime),
            "native exception after entry bounds same-cell ambiguous use");
        check(!state.recentPlacementActive(packBlockPos({1,0,0}),fixtureTime),
            "native exception does not lock another cell");

        reset(player);
    }
    runDeliveryChecks(player);
    runCoverageChecks(player);
    runOrientationChecks(player);
    runStairStrictChecks(player);
    runLatencyChecks(player);
    runInventoryResumeChecks(player);
    runZeroTickSwapChecks(player);
    runSmoothPlacementChecks(player);
    runSmoothTickBudgetChecks(player);
    runSmoothTimingChecks(player);
    r7qa::runRound7SwapChecks(player);
    r8qa::runRound8AimChecks(player);
    runTelemetryChecks();
    runNativeBuildPolicyChecks();
    runNativeQaPolicyChecks();
    runEasyMultiZeroSwapChecks(player);
    std::printf("ExecutorFixture: %d checks, %d failures; native/BDS/apply/consumption NOT_RUN\n",checks,failures);
    return failures?1:0;
}
