// Compile the shipping picker, inventory adapter and repeat loop together.
// Only Bedrock and plugin services are doubles. No scripted hit sequence.
#include "place/FastPlacementSession.h"
#include "place/PlacementDirectionRules.h"
#include "place/NativeBuildRouting.h"
#include <map>
#include <string>
#include <cstdio>
#include <vector>
#include <compare>
#include <algorithm>
#include <cmath>
namespace fast=lholo::place::fast;
namespace detail=lholo::place::detail;
using uchar=unsigned char;
int checks{},failures{};
#define CHECK(x) do { ++checks; if (!(x)) {++failures; std::printf("FAIL %d\n",__LINE__);} } while(0)
class BlockPos { public: int x{},y{},z{}; auto operator<=>(BlockPos const&) const=default; };
struct Vec3 { float x{},y{},z{}; };
enum class GameType { Survival,Creative };
enum class HitResultType { Tile,Entity,Miss };
class HitResult {
public:
    BlockPos mBlock{};
    Vec3 mPos{};
    uchar mFacing{};
    HitResultType mType{HitResultType::Miss};
    bool mIsHitLiquid{},mIndirectHit{};
};
BlockPos neighborOf(BlockPos a,uchar f) {
    int d=f%2?1:-1;
    (f<2?a.y:f<4?a.z:a.x)+=d;
    return a;
}
auto packBlockPos(BlockPos a) {return int64_t(a.x)*1000000+a.y*1000+a.z;}
struct Block {
    unsigned mNetworkId{};
    std::string_view name{"minecraft:air"};
    bool slab{};
    bool mLiquid{};
    auto const& getMaterial() const{return *this;}
    bool canBeBuiltOver(Block const&,auto&,BlockPos,Block const&) const {return name=="minecraft:grass";}
    bool isAir() const{return !mNetworkId;}
    auto getTypeName() const{return name;}
    auto const& getBlockType() const{return *this;}
    bool isSlabBlock() const{return slab;}
    bool mayPlace(auto&,BlockPos) const{return true;}
    Block const& getPlacementBlock(LocalPlayer&,BlockPos,uchar,Vec3,int) const;
};
Block air,stone{1,"minecraft:stone"},glass{2,"minecraft:glass"},pane{3,"minecraft:glass_pane"},
    fence{4,"minecraft:oak_fence"},slab{5,"minecraft:stone_slab",true},logBlock{6,"minecraft:oak_log"};
Block grass{7,"minecraft:grass"},full{8,"minecraft:double_stone_slab",true},
    upper{9,"minecraft:stone_slab",true},vertical{10,"minecraft:oak_log"},chest{11,"minecraft:chest"},
    facing{12,"minecraft:furnace"},doorLower{13,"minecraft:oak_door"},doorUpper{14,"minecraft:oak_door"},
    bedFoot{15,"minecraft:bed"},bedHead{16,"minecraft:bed"};
