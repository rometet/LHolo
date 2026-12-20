// Actual queue/validation/hook body; SDK/native packet boundaries are doubles.
#include "place/PlacementState.h"
#include "place/PlacementSupportPolicy.h"
#include "place/NativeInventorySwap.h"
#include "place/ForwardedOrientationProof.h"
#include <type_traits>
#include "place/ExternalRotationDeliveryPolicy.h"
void traceFlexibleDelivery(char const*, ...) noexcept {}
#include "place/PlacementRotationDelivery.h"
#include "place/NativeBuildRouting.h"
#include <functional>
#include "place/EasyPlaceTelemetry.h"
#include "place/InventorySwapPhases.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <map>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <stdexcept>
#include <thread>
#include <variant>
#include <vector>
using HMODULE=void*;using DWORD=unsigned long;using LPCWSTR=wchar_t const*;using LPCSTR=char const*;using FARPROC=void*;
using uchar=unsigned char;
namespace lholo::flexible_placement_abi {
inline constexpr std::uint32_t kVersion=1;inline constexpr std::uint32_t kVersion2=2;
enum StatusBits : std::uint32_t {EasyPlaceOwnsPlacement=1u<<0,ManualOwnsPlacement=1u<<1,RangeOwnsPlacement=1u<<2};
enum RequestFlags : std::uint32_t {RequestGameplay=1u<<0,RequestFocused=1u<<1,RequestGuiClear=1u<<2,RequestModifiers=1u<<3,RequestAirTarget=1u<<4,RequestRotationSync=1u<<5,RequestRotationMode=1u<<6,RequestOffsetMode=1u<<7,RequestAdjacentMode=1u<<8};
enum QueueResult : std::uint32_t {QueueRejected=0,QueueAccepted=1,QueueBusy=2,QueueUnavailable=3};
enum OwnerStatusBits : std::uint32_t {OwnerFeatureEnabled=1u<<0,OwnerGameplay=1u<<1,OwnerFocused=1u<<2,OwnerGuiClear=1u<<3,OwnerModifiers=1u<<4,OwnerWorldMatch=1u<<5,OwnerDimensionMatch=1u<<6,OwnerStackMatch=1u<<7,OwnerModeMatch=1u<<8,OwnerTokenMatch=1u<<9,OwnerEpochMatch=1u<<10,OwnerLive=1u<<31};
struct FlexiblePlacementRequest {std::uint32_t version{1};std::int32_t supportX{},supportY{},supportZ{};std::uint32_t targetBlockId{},face{},reserved{};std::int32_t selectedSlot{},itemId{},itemAux{};std::uint32_t itemCount{};float relativeHitX{},relativeHitY{},relativeHitZ{},pitch{},yaw{};};
struct FlexiblePlacementStatusV2 {std::uint32_t version{kVersion2},statusBits{};std::uint64_t ownerToken{},ownerEpoch{},worldGeneration{};std::int32_t dimension{};std::uint32_t reserved{};};
struct FlexiblePlacementRequestV2 {std::uint32_t version{kVersion2},flags{};std::uint64_t ownerToken{},ownerEpoch{},worldGeneration{};std::int32_t dimension{},supportX{},supportY{},supportZ{};std::uint32_t targetBlockId{},face{},reserved{};std::int32_t selectedSlot{},itemId{},itemAux{};std::uint32_t itemCount{};float relativeHitX{},relativeHitY{},relativeHitZ{},pitch{},yaw{},maxPickRange{};std::uint32_t reserved2{};};
struct FlexiblePlacementOwnerQueryV2 {std::uint32_t version{kVersion2},flags{};std::uint64_t ownerToken{},ownerEpoch{},worldGeneration{};std::int32_t dimension{},selectedSlot{},itemId{},itemAux{};std::uint32_t itemCount{},reserved{};};
struct FlexiblePlacementOwnerStatusV2 {std::uint32_t version{kVersion2},flags{};std::uint64_t ownerToken{},ownerEpoch{},worldGeneration{};std::int32_t dimension{};std::uint32_t modeFlags{};std::int32_t selectedSlot{},itemId{},itemAux{};std::uint32_t itemCount{},reserved{};};
}
struct Vec2 { float x{},y{};bool operator==(Vec2 const&) const=default; };
struct Vec3 { float x{},y{},z{};bool operator==(Vec3 const&)const=default; };
class BlockPos { public:int x{},y{},z{};bool operator==(BlockPos const&) const=default;bool operator<(BlockPos const& b) const {return std::tie(x,y,z)<std::tie(b.x,b.y,b.z);} };
template<class T> struct Field {T value{};Field()=default;Field(T v):value(std::move(v)) {} T& get(){return value;} T const& get() const {return value;} Field& operator=(T v){value=std::move(v);return *this;} };
template<class T> struct Field<std::unique_ptr<T>>:std::unique_ptr<T> {using std::unique_ptr<T>::operator=;};
enum class HandSlot {Mainhand,Offhand};
struct Block;
class ItemStack {public:int key{},mCount{},net{};Block* mBlock{};Field<int> mNetIdVariant{};std::string getTypeName()const{return "minecraft:oak_trapdoor";}bool isNull() const{return mCount==0;}int getId()const{return key;}int getIdAux() const{return key;}bool matchesNetIdVariant(ItemStack const& other) const{return net==other.net;} };
struct Block {
    unsigned mNetworkId{};bool air=true;bool isAir()const{return air;}
    struct Type {
        bool mIsOpaqueFullBlock{true}; bool interactive{};
        bool isSlabBlock()const{return false;}
        bool isInteractiveBlock()const{return interactive;}
        template<class Region> bool mayPick(Region const&,Block const&,bool)const{return true;}
        template<class Region> bool canBeBuiltOver(Block const&,Region const&,BlockPos const&,Type const&)const{return false;}
    };Type type{};Type const& getBlockType()const{return type;}
    struct Material {bool mLiquid{};};Material getMaterial()const{return {};}
    std::string getTypeName()const{return "minecraft:stone";}
};
struct Region {std::map<BlockPos,Block> cells;Block empty{};Block const& getExtraBlock(BlockPos const&)const{return empty;}Block const& getBlock(BlockPos const& p)const {auto it=cells.find(p);return it==cells.end()?empty:it->second;} };
struct Inventory {std::array<ItemStack,9> items{};ItemStack const& getItem(int slot)const{return items.at(slot);} };
struct Tick {std::uint64_t tickID{};};
struct Level {Tick tick;Tick const& getCurrentTick()const{return tick;}};
class Player {public:Level level;Level& getLevel(){return level;}Inventory inventory;Region region;Vec2 rotation{17,90};Vec3 eye{0,0,0};int selected{};int dimension{};Vec2 const& getRotation()const{return rotation;}int getSelectedItemSlot()const{return selected;}Inventory& getInventory(){return inventory;}Region& getDimensionBlockSource(){return region;}int getDimensionId()const{return dimension;}Vec3 getEyePos()const{return eye;}Vec3 getPosition()const{return eye;}float getPickRange()const{return 6.0F;} };
class LocalPlayer : public Player {};
class ComplexInventoryTransaction {public:enum class Type{ItemUseTransaction};Type mType{};virtual ~ComplexInventoryTransaction()=default;static std::unique_ptr<ComplexInventoryTransaction> fromType(Type,struct InventoryTransaction);};
struct InventoryTransaction{};
struct ItemUseInventoryTransaction:ComplexInventoryTransaction {enum class ActionType{Place};enum class TriggerType{PlayerInput};enum class PredictedResult{Success};enum class ClientCooldownState{Off};BlockPos mPos{-1,0,0};unsigned mTargetBlockId=12;int slot{},mSlot{},net=101;uchar face=5,mFace=5;HandSlot mHand{};Field<Vec3> mFromPos{};ActionType mActionType{};TriggerType mTriggerType{};PredictedResult mClientPredictedResult{};ClientCooldownState mClientCooldownState{};struct ItemField{bool mIncludeNetIds{};};Field<ItemField> mItem;Field<Vec3> mClickPos{{1.0F,0.5F,0.5F}};void setSelectedItem(ItemStack const& item){net=item.net;}};
std::unique_ptr<ComplexInventoryTransaction> ComplexInventoryTransaction::fromType(Type,InventoryTransaction){return std::make_unique<ItemUseInventoryTransaction>();}
struct InventoryTransactionPacketPayload {
    Field<int> mLegacyRequestId{7};Field<std::vector<int>> mLegacySetItemSlots{{33}};
    Field<std::variant<int,ItemUseInventoryTransaction>> mVariantTransaction;
    InventoryTransactionPacketPayload(std::unique_ptr<ComplexInventoryTransaction> tx,bool){mVariantTransaction.value=*static_cast<ItemUseInventoryTransaction*>(tx.get());}
};
struct PackedItemUseLegacyInventoryTransaction {Field<int> mID;Field<std::vector<int>> mSlots;Field<ItemUseInventoryTransaction> mTransaction;};
enum class MinecraftPacketIds {PlayerAuthInputPacket,InventoryTransaction,Other};
class Packet {public:virtual ~Packet()=default;virtual MinecraftPacketIds getId()const{return MinecraftPacketIds::Other;} };
struct NormalTransactionData {};
struct InventoryTransactionPacket : Packet {
    Field<std::variant<int,ItemUseInventoryTransaction,NormalTransactionData>> mVariantTransaction;
    MinecraftPacketIds getId() const override { return MinecraftPacketIds::InventoryTransaction; }
};
struct PlayerAuthInputPacketPayload {
    enum class InputData {PerformItemInteraction,PerformItemStackRequest,PerformBlockActions,Up,Sneaking,StartSneaking,StopSneaking,SneakReleasedRaw};
    struct Flags {
        struct Container {
            std::set<InputData> values;
            void set(unsigned v,bool enabled){if(enabled)values.insert(static_cast<InputData>(v));else values.erase(static_cast<InputData>(v));}
            bool operator==(Container const&)const=default;
        } mContainer;
        bool contains(InputData d)const{return mContainer.values.contains(d);}
        void insert(InputData d){mContainer.values.insert(d);}
        bool operator==(Flags const&)const=default;
    };
};
struct PlayerAuthInputPacket:Packet {
    Field<Vec3> mPos{};
    Field<Vec2> mInteractRotation{{17,23}},mRot{{17,90}};
    float mYHeadRot=91;Field<Vec3> mCameraOrientation{{0,0,1}};
    Field<Vec2> mMove{{.2f,.7f}},mAnalogMoveVector{{.1f,.8f}},mRawMoveVector{{.3f,.6f}};
    struct InputTick{std::uint64_t mValue=1234;};Field<InputTick> mClientTick;
    Field<PlayerAuthInputPacketPayload::Flags> mInputData;
    Field<std::unique_ptr<PackedItemUseLegacyInventoryTransaction>> mItemUseTransaction;
    Field<std::unique_ptr<int>> mItemStackRequest;
    MinecraftPacketIds getId()const override{return MinecraftPacketIds::PlayerAuthInputPacket;}
};
class PacketSender {public:virtual ~PacketSender()=default;};
class LoopbackPacketSender:public PacketSender {};
class ClientInstance {public:LocalPlayer* player{};PacketSender* sender{};bool input=true;
    LocalPlayer* getLocalPlayer(){return player;}bool isInGameInputEnabled(){return input;}PacketSender& getPacketSender(){return *sender;}};
