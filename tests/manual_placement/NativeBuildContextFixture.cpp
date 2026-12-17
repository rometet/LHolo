// Production body extraction with explicit SDK doubles; no native/server proof.
#include "place/NativeBuildRouting.h"
#include "place/NativeBuildPolicy.h"
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <type_traits>
struct Vec2 {float x{},y{};bool operator==(Vec2 const&)const=default;};
struct Vec3 {float x{},y{},z{};bool operator==(Vec3 const&)const=default;};
struct BlockPos {int x{},y{},z{};bool operator==(BlockPos const&)const=default;};
template<class T> struct Field {T value{};T& get(){return value;}T const& get()const{return value;}Field& operator=(T const& v){value=v;return *this;}};
struct ActorRotationComponent {Field<Vec2> mRot,mRotPrev;};
struct ActorHeadRotationComponent {float mYHeadRot{},mYHeadRotO{};};
struct BuiltInActorComponents {ActorRotationComponent* mActorRotationComponent;};
struct EntityContext {
 ActorHeadRotationComponent* head{};ActorRotationComponent* body{};int reads{};
 template<class T>T* tryGetComponent(){
  ++reads;
  if constexpr(std::is_same_v<T,ActorRotationComponent>)return body;
  else return head;
 }
};
enum class HitResultType {None,Tile};
enum class HandSlot {Mainhand,Offhand};
class HitResult {public:HitResultType mType{};BlockPos mBlock{},mLiquid{};unsigned char mFacing{},mLiquidFacing{};Vec3 mPos{},mStartPos{},mRayDir{},mLiquidPos{};bool mIndirectHit{},mIsHitLiquid{};bool operator==(HitResult const&)const=default;};
struct Level {HitResult hit;HitResult& getHitResult(){return hit;}};
struct Block {bool air=true;bool isAir()const{return air;}};
struct BlockSource {Block block;Block const& getBlock(BlockPos const&){return block;}};
class GameMode;
class Player {public:
 ActorRotationComponent rotations;BuiltInActorComponents builtins{&rotations};BuiltInActorComponents* mBuiltInComponents=&builtins;
 ActorHeadRotationComponent head;EntityContext entity{&head,&rotations,0};Field<GameMode*> mGameMode;Level level;BlockSource region;
 Vec2 const& getRotation()const{return rotations.mRot.get();}EntityContext& getEntityContext(){return entity;}
 Level& getLevel(){return level;}BlockSource& getDimensionBlockSource(){return region;}
 Vec3 getEyePos()const{return {1,2,3};}Vec3 getViewVector(float)const{return {0,0,1};}
};
class GameMode {public:
 enum class BuildActionMode {None,Other};
 struct BuildContext {bool mHasBuildDirection{},mHasLastBuiltPosition{},mLastBuildBlockWasInteractive{},mLastBuildBlockAlignedPlacement{},mLastBuildBlockHadSuccessfulUse{};BlockPos mLastBuiltBlockPosition{},mBuildDirection{},mNextBuildPos{};Vec3 mInitialClickPos{};unsigned char mContinueFacing{};HandSlot mLastBuildHandSlot{};BuildActionMode mActionMode{};bool operator==(BuildContext const&)const=default;};
 Player& mPlayer;Field<BuildContext> mBuildContext;std::function<bool(BlockPos,unsigned char,HandSlot,bool)> callback;
 bool buildBlock(BlockPos const& p,unsigned char f,HandSlot h,bool tick){return callback(p,f,h,tick);}
};
#include "NativeContextBody.inc"
int checks{},failures{};
void check(bool ok,char const* name){++checks;if(!ok){++failures;std::fprintf(stderr,"FAIL %s\n",name);}}
int main(){
 using namespace lholo::place::detail;
 for(bool rotate:{false,true})for(bool hasHead:{false,true})for(bool throws:{false,true}){
  Player player;GameMode mode{player,{}, {}};player.mGameMode=&mode;
  player.mBuiltInComponents=nullptr; // Production must use checked ECS access.
  if(!rotate)player.entity.body=nullptr;
  player.rotations.mRot=Vec2{17,90};player.rotations.mRotPrev=Vec2{13,81};player.head={93,77};if(!hasHead)player.entity.head=nullptr;
  player.level.hit.mBlock={7,8,9};player.level.hit.mPos={2,3,4};player.level.hit.mIndirectHit=true;
  mode.mBuildContext.get().mHasBuildDirection=true;mode.mBuildContext.get().mLastBuiltBlockPosition={9,8,7};mode.mBuildContext.get().mActionMode=GameMode::BuildActionMode::Other;
  auto const savedHit=player.level.hit;auto const savedContext=mode.mBuildContext.get();
  NativeBuildRequest request{};request.supportX=4;request.supportY=5;request.supportZ=6;request.face=1;request.clickX=4.5f;request.clickY=6;request.clickZ=6.5f;request.pitch=-40;request.yaw=180;
  int calls=0;mode.callback=[&](BlockPos p,unsigned char f,HandSlot hand,bool tick){
   ++calls;check(nativeDispatchInProgress(),"native dispatch ownership scoped");
   check(p==BlockPos{4,5,6}&&f==1&&hand==HandSlot::Mainhand&&!tick,"native call preserves planned support face and hand");
   check(player.level.hit.mBlock==p&&player.level.hit.mPos==Vec3{4.5f,6,6.5f}&&!player.level.hit.mIndirectHit,"native call sees planned hit");
   check(!mode.mBuildContext.get().mHasBuildDirection&&mode.mBuildContext.get().mActionMode==GameMode::BuildActionMode::None,"native call receives reset build context");
   check(player.getRotation()==(rotate?Vec2{-40,180}:Vec2{17,90}),"current rotation scoped");
   check(player.rotations.mRotPrev.get()==(rotate?Vec2{-40,180}:Vec2{13,81}),"previous rotation coherent during native call");
   if(hasHead)check(player.head.mYHeadRot==(rotate?180:93)&&player.head.mYHeadRotO==(rotate?180:77),"head interpolation pair scoped");
   recordNativePlacePacket();
   if(rotate){player.rotations.mRot=Vec2{1,2};player.rotations.mRotPrev=Vec2{3,4};if(hasHead)player.head={5,6};}
   player.level.hit.mBlock={99,99,99};mode.mBuildContext.get().mHasBuildDirection=true;
   if(throws)throw std::runtime_error("supplied native fault");return true;
  };
  bool caught=false;NativeBuildResult result{};try{result=nativeBuildWithContext(player,request,rotate);}catch(std::runtime_error const&){caught=true;}
  check(caught==throws&&calls==1,"exception never replays native call");
  check(player.getRotation()==Vec2{17,90}&&player.rotations.mRotPrev.get()==Vec2{13,81},"distinct current and previous rotation restored");
  check(player.head.mYHeadRot==93&&player.head.mYHeadRotO==77,"distinct head values restored");
  check((player.entity.head!=nullptr)==hasHead,"missing head component never created");
  check(rotate ? player.entity.reads==2 : player.entity.reads==0,"nonrotating path never queries rotation components");
  check(player.level.hit==savedHit&&mode.mBuildContext.get()==savedContext,"hit and complete build context restored");
  check(!nativeDispatchInProgress()&&activeNativeSendObservation()==nullptr,"ownership and send observation restored");
  if(!throws)check(result.submitted&&result.sendObserved&&!result.localApplied,"return send and local application remain distinct");
 }
 for(bool rotate:{false,true}){
  Player missing;GameMode mode{missing,{}, {}};missing.mGameMode=&mode;
  missing.entity.body=nullptr;missing.mBuiltInComponents=nullptr;
  int calls=0;mode.callback=[&](BlockPos,unsigned char,HandSlot,bool){++calls;return true;};
  auto const hit=missing.level.hit;auto const context=mode.mBuildContext.get();
  NativeBuildRequest request{};auto const result=nativeBuildWithContext(missing,request,rotate);
  check(calls==(rotate?0:1)&&result.submitted==!rotate,"missing body rejects only rotation-required native call");
  check(missing.level.hit==hit&&mode.mBuildContext.get()==context,"missing-body path preserves hit and build context");
  check(missing.entity.reads==(rotate?1:0),"missing-body access is bounded and rotation-only");
 }
 {
  Player p; GameMode mode{p,{}, {}}; p.mGameMode=&mode;
  HitResult hit{}; hit.mType=HitResultType::Tile; hit.mStartPos={3,2,1}; hit.mRayDir={-4,-1,-2};
  NativeBuildRequest r{}; auto old=p.level.hit;
  int calls{};
  mode.callback=[&](BlockPos,unsigned char,HandSlot,bool) {
   ++calls; check(p.level.hit==hit,"actual clip preserved");
   check(nativeDispatchInProgress(),"fast native scope"); return true;
  };
  check(nativeBuildFromHit(p,r,hit).submitted,"real hit dispatch");
  check(p.level.hit==old && p.entity.reads==0 && !nativeDispatchInProgress(),"restore without rotation");
  hit.mIndirectHit=true;
  check(!nativeBuildFromHit(p,r,hit).submitted && calls==1,"reject indirect clip");
 }
 Player player;NativeBuildRequest request{};auto const result=nativeBuildWithContext(player,request,true);
 check(!result.submitted&&!result.sendObserved&&!result.localApplied,"missing game mode rejects safely");
 std::printf("NATIVE_CONTEXT_ACTUAL_BODY checks=%d failures=%d native_server=NOT_RUN\n",checks,failures);return failures?1:0;
}
