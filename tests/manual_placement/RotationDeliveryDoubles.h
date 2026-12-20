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
#include "place/HotbarPolicy.h"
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
enum class MinecraftPacketIds {PlayerAuthInputPacket,InventoryTransaction,Other,PlayerEquipment};
class Packet {public:virtual ~Packet()=default;virtual MinecraftPacketIds getId()const{return MinecraftPacketIds::Other;} };
enum class ContainerID {Inventory,Other};
struct MobEquipmentPacket : Packet {
    struct Stack {int id{},mStackSize{}; int getIdAux() const {return id;}};
    Field<std::uint64_t> mRuntimeId;
    int mSlot{},mSelectedSlot{};
    ContainerID mContainerId{};
    Field<Stack> mItem;
    MinecraftPacketIds getId() const override {return MinecraftPacketIds::PlayerEquipment;}
};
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