ClientInstance client;bool gui{},throwForward{};std::uint64_t clockMs=1000;
std::uint64_t GetTickCount64(){return clockMs;}
bool fixtureRightButtonDown{};
constexpr int VK_RBUTTON=0x02;
short GetAsyncKeyState(int){return fixtureRightButtonDown?-32768:0;}
namespace ll::service {ClientInstance* getClientInstance(){return &client;}}
namespace ll::thread {
struct ClientThreadExecutor {
    static ClientThreadExecutor& getDefault(){static ClientThreadExecutor value;return value;}
    void execute(std::function<void()> task){task();}
};
}
namespace lholo::place::detail {
int fixtureNativeBuildCalls{};
NativeBuildResult executeNativeBuildRequest(Player&,NativeBuildRequest const&) noexcept {
    ++fixtureNativeBuildCalls;return {true,false,false};
}
}
namespace lholo::structure {bool isGuiVisible(){return gui;}}
bool praxisFeature=true,praxisFocused=true,praxisModifiers=true,praxisWorld=true;
lholo::flexible_placement_abi::FlexiblePlacementOwnerStatusV2 fixturePraxisOwner(
    lholo::flexible_placement_abi::FlexiblePlacementOwnerQueryV2 const& query) {
    using namespace lholo::flexible_placement_abi;
    FlexiblePlacementOwnerStatusV2 result{};
    result.ownerToken=query.ownerToken;result.ownerEpoch=query.ownerEpoch;
    result.worldGeneration=query.worldGeneration;result.dimension=query.dimension;
    result.selectedSlot=query.selectedSlot;result.itemId=query.itemId;
    result.itemAux=query.itemAux;result.itemCount=query.itemCount;
    result.modeFlags=query.flags;
    result.flags=OwnerGameplay|OwnerGuiClear|OwnerDimensionMatch|OwnerStackMatch|OwnerModeMatch
        |OwnerTokenMatch|OwnerEpochMatch;
    if(praxisFeature) result.flags|=OwnerFeatureEnabled;
    if(praxisFocused) result.flags|=OwnerFocused;
    if(praxisModifiers) result.flags|=OwnerModifiers;
    if(praxisWorld) result.flags|=OwnerWorldMatch;
    if(praxisFeature&&praxisFocused&&praxisModifiers&&praxisWorld)
        result.flags|=OwnerLive;
    return result;
}
bool fixtureGetModuleHandleExW(DWORD,LPCWSTR,HMODULE* module){*module=reinterpret_cast<HMODULE>(1);return true;}
FARPROC fixtureGetProcAddress(HMODULE,LPCSTR){return reinterpret_cast<void*>(&fixturePraxisOwner);}
bool fixtureFreeLibrary(HMODULE){return true;}
#define GetModuleHandleExW fixtureGetModuleHandleExW
#define GetProcAddress fixtureGetProcAddress
#define FreeLibrary fixtureFreeLibrary
namespace lholo::place::projection {Block ghost{20,false};bool missing=true;struct Query {Block const* block;bool missing;};Query queryProjection(LocalPlayer&,BlockPos const&){return {&ghost,missing};}
Query queryPlacementProjection(LocalPlayer& p,BlockPos const& pos){return queryProjection(p,pos);}}
namespace lholo::app {
namespace hook_lifecycle {struct DetourGuard {explicit operator bool()const{return true;}};}
template<class F,class E>bool invokeNativeCallback(F&& f,E&& e){try{f();return true;}catch(...){e("supplied fault");return false;}}
void reportNativeCallbackFailure(char const*,char const*){}
}
struct Forward {bool attached{};Vec2 rotation{},main{};float head{},camera{};std::uint64_t tick{};int id{},slots{},net{};bool sneak{},startSneak{},stopSneak{};Vec3 from{};};
std::vector<Forward> forwarded;
namespace lholo::place::detail {namespace {
int internalRotationReceipts{};
template<class... T> bool rememberLocalPlacementRotation(T&&...){++internalRotationReceipts;return true;}
template<class... T> void cancelLocalPlacementRotations(T&&...){}
bool installLocalPlacementRotationHook(){return true;}
bool uninstallLocalPlacementRotationHook(){return true;}
bool pathVisible=true;
bool predictionValid=true;
bool queuedPredictionMatches(LocalPlayer&,BlockPos const&,Block const&,ItemStack const&,uchar,Vec3 const&,float,float) {
    return predictionValid;
}
bool queuedPlacementPathVisible(LocalPlayer&,BlockPos const&,BlockPos const&,Vec3 const&) { return pathVisible; }
std::function<void(PlayerAuthInputPacket&)> duringSend;
bool afterSerialization{};
#include "RotationDeliveryDecls.inc"
struct RotationAuthInputHook:LoopbackPacketSender {
    static int hook(){return 0;}static bool unhook(){return true;}
    void origin(Packet& packet) {
        Forward f;
        if(packet.getId()==MinecraftPacketIds::PlayerAuthInputPacket) {
            auto& input=static_cast<PlayerAuthInputPacket&>(packet);
            auto callback=std::exchange(duringSend,{});
            if (callback && !afterSerialization) callback(input);
            f={input.mItemUseTransaction.get()!=nullptr,input.mInteractRotation.get(),input.mRot.get(),input.mYHeadRot,input.mCameraOrientation.get().x,input.mClientTick.get().mValue};
            using Input=PlayerAuthInputPacketPayload::InputData;
            f.sneak=input.mInputData.get().contains(Input::Sneaking);
            f.startSneak=input.mInputData.get().contains(Input::StartSneaking);
            f.stopSneak=input.mInputData.get().contains(Input::StopSneaking);
            if(f.attached){auto const& p=*input.mItemUseTransaction.get();f.id=p.mID.get();f.slots=p.mSlots.get().at(0);f.net=p.mTransaction.get().net;f.from=p.mTransaction.get().mFromPos.get();}
            if (callback && afterSerialization) callback(input);
        }
        forwarded.push_back(f);
        if(throwForward)throw std::runtime_error("supplied ambiguous forward failure");
    }
    void run(Packet& packet) {
#include "RotationDeliveryHook.inc"
    }
};
}
#include "RotationDeliveryQueue.inc"
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wreturn-type-c-linkage"
#include "RotationDeliveryExports.inc"
#pragma clang diagnostic pop
}
int checks{},failures{};
void check(bool v,char const* m){++checks;if(!v){++failures;std::fprintf(stderr,"FAIL %s\n",m);}}
using namespace lholo::place::detail;