bool isTwoBlockDoor(Block const& b){return b.name==doorLower.name;}
Block const& Block::getPlacementBlock(LocalPlayer&,BlockPos,uchar face,Vec3 hit,int) const {
    if (name==::slab.name) return face==0 || (face>1 && hit.y>.5f) ? upper : ::slab;
    if (name==logBlock.name) return face<2 ? vertical:logBlock;
    return *this;
}
struct Item {
    Block b{};
    int count{};
    bool protect{};
    int generation{};
    bool mUserData{};
    bool isNull() const{return !count;}
    int combinedId{};
    int getIdAux() const{return combinedId ? combinedId : int(b.mNetworkId);}
    int getAuxValue() const{return 0;}
};
struct Region {
    std::map<BlockPos,Block> blocks,ghost;
    bool blocked{};
    bool hasChunksAt(BlockPos,int,bool){return true;}
    Block const& getBlock(BlockPos a){return blocks[a];}
    Block const& getExtraBlock(BlockPos){return air;}
    bool mayPlace(Block const&,BlockPos,uchar,LocalPlayer*,bool,Vec3){return !blocked;}
};
struct ProjectionTarget {
    BlockPos cell,at;
    uchar face;
    Block const* block;
    Vec3 clickPos;
    detail::NativeOrientationClass orientationClass{};
    bool itemSpecificPrediction{};
};
struct Mode {bool get(){return true;}};
class LocalPlayer { public:
    Region world;
    Mode mGameMode;
    HitResult levelHit;
    auto const& getHitResult(){return levelHit;}
    Vec3 getEyePos(){return eye;}
    Vec3 getViewVector(float){return dir;}
    float getPickRange(){return reach;}
    std::array<Item,36> slots{};
    int selected{},rays{},uses{},swaps{},equips{},releaseAt{},physicalReleaseAt{},rejectAt{},rollbackAt{},badCount{};
    bool missingEquipment{},missingPlace{};
    float equipDrift{};
    Vec3 eye{.5f,.25f,.5f},dir{1,0,0};
    float reach{7};
    GameType game{GameType::Survival};
    std::vector<BlockPos> supports,targets;
    std::vector<unsigned> materials;
    int getRuntimeID(){return 1;}
    int getDimensionId(){return 0;}
    auto& getLevel(){return *this;}
    struct Tick {int tickID{83};};
    bool mutateEquip{},mutateReturn{},mutateSelected{},duplicate{},liquid{};
    int tick=83;
    bool sneak{};
    float yaw{};
    bool isSneaking(){return sneak;}
    Tick getCurrentTick(){return {tick};}
    auto& getDimensionBlockSource(){return world;}
    int getItemUseDuration(){return 0;}
    int getSelectedItemSlot(){return selected;}
    GameType getPlayerGameType(){return game;}
    Vec3 getRotation(){return {0,yaw,0};}
    auto& getInventory(){return *this;}
    auto& getItem(int i){return slots[i];}
    // Axis-aligned voxel traversal from the eye through exact cell boundaries.
    HitResult traceRay(float max,bool actors,bool blocks) {
        CHECK(actors && blocks);
        ++rays;
        uchar face=dir.x? (dir.x>0?4:5):dir.y?(dir.y>0?0:1):(dir.z>0?2:3);
        BlockPos cell{int(std::floor(eye.x)),int(std::floor(eye.y)),int(std::floor(eye.z))};
        float a=dir.x?eye.x:dir.y?eye.y:eye.z;
        float start=face%2?a-std::floor(a):std::floor(a)+1-a;
        for (float d=start;d<=max;d+=1) {
            cell=neighborOf(cell,face^1);
            auto const& block=world.getBlock(cell);
            if (block.isAir()) continue;
            float distance=d;
            if ((block.mNetworkId==5 && face==1) || (block.mNetworkId==9 && face==0)) distance+=.5f;
            if (distance>max) return {};
            return {cell,{eye.x+distance*dir.x,eye.y+distance*dir.y+(equips?equipDrift:0.f),eye.z+distance*dir.z},
                face,HitResultType::Tile,liquid};
        }
        return {};
    }
};
namespace lholo::place::fast {


}
struct State {
    bool gui{},hidden{},mode{true},pending{},external{},externalPending{};
    fast::U64 epoch{1};
    fast::U64 placementSessionEpoch(){return epoch;}
    bool easyMultiMode(){return mode;}
    bool enabled(){return true;}
    bool easyMultiPlacementActive(){return enabled()&&mode;}
    bool easyMultiInputActive(bool down){return down&&easyMultiPlacementActive()&&!external;}
    bool easyMultiExternalRequestActive(){return external;}
    void observeEasyMultiPhysicalInput(bool down){if(!down)external=false;}
    void noteEasyMultiExternalRequest(bool down){external=down&&easyMultiPlacementActive();}
    bool pendingInventorySwap(){return pending;}
    bool autoPlacementSuppressed(int64_t,int){return false;}
    bool rollbackCooldown{};
    fast::MaterialHistory history{};
    auto materialHistory() const { return history; }
    void recordMaterialUse(int item,fast::U64 now){history.record(item,now);}
    std::array<fast::U64,9> recent{};
    void noteHotbarSlotUsed(int i,fast::U64 now){recent.at(i)=now;}
    fast::U64 hotbarSlotUsedAt(int i){return recent.at(i);}
    bool recentPlacementActive(int64_t,int){return rollbackCooldown;}
    void recordLocalPlacement(int64_t,int,fast::U64){}
} state;
State& placementState(){return state;}
int GetTickCount64(){return 0;}
bool fixtureRightButtonDown{};
constexpr int VK_RBUTTON=0x02;
short GetAsyncKeyState(int){return fixtureRightButtonDown?-32768:0;}
namespace projection {
struct Ghost {Block* block;bool missing;};
Ghost queryProjection(LocalPlayer& p,BlockPos a){
    if (state.hidden) return {};
    auto& b=p.world.ghost[a];return {&b,!b.isAir() && p.world.getBlock(a).isAir()};
}
}
namespace structure {bool isGuiVisible(){return state.gui;}}
namespace telemetry {enum class Event {NativeLocalConfirm};void count(Event){}}
namespace ll::service {
struct Client {
    LocalPlayer* p{};
    HitResult latest;
    auto const& getLatestHitResult(){return latest;}
    bool isInGameInputEnabled(){return true;}
    bool allowPicking(){return true;}
    auto* getLocalPlayer(){return p;}
} client;
Client* getClientInstance(){return &client;}
}
void updateAimedProjectedBlockName(Block const*){}
namespace block { Item makePlacementItem(Block const& b){return {b,1};} }
bool placementPredictionMatches(Block const& b,Block const&,Block const* upperBlock=nullptr){
    return upperBlock && b.mNetworkId==13 && upperBlock->mNetworkId==14;
}
std::string serializedState(Block const& b,char const* key){
    if(b.name==logBlock.name && std::string_view(key)=="pillar_axis")return b.mNetworkId==10?"y":"x";
    if(b.name=="minecraft:end_rod" && std::string_view(key)=="facing_direction")
        return std::to_string(b.mNetworkId-20);
    if(isTwoBlockDoor(b) && std::string_view(key)=="upper_block_bit")return b.mNetworkId==13?"0":"1";
    if(b.name==bedFoot.name && std::string_view(key)=="head_piece_bit")return b.mNetworkId==15?"0":"1";
    if(b.name==bedFoot.name && std::string_view(key)=="direction")return "0";
    if (b.name==slab.name && std::string_view(key)=="minecraft:vertical_half")
        return b.mNetworkId==9?"top":"bottom";
    if (b.name==facing.name && std::string_view(key)=="facing_direction") return "3";
    return {};
}
bool coverageConnection(std::string_view){return false;}
bool coverageMatches(Block const&,Block const&){return false;}
bool isDoubleSlab(Block const& b){return b.name=="minecraft:double_stone_slab";}
bool singleForDouble(Block const& a,Block const& b){return a.name==slab.name && isDoubleSlab(b);}
bool slabPair(Block const& a,Block const& b,Item const& i){
    return a.name==slab.name && isDoubleSlab(b) && i.b.name==a.name;
}
std::pair<int,int> swapNetIdentity(Item const& i){return {1,i.generation};}
unsigned swapBlockId(Item const& i){return i.b.mNetworkId;}
int swapCount(Item const& i){return i.count;}
bool isNonBuildingHotbarItem(Item const& i){return i.protect;}
auto stackBlock(Item const& i){return &i.b;}
bool tryNativePredictedSwap(LocalPlayer& p,int src,int dst){
    ++p.swaps; ++detail::fastSend->normals;
    std::swap(p.slots[src],p.slots[dst]);
    if (p.mutateReturn) ++p.slots[src].generation;
    if (p.mutateSelected) ++p.slots[dst].generation;
    return true;
}
bool selectActualHotbarSlot(LocalPlayer& p,int slot){p.selected=slot;return true;}
bool sendEquipmentBeforeNativeBuild(LocalPlayer& p,int,Item const&){
    if (p.mutateEquip) p.world.blocks[{2,0,0}]=stone;
    ++p.equips;
    if (!p.missingEquipment) ++detail::fastSend->equips;
    return true;
}
std::vector<int> gPendingBdsStops;
auto makeNativeBuildRequest(LocalPlayer&,ProjectionTarget const&,int,Item const& i){
    detail::NativeBuildRequest r{};r.itemCount=i.count;return r;
}
namespace lholo::place::detail {
namespace native_inventory_swap {bool failed{};}
bool isInteractivePlacementSupport(Block const& b){return b.name=="minecraft:chest";}
bool isValidPlacementSupport(Region& r,BlockPos a,Block const&){return !r.getBlock(a).isAir();}
bool nativeBuildBusy(LocalPlayer&){return false;}
bool rotationPlacementBusy(LocalPlayer&){return false;}
bool externalRotationPlacementBusy(LocalPlayer&){return state.externalPending;}
enum class ManualTargetStatus {None,MissingMaterial,Ready};
ManualTargetStatus manualTargetStatusUnderCrosshair(LocalPlayer& p) {
    if (state.hidden) return ManualTargetStatus::None;
    auto statusAt=[&](BlockPos cell) {
        auto found=p.world.ghost.find(cell);
        if (found==p.world.ghost.end() || found->second.isAir()
            || !p.world.getBlock(cell).isAir()) return ManualTargetStatus::None;
        for (auto const& item:p.slots) {
            if (item.isNull()) continue;
            auto const* block=stackBlock(item);
            if (block && block->getTypeName()==found->second.getTypeName())
                return ManualTargetStatus::Ready;
        }
        return ManualTargetStatus::MissingMaterial;
    };
    Vec3 eye=p.getEyePos(),dir=p.getViewVector(1.0f);
    float length=std::sqrt(dir.x*dir.x+dir.y*dir.y+dir.z*dir.z);
    if (!(length>0.0f)) return ManualTargetStatus::None;
    dir={dir.x/length,dir.y/length,dir.z/length};
    BlockPos eyeCell{int(std::floor(eye.x)),int(std::floor(eye.y)),int(std::floor(eye.z))};
    BlockPos previous=eyeCell;
    for (int step=1;step<=int(std::ceil(p.reach*4));++step) {
        float distance=step*.25f;
        if (distance>p.reach) break;
        BlockPos cell{int(std::floor(eye.x+dir.x*distance)),
            int(std::floor(eye.y+dir.y*distance)),int(std::floor(eye.z+dir.z*distance))};
        if (cell==previous) continue;
        previous=cell;
        if (cell==eyeCell) continue;
        auto status=statusAt(cell);
        if (status!=ManualTargetStatus::None) return status;
        if (!p.world.getBlock(cell).isAir()) {
            BlockPos cameraSide{cell.x-(dir.x>0?1:dir.x<0?-1:0),
                cell.y-(dir.y>0?1:dir.y<0?-1:0),cell.z-(dir.z>0?1:dir.z<0?-1:0)};
            return statusAt(cameraSide);
        }
    }
    return ManualTargetStatus::None;
}
NativeBuildResult nativeBuildFromHit(LocalPlayer& p,NativeBuildRequest const&,HitResult const& h){
    auto a=neighborOf(h.mBlock,h.mFacing);
    auto const& live=p.world.getBlock(h.mBlock);
    bool merge=live.name==slab.name && ((h.mFacing==1 && live.mNetworkId==5)
        || (h.mFacing==0 && live.mNetworkId==9));
    if (merge || live.name==grass.name) a=h.mBlock;
    CHECK(!live.isAir() && (merge || live.name==grass.name || p.world.getBlock(a).isAir()));
    if (++p.uses==p.rejectAt) return {};
    auto& item=p.slots[p.selected];
    CHECK(item.count>0 && (merge || p.world.ghost[a].name==item.b.name || singleForDouble(item.b,p.world.ghost[a])));
    p.supports.push_back(h.mBlock); p.targets.push_back(a);
    p.materials.push_back(item.b.mNetworkId);
    if (!p.missingPlace) ++fastSend->places;
    if (p.duplicate) ++fastSend->places;
    Vec3 hit{h.mPos.x-h.mBlock.x,h.mPos.y-h.mBlock.y,h.mPos.z-h.mBlock.z};
    p.world.blocks[a]=merge ? full : item.b.getPlacementBlock(p,a,h.mFacing,hit,0);
    if (isTwoBlockDoor(item.b)) p.world.blocks[neighborOf(a,1)]=doorUpper;
    if (item.b.name==bedFoot.name) p.world.blocks[neighborOf(a,3)]=bedHead;
    if (p.game==GameType::Survival && p.uses!=p.badCount) --item.count;
    if (p.uses==p.physicalReleaseAt) fixtureRightButtonDown=false;
    if (p.uses==p.releaseAt) fast::building=false;
    if (p.uses==p.rollbackAt) p.world.blocks[a]=air;
    return {true,true,true,true};
}
}
#include "place/FastPlacementTarget.inl"
namespace projection::detail {
bool checkedVoxelRayOrigin(Vec3,Vec3,float reach){return reach>0;}
}
namespace lholo::place::detail {
bool nativeDispatchInProgress(){return false;}
namespace native_inventory_swap {bool nativeSwapEnabled(LocalPlayer&){return true;}}
}
int GetCurrentThreadId(){return 1;}
struct LHolo {
    static LHolo getInstance(){return {};}
    LHolo getSelf(){return {};}
    LHolo getLogger(){return {};}
    void debug(auto...){}
};
#include "place/FastPlacementExecutor.inl"
struct Scene {
    LocalPlayer p;
    int originals{};
    Scene(Vec3 dir={1,0,0}) {
        fastSession={};
        fast::hooksReady=true;
        ll::service::client.latest={};
        state={};
        fixtureRightButtonDown=true;
        fast::retain=false;
        fast::restriction=0;
        fast::resetPress();
        fast::building=true;
        fast::pressOwned=true;
        fast::physicalDown=true;
        ++fast::presses;
        ll::service::client.p=&p;
        p.dir=dir;
        p.slots[0]={stone,12};
        for (int i=2;i<=8;++i) {
            BlockPos a{int(dir.x*i),int(dir.y*i),int(dir.z*i)};
            if (i==8) p.world.blocks[a]=stone;
            else p.world.ghost[a]=stone;
        }
        p.reach=8;
    }
    void start() {
        auto& hit=ll::service::client.latest;
        hit=p.traceRay(p.reach,true,true);
        fast::NaturalUse first{hit.mBlock,hit.mFacing,true,[&]{
            ++originals;
            CHECK(fastSession.active);
            runFastPlacement(p);
            return detail::nativeBuildFromHit(p,{},hit).submitted;
        }};
        runFastPlacement(p,&first);
    }
};
#include "FastPreparationChecks.h"
void checkParity(){
    // Replay the same full-bar sweep with and without preceding alternating
    // material history. Only slot 3 is a one-off building material.
    for (bool remember : {false,true}) {
        Scene a;
        fast::protectedSlots=0x1f0;
        a.p.slots[0]={fence,12}; a.p.slots[1]={glass,12};
        a.p.slots[2]={pane,12}; a.p.slots[3]={chest,12};
        a.p.slots[9]={stone,12};
        for (int i : {1,2,1,2,3,0}) {
            if (remember) state.recordMaterialUse(a.p.slots[i].getIdAux(),0);
            state.noteHotbarSlotUsed(i,i+1);
        }
        a.p.world.ghost[{6,0,0}]=glass;
        a.p.world.ghost[{5,0,0}]=pane;
        a.p.world.ghost.erase({4,0,0});
        a.start();
        std::printf("full bar history=%d uses=%d swaps=%d\n",int(remember),a.p.uses,a.p.swaps);
        CHECK(a.p.uses==3 && (remember ? a.p.swaps==1 : a.p.swaps>1));
        fast::protectedSlots=0;
    }
    for (bool fresh : {false,true}) {
        Scene a;
        a.p.world.ghost.erase({6,0,0});
        a.start();
        CHECK(a.p.uses==1);
        auto const old=ll::service::client.latest;
        a.p.eye.z=1.5f;
        a.p.world.blocks[{8,0,1}]=stone;
        a.p.world.ghost[{7,0,1}]=stone;
        ++a.p.tick;
        fast::NaturalUse moved{old.mBlock,old.mFacing,false,[&]{++a.originals;return true;}};
        moved.freshPress=fresh;
        runFastPlacement(a.p,&moved);
        CHECK(a.originals==1 && moved.rebuilt==!fresh && a.p.uses==(fresh?1:2));
        CHECK(a.p.world.getBlock({7,0,1}).isAir()==fresh);
    }
    {
        Scene a;
        Block alternate=stone;
        alternate.mNetworkId=220;
        a.p.slots[0]={alternate,64};
        a.p.slots[0].combinedId=1;
        a.p.slots[3]={stone,2};
        a.p.world.ghost.erase({6,0,0});
        a.start();
        CHECK(a.p.uses==1 && a.p.selected==3 && a.p.slots[0].count==64 && a.p.slots[3].count==1);
    }
    for(unsigned face=0;face<6;++face) {
        Scene a;
        Block rod{20+face,"minecraft:end_rod"};
        a.p.slots[2]={rod,4};
        a.p.world.ghost[{7,0,0}]=rod;
        a.p.world.ghost.erase({6,0,0});
        a.start();
        CHECK(a.p.uses==int(face==4) && a.p.selected==(face==4?2:0));
    }
    { Scene a({0,0,1});a.p.slots[2]={logBlock,4};
      a.p.world.ghost[{0,0,7}]=logBlock;
      a.start();CHECK(!a.p.uses && !a.p.equips); }
    { Scene a;for(int i=0;i<9;++i) a.p.slots[i]={glass,12};
      state.noteHotbarSlotUsed(1,10);
      a.p.slots[9]={stone,9};a.start();
      CHECK(a.p.uses==6 && a.p.selected==2 && a.p.slots[1].b.name==glass.name); }
    { Scene a;for(int i=0;i<9;++i) a.p.slots[i]={glass,12};
      a.p.slots[1]={pane,3};a.p.slots[9]={stone,9};
      a.start();CHECK(a.p.uses==6 && a.p.slots[1].b.name==pane.name && a.p.selected==2); }
    { Scene a;a.p.slots[0]={glass,2};a.p.slots[4]={stone,6};fast::protectedSlots=1<<4;
      a.start();CHECK(!a.p.uses && !a.p.swaps && a.p.selected==0);
      CHECK(fast::failureAt(1)==fast::Stop::Locked);fast::protectedSlots=0; }
    { Scene a;fast::protectedSlots=511;a.p.slots[9]={stone,10};a.start();
      CHECK(!a.p.uses && !a.p.swaps && fast::failureAt(100)==fast::Stop::Locked);
      CHECK(!fast::failureAt(1600));
      fast::protectedSlots=511^(1<<5);runFastPlacement(a.p);
      CHECK(a.p.uses==6 && a.p.selected==5 && a.p.slots[0].count==12 && !fast::failureAt(100));
      fast::protectedSlots=0; }
    { Scene a;a.p.slots[0]={glass,2};a.p.slots[2]={stone,1};a.p.slots[7]={stone,10};
      fast::restoreHand=true;a.start();
      CHECK(a.p.selected==7 && a.p.equips==1 && a.p.slots[2].count==1);
      restoreFastHand(a.p);CHECK(a.p.selected==0);fast::restoreHand=false; }
    { Scene a;a.p.slots[0]={glass,2};a.p.slots[1]={stone,6};
      fast::restoreHand=true;a.start();a.p.selected=4;
      restoreFastHand(a.p);CHECK(a.p.selected==4);fast::restoreHand=false; }
    { Scene a;a.p.slots[0]={glass,2};a.p.slots[10]={stone,1};a.p.slots[25]={stone,6};
      a.start();CHECK(a.p.uses==6 && a.p.swaps==1 && a.p.slots[10].count==1); }
    { Scene a;a.p.slots[0]={glass,2};fast::failureHud=false;a.start();
      CHECK(!fast::failureAt(100));fast::failureHud=true; }
    { Scene a;a.p.slots[0]={glass,2};a.p.slots[2]={stone,7};a.p.missingEquipment=true;
      a.start();CHECK(!a.p.uses && fastSession.pendingEquipment==2);
      a.p.missingEquipment=false;runFastPlacement(a.p);
      CHECK(a.p.uses==6 && a.p.equips==2); }
    { Scene a;a.p.missingPlace=true;a.start();
      CHECK(a.p.uses==1 && fast::lastStop==fast::Stop::Uncertain && !fastSession.first); }
    for (bool door:{false,true}) for (int fault:{0,1,2,3}) {
        Scene a({0,-1,0}); auto& p=a.p;
        BlockPos cell{0,-7,0};auto other=neighborOf(cell,door?1:3);
        p.world.ghost.clear();
        p.slots[0]={door?doorLower:bedFoot,4};
        p.world.ghost[cell]=p.slots[0].b;
        if (!door) p.world.blocks[neighborOf(other,0)]=stone;
        if (fault!=1) p.world.ghost[other]=door?doorUpper:bedHead;
        if (fault==2) p.world.blocks[other]=glass;
        if (fault==3) p.world.ghost[other]=glass;
        a.start();
        CHECK(p.uses==(fault?0:1) && p.slots[0].count==(fault?4:3));
        if (!fault) CHECK(fastSession.thisTick.contains(packBlockPos(other)));
    }
    { Scene a;auto& p=a.p;p.slots[0].count=40;
      for (int i=0;i<19;++i) {
          p.eye.z=i+.5f;p.world.blocks[{8,0,i}]=stone;p.world.ghost[{7,0,i}]=stone;
          if (i==0) p.world.ghost.erase({6,0,0});
          if (i==12) ++fast::presses;
          runFastPlacement(p);
      }
      CHECK(p.uses==16 && fast::lastStop==fast::Stop::Budget);
      ++p.tick;runFastPlacement(p);CHECK(p.uses==17); }
    { Scene a;state.rollbackCooldown=true;a.start();CHECK(!a.p.uses);
      state.rollbackCooldown=false;runFastPlacement(a.p);CHECK(a.p.uses==6); }
    { Scene a;a.p.rollbackAt=1;a.start();++a.p.tick;runFastPlacement(a.p);CHECK(a.p.uses==1);
      // A full inventory refresh alone cannot replay a spent stack.
      ++fast::inventorySync;runFastPlacement(a.p);CHECK(a.p.uses==1);
      ++a.p.slots[0].count; ++a.p.tick;runFastPlacement(a.p);CHECK(a.p.uses==7); }
    { Scene a;a.p.rollbackAt=a.p.badCount=1;a.start();
      ++fast::inventorySync;++a.p.tick;runFastPlacement(a.p);CHECK(a.p.uses==1);
      a.p.rollbackAt=a.p.badCount=2;++a.p.tick;runFastPlacement(a.p);CHECK(a.p.uses==2);
      ++fast::inventorySync;a.p.tick+=5;runFastPlacement(a.p);CHECK(a.p.uses==2); }
    { Scene a;
      for (int i=0;i<9;++i) a.p.slots[i]={stone,12};
      a.p.slots[12]={glass,6};a.p.slots[13]={pane,6};
      for (int x:{7,4}) a.p.world.ghost[{x,0,0}]=glass;
      for (int x:{5,2}) a.p.world.ghost[{x,0,0}]=pane;
      a.start();
      CHECK(a.p.uses==6 && a.p.swaps==2);
    }
    { Scene a;a.p.selected=6;a.p.slots[0]={glass,4};a.p.slots[12]={stone,8};
      a.start();CHECK(a.p.uses==6 && a.p.selected==6 && a.p.equips==1); }
    for(float drift:{.03f,.5f}) {
        Scene a;
        a.p.slots[3]={slab,4};
        a.p.world.ghost[{7,0,0}]=slab;
        a.p.world.ghost.erase({6,0,0});
        a.p.equipDrift=drift;
        a.start();
        CHECK(a.p.equips==1 && a.p.uses==(drift<.25f?1:0) && a.originals==0);
    }
    for (bool upperWanted:{false,true}) {
        Scene a;auto& p=a.p;GameMode gm{p};
        auto& hit=ll::service::client.latest;
        hit=p.traceRay(8,true,true);
        hit.mPos.y=.75f; // cached upper half, live lower half
        p.slots[12]={slab,4};
        p.world.ghost[{7,0,0}]=upperWanted?upper:slab;
        p.world.ghost.erase({6,0,0});
        bool built=false;
        CHECK(routeFast(gm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,FastCall::Build,
            [](LocalPlayer&){CHECK(false);return false;},nullptr,&built));
        CHECK(built==!upperWanted && p.uses==int(!upperWanted) && p.swaps==int(!upperWanted));
    }
    for (bool wrongFace:{false,true}) {
        Scene a;auto& p=a.p;GameMode gm{p};
        auto& hit=ll::service::client.latest;
        hit=p.traceRay(8,true,true);
        hit.mPos.y+=.03f;
        if (wrongFace) hit.mFacing^=1;
        InteractionResult result{};
        CHECK(routeFast(gm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,FastCall::Use,
            [](LocalPlayer&){CHECK(false);return false;},&result));
        CHECK(result.mSuccess==!wrongFace && p.uses==(wrongFace?0:6));
    }
    { Scene a;a.p.slots[0].count=1;a.p.slots[11]={stone,5};
      a.start();CHECK(a.p.uses==6 && a.p.swaps==1 && a.p.equips==1 && !a.p.slots[0].count); }
    { Scene a;for (int i=0;i<9;++i)a.p.slots[i]={stone,6,false,100+i};
      a.p.slots[20]={glass,3,false,999};a.p.world.ghost[{6,0,0}]=glass;
      a.start();CHECK(a.p.uses==6 && a.p.swaps==1 && a.p.slots[20].generation==101
        && a.p.slots[20].count==6 && a.p.slots[1].generation==999 && a.p.slots[1].count==2); }
    for (int mode=0;mode<3;++mode) {
        Scene a;for (int i=0;i<9;++i)a.p.slots[i]={glass,2};
        a.p.slots[18]={stone,6};a.p.mutateEquip=mode==0;a.p.mutateReturn=mode==1;a.p.mutateSelected=mode==2;
        a.start();CHECK(!a.p.uses && a.p.swaps==1);
        if (mode==1 || mode==2) {
            CHECK(detail::native_inventory_swap::failed);
            runFastPlacement(a.p);CHECK(!a.p.uses);
            ++fast::inventorySync;runFastPlacement(a.p);
            CHECK(!detail::native_inventory_swap::failed && a.p.uses==6 && a.p.swaps==1);
        }
    }
    { Scene a;a.p.rollbackAt=a.p.badCount=1;a.start();
      a.p.tick+=5; ++fast::slotUpdates[1];runFastPlacement(a.p);
      CHECK(a.p.uses==1);
      ++fast::slotUpdates[0];++a.p.tick;runFastPlacement(a.p);
      CHECK(a.p.uses==2 && fastSession.attemptLimit==1);
      ++a.p.tick;runFastPlacement(a.p);CHECK(a.p.uses==4 && fastSession.attemptLimit==2);
      ++a.p.tick;runFastPlacement(a.p);CHECK(a.p.uses==7); }
    { Scene a;a.p.rollbackAt=a.p.badCount=1;a.start();
      ++fast::slotUpdates[0];++a.p.tick;runFastPlacement(a.p);CHECK(a.p.uses==1);
      a.p.rollbackAt=a.p.badCount=2;++a.p.tick;runFastPlacement(a.p);CHECK(a.p.uses==2);
      ++fast::slotUpdates[0];a.p.tick+=6;runFastPlacement(a.p);CHECK(a.p.uses==2); }
    { Scene a;a.p.rollbackAt=1;a.start();++fast::slotUpdates[0];
      a.p.tick+=5;runFastPlacement(a.p);CHECK(a.p.uses==1); }
    { Scene a;a.p.rejectAt=1;a.start();runFastPlacement(a.p);CHECK(a.p.uses==1);
      ++a.p.tick;runFastPlacement(a.p);CHECK(a.p.uses==7); }
    { Scene a;a.p.rollbackAt=1;a.start();++a.p.tick;runFastPlacement(a.p);CHECK(a.p.uses==1);
      ++a.p.slots[0].count;runFastPlacement(a.p);CHECK(a.p.uses==7); }
    { Scene a;a.start();a.p.world.blocks[{2,0,0}]=air;++a.p.slots[0].count;
      runFastPlacement(a.p);CHECK(a.p.uses==6);++a.p.tick;runFastPlacement(a.p);CHECK(a.p.uses==7); }
    { Scene a;a.p.duplicate=true;a.start();CHECK(a.p.uses==1 && fast::lastStop==fast::Stop::Uncertain); }
    for(int i=0;i<4;++i) {
        Scene a;a.p.world.ghost.erase({7,0,0});a.start();a.p.world.ghost[{7,0,0}]=stone;
        if (i==0) state.gui=true;
        if (i==1) ++state.epoch;
        if (i==2) state.mode=false;
        if (i==3) a.p.selected=2;
        runFastPlacement(a.p);CHECK(!fast::held());state.gui=false;state.mode=true;
        runFastPlacement(a.p);CHECK(!a.p.uses);
    }
    { Scene a;state.hidden=true;a.start();CHECK(!a.p.uses);state.hidden=false;
      state.pending=true;runFastPlacement(a.p);CHECK(!a.p.uses);state.pending=false;
      runFastPlacement(a.p);CHECK(a.p.uses==6); }
    { Scene a;a.p.liquid=true;a.start();CHECK(!a.p.uses); }
    { Scene a;ll::service::client.latest.mType=HitResultType::Entity;runFastPlacement(a.p);CHECK(!a.p.uses); }
    { Scene a;auto& p=a.p;GameMode gm{p};auto& hit=ll::service::client.latest;
      hit=p.traceRay(8,true,true);p.world.blocks[{4,0,0}]=glass;
      CHECK(routeFast(gm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,FastCall::Start,
          [](LocalPlayer&){CHECK(false);return false;}));CHECK(!p.uses); }
    { Scene a;a.p.world.blocks[{7,0,0}]=grass;a.start();
      CHECK(a.p.uses==6 && a.p.targets[0]==a.p.supports[0]); }
    for (auto dir:{Vec3{0,-1,0},Vec3{0,1,0}}) {
        Scene a(dir);BlockPos at{0,int(dir.y*7),0};
        a.p.world.ghost[at]=full;
        a.p.slots[0]={slab,2};a.start();
        CHECK(a.p.uses==1 && singleForDouble(a.p.world.getBlock(at),full) && a.p.slots[0].count==1);
        ++a.p.tick;runFastPlacement(a.p);
        CHECK(a.p.uses==2 && a.p.world.getBlock(at).mNetworkId==8 && !a.p.slots[0].count);
    }
    for (auto dir:{Vec3{0,-1,0},Vec3{0,1,0}}) {
        Scene a(dir);BlockPos at{0,int(dir.y*4),0};
        a.p.world.blocks[at]=dir.y<0?slab:upper;a.p.world.ghost[at]=full;a.p.world.ghost.erase(neighborOf(at,dir.y<0?1:0));
        a.p.slots[0]={slab,1};a.start();
        CHECK(a.p.uses==1 && a.p.world.blocks[at].mNetworkId==8 && !a.p.slots[0].count);
    }
    { Scene a;auto& p=a.p;GameMode gm{p};p.world.blocks[{8,0,0}]=chest;
      auto& hit=ll::service::client.latest;hit=p.traceRay(8,true,true);
      CHECK(!routeFast(gm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,FastCall::Start,
          [](LocalPlayer&){CHECK(false);return false;}));CHECK(!fast::held() && !p.uses);
      p.sneak=true;fast::building=true;++fast::presses;a.start();CHECK(p.uses==6); }
    for (int mode=0;mode<=3;++mode) {
        Scene a;fast::restriction=mode;a.start();
        CHECK(a.p.uses==(mode==2?1:6));
        a.p.eye.z=1.5f;a.p.world.blocks[{8,0,1}]=stone;a.p.world.ghost[{7,0,1}]=stone;
        auto before=a.p.uses;runFastPlacement(a.p);CHECK(a.p.uses==before+(mode!=3));
        a.p.dir={0,1,0};a.p.world.blocks[{0,3,1}]=stone;a.p.world.ghost[{0,2,1}]=stone;
        before=a.p.uses;runFastPlacement(a.p);CHECK(a.p.uses==before+(mode==0));
    }
    for(auto b:{slab,logBlock,facing}) {
        Scene a;fast::retain=true;a.p.world.ghost[{7,0,0}]=b;a.p.world.ghost.erase({6,0,0});
        a.p.slots[0]={b,4};a.start();CHECK(a.p.uses==1);
        a.p.eye.z=1.5f;a.p.world.blocks[{8,0,1}]=stone;a.p.world.ghost[{7,0,1}]=b;
        runFastPlacement(a.p);CHECK(a.p.uses==2);
        a.p.eye.z=2.5f;
        if (b.name==logBlock.name) {
            a.p.dir={0,1,0};a.p.world.blocks[{0,4,2}]=stone;a.p.world.ghost[{0,3,2}]=vertical;
        } else {
            a.p.eye.y=.75f;a.p.yaw=90;a.p.world.blocks[{8,0,2}]=stone;
            a.p.world.ghost[{7,0,2}]=b.name==slab.name?upper:b;
        }
        runFastPlacement(a.p);CHECK(a.p.uses==2);
        fast::retain=false;runFastPlacement(a.p);CHECK(a.p.uses==3);
    }
    { Scene a;auto& p=a.p;GameMode gm{p};auto& hit=ll::service::client.latest;
      hit=p.traceRay(8,true,true);fast::resetPress();
      CHECK(routeFast(gm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,FastCall::Start,
          [&](LocalPlayer&){++a.originals;return true;}));
      CHECK(!p.uses && a.originals==1 && fast::held());
      runFastPlacement(p);runFastPlacement(p);CHECK(p.uses==6 && a.originals==1);
      fast::release();++p.tick;runFastPlacement(p);CHECK(p.uses==6); }
}
int main(){
    checkParity();
    {
        Scene a;auto& client=ll::service::client;
        lholo::place::gGameTickThread=2;
        heldOpportunity(client);CHECK(!a.p.rays && !a.p.uses);
        lholo::place::gGameTickThread=1;lholo::place::gTickActive=true;
        heldOpportunity(client);CHECK(!a.p.rays && !a.p.uses);
        lholo::place::gTickActive=false;
        heldOpportunity(client);heldOpportunity(client);CHECK(a.p.uses==6 && fastSession.tick==83);
        a.p.eye.z=1.5f;a.p.world.blocks[{8,0,1}]=stone;a.p.world.ghost[{7,0,1}]=stone;
        heldOpportunity(client);CHECK(a.p.uses==7 && fastSession.tick==83);
        fast::release();int rays=a.p.rays;heldOpportunity(client);CHECK(a.p.rays==rays);
    }
    { Scene a;fast::hooksReady=false;a.start();CHECK(!a.p.uses); }
    { Scene a;a.p.slots[0].mUserData=true;a.p.slots[1]={stone,6};
      a.start();CHECK(a.p.uses==6 && a.p.slots[0].count==12 && a.p.selected==1); }
    { Scene a;a.p.slots[0]={glass,1};a.p.slots[15]={slab,4};a.p.world.ghost[{7,0,0}]=upper;
      a.start();CHECK(!a.p.uses && !a.p.swaps); }
    checkInput();
    checkHoldRouting();
    for (auto dir:{Vec3{1,0,0},Vec3{0,0,-1},Vec3{0,-1,0},Vec3{0,1,0}}) {
        Scene a(dir);a.start();
        CHECK(a.originals==1 && a.p.uses==6 && a.p.rays==8);
        CHECK(fastSession.tick==83 && fastSession.first && a.p.slots[0].count==6);
        for(size_t i=1;i<a.p.targets.size();++i) CHECK(a.p.supports[i]==a.p.targets[i-1]);
        runFastPlacement(a.p); CHECK(a.p.uses==6);
        std::printf("tick=%llu reach=%.1f dir=(%.0f,%.0f,%.0f) originals=%d uses=%d rays=%d left=%d\n",
            fastSession.tick,a.p.reach,dir.x,dir.y,dir.z,a.originals,a.p.uses,a.p.rays,a.p.slots[0].count);
    }

    {
        Scene a;
        a.p.world.ghost[{6,0,0}]=glass;
        a.p.world.ghost.erase({4,0,0});
        a.p.slots[0].count=2;
        a.p.slots[18]={glass,1};
        a.start();
        CHECK((a.p.materials==std::vector<unsigned>{1,2,1}));
        CHECK(a.p.swaps==1 && a.p.equips==2 && a.p.selected==0);
        std::printf("A/B/A swaps=%d equipment=%d uses=%d left=%d/%d/%d\n",a.p.swaps,a.p.equips,a.p.uses,
            a.p.slots[0].count,a.p.slots[1].count,a.p.slots[18].count);
        CHECK(!a.p.slots[0].count && !a.p.slots[1].count && !a.p.slots[18].count);
    }
    { Scene a;a.p.releaseAt=2;a.start();runFastPlacement(a.p);CHECK(a.p.uses==2); }
    { Scene a;a.p.physicalReleaseAt=2;a.start();CHECK(a.p.uses==2 && !fixtureRightButtonDown);
      runFastPlacement(a.p);CHECK(a.p.uses==2 && !fast::held());
      fixtureRightButtonDown=true;fast::building=true;++fast::presses;++a.p.tick;
      runFastPlacement(a.p);CHECK(a.p.uses==6); }
    { Scene a;a.p.rejectAt=3;a.start();runFastPlacement(a.p);CHECK(a.p.uses==3); }
    { Scene a;a.p.rollbackAt=2;a.start();runFastPlacement(a.p);CHECK(a.p.uses==2); }
    { Scene a;a.p.badCount=2;a.start();CHECK(a.p.uses==2); }
    { Scene a;a.p.reach=5;a.start();CHECK(a.p.uses==0); }
    { Scene a;a.p.world.blocked=true;a.start();CHECK(a.p.uses==0); }
    { Scene a;a.p.world.blocks[{3,0,0}]=glass;a.p.world.ghost.erase({2,0,0});a.start();CHECK(!a.p.uses); }
    { Scene a;a.p.game=GameType::Creative;a.start();CHECK(a.p.uses==6 && a.p.slots[0].count==12); }
    { Scene a;a.p.world.ghost[{7,0,0}]=glass;
      for(int i=0;i<9;++i)a.p.slots[i]={stone,4,true};
      a.p.slots[22]={glass,1};a.start();CHECK(!a.p.swaps && !a.p.uses); }
    for(auto b:{pane,fence,slab,logBlock}) {
        Scene a;a.p.slots[0]={b,8};
        for(auto& pair:a.p.world.ghost)pair.second=b;
        a.start();CHECK(a.p.uses==6);
        Scene wrong;wrong.p.slots[0]={b,8};++b.mNetworkId;
        wrong.p.world.ghost[{7,0,0}]=b;wrong.start();CHECK(!wrong.p.uses);
    }
    std::printf("fast production loop checks=%d failures=%d\n",checks,failures);
    return failures?1:0;
}