int main(int argc,char** argv){
 bool const interactiveOnly=argc>1 && std::string_view(argv[1])=="--interactive-only";
 using namespace lholo::flexible_placement_abi;
 LocalPlayer player;Block itemBlock{99,false};RotationAuthInputHook hook;auto& state=PlacementState::getInstance();
 auto reset=[&]{predictionValid=true;pathVisible=true;afterSerialization=false;uninstallRotationDeliveryHook();state.resetWorldSession();state.setManualPlacementAllowedItems({});player=LocalPlayer{};player.inventory.items[0]={1,64,101,&itemBlock};player.region.cells[{-1,0,0}]={12,false};client={&player,&hook,true};clockMs=1000;gui=false;throwForward=false;fixtureRightButtonDown=true;forwarded.clear();internalRotationReceipts=0;fixtureNativeBuildCalls=0;praxisFeature=praxisFocused=praxisModifiers=praxisWorld=true;installRotationDeliveryHook();};
 auto queueResult=[&]{FlexiblePlacementRequestV2 r{};r.ownerToken=44;r.ownerEpoch=5;r.worldGeneration=6;r.dimension=0;r.flags=RequestGameplay|RequestFocused|RequestGuiClear|RequestModifiers|RequestRotationSync|RequestRotationMode;r.supportX=-1;r.targetBlockId=12;r.face=5;r.selectedSlot=0;r.itemId=1;r.itemAux=1;r.itemCount=64;r.relativeHitX=1;r.relativeHitY=.5f;r.relativeHitZ=.5f;r.pitch=17;r.yaw=180;r.maxPickRange=6;return lholo_flexible_placement_v2_queue(r);};
 auto queue=[&]{check(queueResult()==QueueAccepted,"actual ABI queue accepts request");};
 auto send=[&](std::uint64_t tick){player.level.tick.tickID=tick;PlayerAuthInputPacket p;p.mClientTick.get().mValue=tick;auto flags=p.mInputData.get();auto move=p.mMove.get();auto camera=p.mCameraOrientation.get();hook.run(p);check(p.mRot.get()==Vec2{17,90} && p.mInteractRotation.get()==Vec2{17,23} && p.mYHeadRot==91,"production hook restores all original rotations");check(p.mMove.get()==move&&p.mCameraOrientation.get()==camera&&p.mClientTick.get().mValue==tick,"production hook preserves movement camera tick");check(!p.mItemUseTransaction.get()&&p.mInputData.get()==flags,"production hook restores transaction and flags");};
 // Explicitly exercise the two-prime fallback by removing just the cached
 // orientation evidence. Preserve the real queue, counters and all packets.
 auto fallbackPrime=[&](std::uint64_t tick) {
     send(tick);
     check(pending && !forwarded.back().attached,"fallback prime pending");
     lastForwardedOrientation.clear();
 };
 if (argc>1 && std::string_view(argv[1])=="--coverage-only") {
     for (int fault : {0,1,2,3}) {
         reset();state.setPlacementMode(lholo::place::PlacementMode::EasyMulti);
         BlockPos const lower{0,0,0},upper{0,1,0},floor{0,-1,0};
         player.region.cells[floor]={12,false};
         DoorPlacementPlan plan{bridgeCellKey(upper),20};
         check(captureDoorNeighbors(player.region,lower,plan),"door snapshot");
         auto tx=std::make_unique<ItemUseInventoryTransaction>();
         tx->mPos=floor;tx->mFace=1;tx->mClickPos.get()={.5f,1,.5f};
         check(queueRotationPlacement(player,lower,bridgeCellKey(lower),20,0,player.inventory.items[0],
             17,90,std::move(tx),true,false,0,false,true,&plan),"door queued");
         if (fault==1) player.region.cells[upper]={13,false};
         if (fault==2) player.region.cells[{0,1,1}]={14,false};
         if (fault==3) predictionValid=false;
         send(101);send(102);send(103);
         int uses=0;for (auto const& packet:forwarded) uses+=packet.attached;
         check(uses==(fault?0:1),"only unchanged pair attaches one use");
         check(state.recentPlacementActive(bridgeCellKey(lower),clockMs)==!fault
            && state.recentPlacementActive(bridgeCellKey(upper),clockMs)==!fault,"paired reservation");
     }
     std::printf("DOOR_DELIVERY checks=%d failures=%d\n",checks,failures);
     return failures?1:0;
 }
 if (!interactiveOnly) {
 // Exercise the production proof path without fault injection. The first
 // coherent forward can authorize the next distinct tick (also for stairs).
 reset();queue();send(10);
 check(lastForwardedOrientation.valid && pending && !forwarded.back().attached,"external proof recorded");
 send(11);check(forwarded.back().attached && !pending,"external proof advances next tick");
 send(12);check(!forwarded.back().attached,"external proof cannot replay");
 for (int mode=0;mode<4;++mode) {
     reset();
     if (mode==2) {
         state.setManualMode(true);
         check(state.beginManualPress(1000,state.manualInputEpoch()),"proof manual tap");
     } else if (mode==3) state.setRangeEnabled(true);
     else state.setEnabled(true);
     check(queueRotationPlacement(player,BlockPos{0,0,0},42,20,0,player.inventory.items[0],17,180,
         std::make_unique<ItemUseInventoryTransaction>(),true,mode==1),"internal proof admission");
     send(20);
     check(!forwarded.back().attached && pending && lastForwardedOrientation.valid,"internal proof recorded");
     send(21);
     check(forwarded.back().attached && !pending && internalRotationReceipts==1
         && forwarded.back().main==Vec2{17,180} && forwarded.back().rotation==Vec2{17,180}
         && forwarded.back().head==180,"internal proof authorizes one coherent use");
     send(22);check(!forwarded.back().attached,"internal proof cannot replay");
 }
 reset();queue();fallbackPrime(10);check(!forwarded.back().attached&&pending&&pending->warmup.primes==1,"first real packet primes only");send(11);check(!forwarded.back().attached&&pending&&pending->warmup.primes==2,"second real packet primes only");send(12);check(forwarded.back().attached&&!pending,"third packet dispatches exactly once");for(auto const&f:forwarded)check(f.main==Vec2{17,180}&&f.rotation==Vec2{17,180}&&f.head==180,"all forwarded warmup/use rotations coherent");send(13);check(!forwarded.back().attached,"no replay after successful attachment");
 reset();queue();send(10);send(10);check(pending&&pending->warmup.primes==1&&!forwarded.back().attached,"same tick cannot advance warmup");fallbackPrime(9);check(pending&&pending->warmup.primes==1&&!forwarded.back().attached,"backward tick cannot advance warmup");send(11);send(12);check(forwarded.back().attached,"two fresh primes eventually dispatch");
 reset();queue();send(1);praxisFeature=false;send(2);check(!pending&&!forwarded.back().attached,"feature off cancels primed placement");
 reset();queue();send(1);praxisModifiers=false;send(2);check(!pending&&!forwarded.back().attached,"released modifier cancels primed placement");
 reset();queue();send(1);gui=true;send(2);check(!pending&&!forwarded.back().attached,"GUI cancels primed placement");
 reset();queue();send(1);player.selected=1;send(2);check(!pending&&!forwarded.back().attached,"slot change cancels primed placement");
 reset();queue();send(1);clockMs=1500;send(2);check(!pending&&!forwarded.back().attached,"expiry cancels primed placement");
 reset();queue();fallbackPrime(1);throwForward=true;send(2);check(!pending&&!forwarded.back().attached,"ambiguous failed prime is not retried");
 reset();queue();fallbackPrime(1);send(2);throwForward=true;send(3);check(!pending&&forwarded.back().attached,"ambiguous placement forward not replayed");throwForward=false;send(4);check(!forwarded.back().attached,"no duplicate transaction after exception");
 reset();queue();send(1);{PlayerAuthInputPacket p;p.mClientTick.get().mValue=2;p.mInputData.get().insert(PlayerAuthInputPacketPayload::InputData::PerformBlockActions);hook.run(p);}check(pending&&pending->warmup.primes==0&&!forwarded.back().attached,"native action ownership resets priming");fallbackPrime(3);send(4);send(5);check(forwarded.back().attached,"clean input sequence resumes safely after conflict");
 reset();queue();send(1);check(lholo_flexible_placement_v2_cancel(44,5)==QueueAccepted,"cancel removes primed request");send(2);check(!forwarded.back().attached,"canceled priming never places");

 // EasyMulti never claims the external ABI owner bit. Flexible keeps a
 // quick-tap owner alive, and an admitted request owns the rest of that hold.
 reset();state.setPlacementMode(lholo::place::PlacementMode::EasyMulti);fixtureRightButtonDown=true;
 check((lholo_flexible_placement_v2_get_status().statusBits&EasyPlaceOwnsPlacement)==0,
     "held EasyMulti leaves the external ABI available for Flexible");
 check((lholo_flexible_placement_v1_get_status()&EasyPlaceOwnsPlacement)==0,
     "v1 status observes the same EasyMulti arbitration");
 check(queueResult()==QueueAccepted,"EasyMulti admits Flexible during physical RMB");
 check(!state.easyMultiInputActive(true),
     "admitted Flexible request yields the rest of the EasyMulti hold");
 check(rotationPlacementBusy(player)&&externalRotationPlacementBusy(player),
     "EasyMulti external request owns the selected item");
 fixtureRightButtonDown=false;
 auto const quickTapStatus=lholo_flexible_placement_v2_get_status();
 check((quickTapStatus.statusBits&EasyPlaceOwnsPlacement)==0 && quickTapStatus.ownerToken==44,
     "quick tap retains external ownership instead of reporting EasyPlace");
 send(1);send(2);
 check(forwarded.back().attached&&!pending,
     "EasyMulti external request survives quick tap and forwards once");
 check((lholo_flexible_placement_v2_get_status().statusBits&EasyPlaceOwnsPlacement)==0,
     "released EasyMulti remains inactive after external forwarding");
 fixtureRightButtonDown=true;
 check(state.easyMultiInputActive(true),"the next RMB press rearms EasyMulti");

 reset();state.setPlacementMode(lholo::place::PlacementMode::EasyMulti);fixtureRightButtonDown=true;
 check(queueResult()==QueueAccepted,"held Flexible request is admitted");
 send(4);send(5);
 check(forwarded.back().attached&&!state.easyMultiInputActive(true),
     "Flexible retains arbitration after forwarding during the same hold");

 reset();state.setPlacementMode(lholo::place::PlacementMode::EasyMulti);fixtureRightButtonDown=false;
 check((lholo_flexible_placement_v2_get_status().statusBits&EasyPlaceOwnsPlacement)==0
     && queueResult()==QueueAccepted,
     "RMB-up EasyMulti is inactive and accepts a delayed quick-tap request");
 reset();state.setPlacementMode(lholo::place::PlacementMode::Easy);fixtureRightButtonDown=true;
 check((lholo_flexible_placement_v2_get_status().statusBits&EasyPlaceOwnsPlacement)!=0
     && queueResult()==QueueBusy,"ordinary Easy does not yield to Flexible");

 // EasyMulti own queued work is canceled by RMB release, not replayed later.
 reset();state.setPlacementMode(lholo::place::PlacementMode::EasyMulti);fixtureRightButtonDown=true;
 check(queueRotationPlacement(player,BlockPos{0,0,0},42,20,0,player.inventory.items[0],17,180,
     std::make_unique<ItemUseInventoryTransaction>(),true),"held EasyMulti rotation admission");
 fixtureRightButtonDown=false;
 send(40);
 check(!forwarded.back().attached&&!pending&&internalRotationReceipts==0,
     "RMB release cancels EasyMulti pending rotation before attachment");
 check(!queueRotationPlacement(player,BlockPos{0,0,0},43,20,0,player.inventory.items[0],17,90,
     std::make_unique<ItemUseInventoryTransaction>(),true),
     "RMB-up EasyMulti rejects new rotation work");
 fixtureRightButtonDown=true;
 check(queueRotationPlacement(player,BlockPos{0,0,0},44,20,0,player.inventory.items[0],17,90,
     std::make_unique<ItemUseInventoryTransaction>(),true),
     "next RMB hold rearms EasyMulti rotation work");

 auto makeNativeRequest=[&] {
     lholo::place::detail::NativeBuildRequest request{};
     request.face=0;request.slot=0;request.itemId=1;request.itemCount=1;
     request.clickX=.5F;request.clickY=.5F;request.clickZ=1.F;
     request.pitch=17.F;request.yaw=90.F;
     request.route=lholo::place::detail::NativeRotationRoute::PostOrigin;
     request.mode=static_cast<std::uint8_t>(lholo::place::PlacementMode::EasyMulti);
     request.inputEpoch=state.manualInputEpoch();
     return request;
 };
 reset();state.setPlacementMode(lholo::place::PlacementMode::EasyMulti);fixtureRightButtonDown=true;
 check(queueNativeBuild(makeNativeRequest()),"held EasyMulti native queue admission");
 check(nativeBuildBusy(player),"held EasyMulti native request is pending");
 fixtureRightButtonDown=false;
 send(41);
 check(fixtureNativeBuildCalls==0&&!nativeBuildBusy(player),
     "RMB release cancels pending EasyMulti native work before execution");
 reset();state.setPlacementMode(lholo::place::PlacementMode::EasyMulti);fixtureRightButtonDown=false;
 check(!queueNativeBuild(makeNativeRequest()),
     "RMB-up EasyMulti rejects new native work");
 }
 auto const interactiveChecksBefore=checks, interactiveFailuresBefore=failures;
 // Interactive placement uses an earlier real sneak input, exactly one
 // attached action, then the next real input releases synthetic sneak.
 auto interactiveQueue=[&] {
     state.setEnabled(true);player.region.cells[{-1,0,0}].type.interactive=true;
     check(queueRotationPlacement(player,{0,0,0},70,20,0,player.inventory.items[0],
         17,90,std::make_unique<ItemUseInventoryTransaction>(),false,false,0,true,false),
         "interactive placement admitted");
 };
 reset();interactiveQueue();send(100);
 check(pending && !forwarded.back().attached && forwarded.back().sneak
     && forwarded.back().startSneak && !forwarded.back().stopSneak,"sneak prime only");
 send(101);
 check(!pending && forwarded.back().attached && forwarded.back().sneak
     && !forwarded.back().startSneak && !forwarded.back().stopSneak,"one sneak-protected use");
 send(102);
 check(!forwarded.back().attached && !forwarded.back().sneak && forwarded.back().stopSneak,
     "restore synthetic sneak on next native input");
 send(103);check(!forwarded.back().stopSneak,"no repeated synthetic stop");
 reset();interactiveQueue();send(100);gui=true;send(101);
 check(!pending && !forwarded.back().attached && forwarded.back().stopSneak,"cancel on GUI releases sneak");
 reset();interactiveQueue();send(100);player.selected=1;send(101);
 check(!pending && !forwarded.back().attached && forwarded.back().stopSneak,"slot change releases sneak");
 reset();interactiveQueue();send(100);
 {PlayerAuthInputPacket p;p.mClientTick.get().mValue=101;
  p.mInputData.get().insert(PlayerAuthInputPacketPayload::InputData::PerformBlockActions);hook.run(p);}
 check(pending && !pending->sneakPrimeTick && !forwarded.back().attached && forwarded.back().stopSneak,
     "native action remains owned and resets sneak proof");
 send(102);check(pending && forwarded.back().startSneak && !forwarded.back().attached,"reprime after conflict");
 send(103);check(forwarded.back().attached,"fresh proof allows use");
 reset();interactiveQueue();send(100);
 {PlayerAuthInputPacket p;p.mClientTick.get().mValue=101;
  p.mInputData.get().insert(PlayerAuthInputPacketPayload::InputData::StopSneaking);hook.run(p);}
 check(!pending && !forwarded.back().attached && forwarded.back().stopSneak,"real sneak release wins");
 reset();interactiveQueue();send(100);throwForward=true;send(101);throwForward=false;send(102);
 check(!pending && forwarded.back().stopSneak && !forwarded.back().attached,"ambiguous use never replayed and releases");
 reset();interactiveQueue();
 {PlayerAuthInputPacket p;p.mClientTick.get().mValue=100;
  p.mInputData.get().insert(PlayerAuthInputPacketPayload::InputData::Sneaking);hook.run(p);
  p.mClientTick.get().mValue=101;hook.run(p);
  p.mClientTick.get().mValue=102;hook.run(p);}
 check(!pending && forwarded[forwarded.size()-2].attached
     && forwarded.back().sneak && !forwarded.back().stopSneak,"physical sneak not released by LHolo");
 reset();interactiveQueue();send(100);player.eye={100,100,100};send(101);
 check(!pending && !forwarded.back().attached && forwarded.back().stopSneak,"movement out of reach cancels and releases");
 reset();interactiveQueue();send(100);player.region.cells[{-1,0,0}].type.interactive=false;send(101);
 check(!pending && !forwarded.back().attached && forwarded.back().stopSneak,"changed support classification cancels");
 reset();interactiveQueue();send(100);player.region.cells[{0,0,0}]={35,false};send(101);
 check(!pending && !forwarded.back().attached && forwarded.back().stopSneak,"occupied destination cancels");
 reset();interactiveQueue();send(100);send(100);
 check(pending && !forwarded.back().attached,"duplicate input tick cannot deliver");
 send(101);check(!pending && forwarded.back().attached,"distinct tick permits exactly one use");
 reset();interactiveQueue();throwForward=true;send(100);throwForward=false;send(101);
 check(!pending && !forwarded.back().attached && forwarded.back().stopSneak,"ambiguous prime cancels and releases");
 reset();interactiveQueue();send(100);
 {PlayerAuthInputPacket p;p.mClientTick.get().mValue=101;
  p.mInputData.get().insert(PlayerAuthInputPacketPayload::InputData::Sneaking);
  p.mInputData.get().insert(PlayerAuthInputPacketPayload::InputData::StartSneaking);hook.run(p);}
 send(102);check(!forwarded.back().stopSneak,"user takeover of sneak never receives synthetic stop");
 reset();state.setEnabled(true);player.region.cells[{-1,0,0}].type.interactive=true;
 check(queueRotationPlacement(player,{0,0,0},71,20,0,player.inventory.items[0],
     17,180,std::make_unique<ItemUseInventoryTransaction>(),true,true,0,true),
     "interactive directional placement admitted");
 send(200);check(!forwarded.back().attached && forwarded.back().startSneak,"directional sneak prime");
 send(201);check(!forwarded.back().attached && forwarded.back().sneak,"directional rotation prime retains sneak");
 send(202);check(forwarded.back().attached && forwarded.back().sneak
     && forwarded.back().main==Vec2{17,180},"directional placement preserves rotation and sneak");
 send(203);check(forwarded.back().stopSneak && !forwarded.back().attached,"directional sneak released");
 using Flag=PlayerAuthInputPacketPayload::InputData;
 for(bool raw:{false,true}) {
     reset();interactiveQueue();send(100);
     PlayerAuthInputPacket p;p.mClientTick.get().mValue=101;
     p.mInputData.get().insert(raw?Flag::SneakReleasedRaw:Flag::StopSneaking);
     if(raw)p.mItemStackRequest=std::make_unique<int>(9);
     else p.mInputData.get().insert(Flag::PerformBlockActions);
     auto flags=p.mInputData.get();hook.run(p);
     check(!pending && p.mInputData.get()==flags && (!raw || *p.mItemStackRequest.get()==9),
         "release wins over intact native action");
     send(102);send(103);
     check(!forwarded.back().attached && !forwarded[2].startSneak,"release cannot resume placement");
 }
 for(bool after:{false,true}) {
     reset();interactiveQueue();afterSerialization=after;
     auto nested=[&](PlayerAuthInputPacket&) {
         check(rotationPlacementBusy(player),"slot remains owned during sender reentry");
         check(!queueRotationPlacement(player,{0,0,0},99,20,0,player.inventory.items[0],
             17,90,std::make_unique<ItemUseInventoryTransaction>()),"nested admission rejected");
         PlayerAuthInputPacket other;other.mClientTick.get().mValue=100;hook.run(other);
         check(!forwarded.back().stopSneak && !forwarded.back().attached,"nested input cannot release or place");
     };
     duringSend=nested;send(100);
     check(pending && forcedSneakOwner,"outer prime retains ownership");
     duringSend=nested;send(101);send(102);send(103);
     check(forwarded[3].attached && forwarded[4].stopSneak && !forwarded[5].stopSneak,
         "one outer use and one release after nested sender");
 }
 for(int mutation:{0,1,2,3}) {
     reset();interactiveQueue();
     duringSend=[&](PlayerAuthInputPacket& p){
         if(mutation==0)p.mInputData.get().mContainer.set(static_cast<unsigned>(Flag::Sneaking),false);
         if(mutation==1)p.mInputData.get().insert(Flag::StopSneaking);
         if(mutation==2)p.mInputData.get().insert(Flag::PerformBlockActions);
         if(mutation==3)++player.dimension;
     };
     PlayerAuthInputPacket p;hook.run(p);send(1235);
     check(!pending && !forwarded.back().attached && (mutation!=3 || !forwarded.back().stopSneak),
         "mutated prime cannot authorize placement or transfer release");
 }
 reset();interactiveQueue();send(100);
 {PlayerAuthInputPacket p;p.mClientTick.get().mValue=101;p.mPos.get()=player.eye={1,0,0};
  p.mInteractRotation.get()={8,-90};hook.run(p);
  check(forwarded.back().attached && forwarded.back().from==player.eye
      && forwarded.back().rotation==Vec2{8,-90},"sneak-only use follows genuine position and look");}
 reset();interactiveQueue();send(100);state.setRangeEnabled(true);send(101);
 check(!pending && forwarded.back().stopSneak && !forwarded.back().attached,"mode transition cancels and releases");
 reset();interactiveQueue();send(100);state.resetWorldSession();send(101);
 check(!pending && !forwarded.back().stopSneak,"new session never inherits release");
 reset();interactiveQueue();send(100);uninstallRotationDeliveryHook();
 check(!pending && !forcedSneakOwner && forwarded.size()==1,"synchronous teardown never fabricates a release tick");
 reset();state.setPlacementMode(lholo::place::PlacementMode::EasyMulti);interactiveQueue();send(100);pathVisible=false;send(101);
 check(!pending && forwarded.back().stopSneak && !forwarded.back().attached,"blocked multi path cancels use");
 reset();interactiveQueue();send(100);pathVisible=false;send(101);
 check(forwarded.back().attached,"ordinary explicit use does not require visibility");
 reset();state.setEnabled(true);
 check(queueRotationPlacement(player,{0,0,0},72,20,0,player.inventory.items[0],
     17,180,std::make_unique<ItemUseInventoryTransaction>(),true),"ordinary rotation accepted");
 send(100);player.eye={100,0,0};send(101);
 check(!pending && !forwarded.back().attached,"noninteractive rotation also rechecks reach");
 reset();interactiveQueue();send(100);
 {RotationAuthInputHook replacement;client.sender=&replacement;
  PlayerAuthInputPacket p;p.mClientTick.get().mValue=101;replacement.run(p);
  check(!pending && !forwarded.back().attached && !forwarded.back().stopSneak,
      "new sender inherits neither action nor release");}
 reset();state.setEnabled(true);player.region.cells[{-1,0,0}].type.interactive=true;
 check(queueRotationPlacement(player,{0,0,0},73,20,0,player.inventory.items[0],
     17,180,std::make_unique<ItemUseInventoryTransaction>(),true,true,0,true),"moving directional use admitted");
 send(100);send(101);predictionValid=false;
 {PlayerAuthInputPacket p;p.mClientTick.get().mValue=102;p.mPos.get()=player.eye={1,0,0};hook.run(p);}
 check(!pending && !forwarded.back().attached && forwarded.back().stopSneak,
     "movement invalidating exact prediction cancels and releases");
 reset();interactiveQueue();send(100);
 duringSend=[&](PlayerAuthInputPacket& p){hook.run(p);};
 send(101);check(forwarded.size()==2 && forwarded.back().attached,"same packet cannot duplicate a use");
 reset();interactiveQueue();
 check(ownsQueuedPlacement(player,{},20) && !ownsQueuedPlacement(player,{1,0,0},20),"queue claim requires exact ghost");
 player.inventory.items[0].mNetIdVariant.get()=33;
 check(!ownsQueuedPlacement(player,{},20),"replaced stack cannot claim interaction");
 reset();state.setEnabled(true);
 NativeBuildRequest native{};native.itemCount=1;native.slot=0;
 check(queueNativeBuild(native) && !queueRotationPlacement(player,{},74,20,0,player.inventory.items[0],
     17,90,std::make_unique<ItemUseInventoryTransaction>()),"pending native build excludes internal use");
 reset();interactiveQueue();check(!queueNativeBuild(native),"pending use excludes native build");
 std::printf("INTERACTIVE_DELIVERY checks=%d failures=%d; SDK boundary doubles, BDS NOT_RUN\n",
     checks-interactiveChecksBefore,failures-interactiveFailuresBefore);
 if (interactiveOnly) return failures?1:0;
 // Exercise LHolo's own EasyPlace delivery path, not only the Praxis ABI.
 // Test the fallback when a prior coherent orientation is unavailable.
 reset();state.setEnabled(true);
 check(queueRotationPlacement(player,BlockPos{0,0,0},42,20,0,player.inventory.items[0],17,180,
     std::make_unique<ItemUseInventoryTransaction>(),true),"EasyPlace off-axis admission");
 check(rotationPlacementBusy(player),"off-axis observer owns the selected item before priming");
 fallbackPrime(20);check(!forwarded.back().attached && pending && pending->warmup.primes==1,
     "off-axis observer first native tick primes without a use");
 send(21);check(!forwarded.back().attached && pending && pending->warmup.primes==2,
     "off-axis observer second native tick primes without a use");
 for(std::size_t i=forwarded.size()-2;i<forwarded.size();++i)
     check(!forwarded[i].attached && forwarded[i].main==Vec2{17,180}
         && forwarded[i].rotation==Vec2{17,180} && forwarded[i].head==180,
         "prime ticks carry the requested facing and no transaction");
 send(22);check(forwarded.back().attached && !pending && internalRotationReceipts==1
     && !rotationPlacementBusy(player),
     "third fresh native tick attaches one use with server rotation receipt");
 check(forwarded.back().main==Vec2{17,180}&&forwarded.back().rotation==Vec2{17,180}
     &&forwarded.back().head==180,
     "delivery AuthInput carries coherent main/interaction/head rotations");
 send(23);check(!forwarded.back().attached,
     "observer native use is not replayed on the next tick");
 reset();state.setEnabled(true);
 check(queueRotationPlacement(player,BlockPos{0,0,0},43,20,0,player.inventory.items[0],17,90,
     std::make_unique<ItemUseInventoryTransaction>(),true),"EasyPlace aligned admission");
 check(rotationPlacementBusy(player),"aligned observer queue owns selected item");
 check(!queueRotationPlacement(player,BlockPos{1,0,0},46,20,0,player.inventory.items[0],17,0,
     std::make_unique<ItemUseInventoryTransaction>(),true),
     "distinct observer cannot be silently admitted while first request is pending");
 fallbackPrime(30);check(!forwarded.back().attached&&pending&&pending->warmup.primes==1,
     "aligned observer still primes the first native tick");
 send(31);check(!forwarded.back().attached&&pending&&pending->warmup.primes==2,
     "aligned observer still primes the second native tick");
 send(32);check(forwarded.back().attached&&!pending&&internalRotationReceipts==1
     &&!rotationPlacementBusy(player),
     "aligned observer attaches once after two genuine facing ticks");
 send(33);check(!forwarded.back().attached,
     "already aligned observer never repeats item use");
 // Stairs must send two fresh native input ticks even if yaw looks aligned.
 reset();state.setEnabled(true);
 check(queueRotationPlacement(player,BlockPos{0,0,0},44,20,0,player.inventory.items[0],17,90,
     std::make_unique<ItemUseInventoryTransaction>(),true,true),"aligned stair queue");
 check(pending && pending->strictStair,"stair flag retained");
 fallbackPrime(40);check(!forwarded.back().attached&&pending&&pending->warmup.primes==1,
     "aligned stair first tick primes");
 send(41);check(!forwarded.back().attached&&pending&&pending->warmup.primes==2,
     "aligned stair second tick primes");
 send(42);check(forwarded.back().attached&&!pending&&internalRotationReceipts==1,
     "aligned stair third tick applies exactly once");
 send(43);check(!forwarded.back().attached,"stair request does not replay");
 reset();state.setEnabled(true);
 check(queueRotationPlacement(player,BlockPos{0,0,0},45,20,0,player.inventory.items[0],17,180,
     std::make_unique<ItemUseInventoryTransaction>(),true,true),"off-axis stair queue");
 fallbackPrime(50);send(51);
 {PlayerAuthInputPacket p;p.mClientTick.get().mValue=52;
 p.mInputData.get().insert(PlayerAuthInputPacketPayload::InputData::PerformBlockActions);hook.run(p);}
 check(pending && pending->warmup.primes==0 && !forwarded.back().attached,
     "native action resets stair primes");
 fallbackPrime(53);send(54);send(55);
 check(forwarded.back().attached && !pending && internalRotationReceipts==1,
     "stair sends after reset");
 // Interruption during the prime window must cancel, never place late.
 reset();state.setEnabled(true);
 check(queueRotationPlacement(player,BlockPos{0,0,0},48,20,0,player.inventory.items[0],17,180,
     std::make_unique<ItemUseInventoryTransaction>(),true),"interrupted priming admission");
 send(60);check(pending && pending->warmup.primes==1,"interrupted priming has one genuine tick");
 player.selected=1;send(61);
 check(!pending && !forwarded.back().attached,"slot change cancels a primed LHolo request");
 reset();state.setEnabled(true);
 check(queueRotationPlacement(player,BlockPos{0,0,0},49,20,0,player.inventory.items[0],17,180,
     std::make_unique<ItemUseInventoryTransaction>(),true),"GUI interruption admission");
 send(62);gui=true;send(63);
 check(!pending && !forwarded.back().attached,"GUI entry cancels a primed LHolo request");
 // Ordinary non-directional placement keeps the single-tick fast path.
 reset();state.setEnabled(true);
 check(queueRotationPlacement(player,BlockPos{0,0,0},47,20,0,player.inventory.items[0],17,180,
     std::make_unique<ItemUseInventoryTransaction>(),false),
     "ordinary non-directional queue admission");
 send(70);check(forwarded.back().attached && !pending && internalRotationReceipts==0,
     "ordinary non-directional placement attaches on the first native input");
 send(71);check(!forwarded.back().attached,"ordinary placement is not replayed");
 // An ordinary tick/event may already have consumed the delivery tick.
 reset();state.setEnabled(true);
 check(queueRotationPlacement(player,BlockPos{0,0,0},52,20,0,player.inventory.items[0],17,180,
     std::make_unique<ItemUseInventoryTransaction>(),true),
     "shared-budget directional queue admission");
 fallbackPrime(100);send(101);
 check(state.claimOrdinaryPlacementTick(102),
     "ordinary action claims the eventual rotation delivery tick");
 send(102);
 check(!forwarded.back().attached && !pending && internalRotationReceipts==0,
     "exhausted delivery budget sends no use and publishes no local rotation receipt");
 check(queueRotationPlacement(player,BlockPos{0,0,0},53,20,0,player.inventory.items[0],17,180,
     std::make_unique<ItemUseInventoryTransaction>(),true),
     "budget rejection releases queue ownership for a fresh request");
 fallbackPrime(103);send(104);send(105);
 check(forwarded.back().attached && !pending && internalRotationReceipts==1,
     "fresh request dispatches exactly once on a later unused game tick");
 // Manual and Range share the same directional pre-roll contract.
 reset();state.setManualMode(true);
 check(state.beginManualPress(1000,state.manualInputEpoch()),"Manual directional tap admission");
 check(queueRotationPlacement(player,BlockPos{0,0,0},50,20,0,player.inventory.items[0],17,180,
     std::make_unique<ItemUseInventoryTransaction>(),true),"Manual directional queue admission");
 fallbackPrime(90);send(91);check(pending && pending->warmup.primes==2,
     "Manual directional placement primes twice");
 send(92);check(forwarded.back().attached && !pending && internalRotationReceipts==1,
     "Manual directional placement applies once after pre-roll");
 reset();state.setRangeEnabled(true);
 check(queueRotationPlacement(player,BlockPos{0,0,0},51,20,0,player.inventory.items[0],17,180,
     std::make_unique<ItemUseInventoryTransaction>(),true),"Range directional queue admission");
 fallbackPrime(93);send(94);check(pending && pending->warmup.primes==2,
     "Range directional placement primes twice");
 send(95);check(forwarded.back().attached && !pending && internalRotationReceipts==1,
     "Range directional placement applies once after pre-roll");
 // Verify correlation across delayed forwarding with the actual hook body.
  reset();state.setEnabled(true);
  namespace timing = lholo::place::telemetry;
  auto traceRow=[](std::uint64_t serial) {
      for(auto const& row:timing::swapPhases().drain())
          if(row.serial==serial)return row;
      return timing::SwapPhaseRow{};
  };
  timing::swapPhases().begin(9001,clockMs,12,0);
  check(queueRotationPlacement(player,BlockPos{0,0,0},54,20,0,player.inventory.items[0],17,180,
      std::make_unique<ItemUseInventoryTransaction>(),true,false,9001),
      "correlated rotation admission");
  check(pending && pending->inventorySwapSerial==9001,
      "queue retains the original swap serial");
  fallbackPrime(110);send(111);
  check(traceRow(9001).at[static_cast<unsigned>(timing::SwapPhase::Send)]==0,
      "warmup does not report a send");
  clockMs=1125;send(112);
  check(forwarded.back().attached
      && traceRow(9001).at[static_cast<unsigned>(timing::SwapPhase::Send)]==1125,
      "delayed forwarding records the original request send time");
  clockMs=1175;send(113);
  check(traceRow(9001).at[static_cast<unsigned>(timing::SwapPhase::Send)]==1125,
      "unrelated input cannot overwrite the send time");
  reset();state.setEnabled(true);
  timing::swapPhases().begin(9002,clockMs,12,0);
  check(queueRotationPlacement(player,BlockPos{0,0,0},55,20,0,player.inventory.items[0],17,180,
      std::make_unique<ItemUseInventoryTransaction>(),false,false,9002),
      "ambiguous correlated forwarding admission");
  throwForward=true;send(120);
  auto const ambiguous=traceRow(9002);
  check(ambiguous.at[static_cast<unsigned>(timing::SwapPhase::Send)]==0
      && ambiguous.at[static_cast<unsigned>(timing::SwapPhase::Rejected)]==1000,
      "forwarding exception does not assert successful send");
  std::printf("ACTUAL_DELIVERY_BODY checks=%d failures=%d; SDK/network boundary doubles, real BDS test separate\n",checks,failures);return failures?1:0;
}
