// Actual routeFast template, including nested-origin ownership.
struct GameMode { LocalPlayer& mPlayer; };
enum class HandSlot { Mainhand,Offhand };
struct InteractionResult {bool mSuccess,mSwing;};
namespace resourcepacks {
enum class Role {Projection};
struct Lease {bool enter(Role){return true;}};
Lease state(){return {};}
}
bool fixtureReleaseBeforeOpportunity{};
namespace app {
void invokeNativeCallback(auto run,auto){
    if (fixtureReleaseBeforeOpportunity) {
        fixtureReleaseBeforeOpportunity=false;
        fixtureRightButtonDown=false;
    }
    run();
}
void reportNativeCallbackFailure(char const*,char const*){}
}
namespace lholo::place {
std::atomic_int gGameTickThread{1};
std::atomic_bool gTickActive{};
#include "FastOpportunity.inc"
}
using ClientInstance=ll::service::Client;
bool fastMode(){return state.easyMultiPlacementActive() && fast::hooksReady;}
#include "FastHeld.inc"
#include "FastRoute.inc"

void checkInput(){
    Scene a;
    fast::resetPress();
    auto& p=a.p;
    GameMode gm{p};
    auto& hit=ll::service::client.latest;
    hit=p.traceRay(p.reach,true,true);
    int first=0;
    auto nested=[&](FastCall call) {
        return routeFast(gm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,call,
            [](LocalPlayer&){CHECK(false);return false;});
    };
    CHECK(routeFast(gm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,FastCall::Start,[&](LocalPlayer&) {
        ++first;
        CHECK(!nested(FastCall::Build));
        CHECK(!nested(FastCall::Use));
        CHECK(nested(FastCall::Use));
        CHECK(nested(FastCall::Build));
        return detail::nativeBuildFromHit(p,{},hit).submitted;
    }));
    CHECK(first==1 && p.uses==6);
    CHECK(nested(FastCall::Build) && p.uses==6);
    // New aim, same tick, same button. Floor/wall surface strokes.
    for (auto dir:{Vec3{0,-1,0},Vec3{0,0,1}}) {
        p.dir=dir;
        for (int i=0;i<3;++i) {
            p.eye.x=float(i)+10.5f;
            BlockPos at{i+10,int(dir.y*4),int(dir.z*4)};
            p.world.blocks[at]=stone;
            p.world.ghost[neighborOf(at,dir.y?1:2)]=stone;
            runFastPlacement(p);
        }
    }
    CHECK(p.uses==12 && fastSession.thisTick.size()==12);
    fast::release();
    CHECK(!fast::held());
    CHECK(nested(FastCall::Build) && p.uses==12);
    CHECK(!fast::held());

    // A direct use during start can precede a redundant build callback.
    // That build must never initiate a second use of the same hit.
    Scene reverse;
    GameMode reversed{reverse.p};
    hit=reverse.p.traceRay(8,true,true);
    CHECK(routeFast(reversed,hit.mBlock,hit.mFacing,HandSlot::Mainhand,FastCall::Start,[&](LocalPlayer&) {
        auto inner=[&](FastCall call) {
            return routeFast(reversed,hit.mBlock,hit.mFacing,HandSlot::Mainhand,call,
                [](LocalPlayer&){CHECK(false);return false;});
        };
        CHECK(!inner(FastCall::Use));
        auto result=detail::nativeBuildFromHit(reverse.p,{},hit);
        CHECK(inner(FastCall::Build) && inner(FastCall::Use));
        return result.submitted;
    }));
    CHECK(reverse.p.uses==6 && reverse.p.slots[0].count==6);

    Scene b;
    b.p.slots[0]={glass,10};
    b.p.slots[13]={stone,6};
    fast::resetPress();
    GameMode direct{b.p};
    hit=b.p.traceRay(b.p.reach,true,true);
    InteractionResult outcome{};
    CHECK(routeFast(direct,hit.mBlock,hit.mFacing,HandSlot::Mainhand,FastCall::Use,
        [](LocalPlayer&){CHECK(false);return false;},&outcome));
    CHECK(outcome.mSuccess && b.p.swaps==1 && b.p.uses==6);
    // The fixture still holds RMB, so this standalone Use starts a real hold.
    CHECK(fast::held() && fast::pressOwned);
    // A fresh ordinary block click outside the projection returns to vanilla.
    // The hook calls origin only after routeFast returns false, exactly once.
    Scene ordinary;
    ordinary.p.world.ghost.clear();
    fast::resetPress();
    GameMode ordinaryGm{ordinary.p};
    hit=ordinary.p.traceRay(ordinary.p.reach,true,true);
    int ordinaryOriginals=0;
    bool const ordinaryHandled=routeFast(ordinaryGm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,
        FastCall::Start,[&](LocalPlayer&){++ordinaryOriginals;return true;});
    if (!ordinaryHandled) ++ordinaryOriginals;
    CHECK(!ordinaryHandled);
    CHECK(ordinaryOriginals==1 && ordinary.p.uses==0 && !ordinary.p.swaps
        && !fast::held() && fast::lastStop==fast::Stop::Projection);

    // A fresh useItemOn outside the projection follows the same vanilla path.
    Scene ordinaryUse;
    ordinaryUse.p.world.ghost.clear();
    fast::resetPress();
    GameMode ordinaryUseGm{ordinaryUse.p};
    hit=ordinaryUse.p.traceRay(ordinaryUse.p.reach,true,true);
    InteractionResult ordinaryUseOutcome{};
    int ordinaryUseOriginals=0;
    bool const ordinaryUseHandled=routeFast(ordinaryUseGm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,
        FastCall::Use,[&](LocalPlayer&){++ordinaryUseOriginals;ordinaryUseOutcome={true,true};return true;},
        &ordinaryUseOutcome);
    if (!ordinaryUseHandled) { ++ordinaryUseOriginals; ordinaryUseOutcome={true,true}; }
    CHECK(!ordinaryUseHandled);
    CHECK(ordinaryUseOriginals==1 && ordinaryUseOutcome.mSuccess
        && ordinaryUse.p.uses==0 && !ordinaryUse.p.swaps && !fast::held()
        && fast::lastStop==fast::Stop::Projection);

    // An early exit before a target is claimed must not consume a fresh click.
    Scene unclaimedStart;
    unclaimedStart.p.world.ghost.clear();
    fast::resetPress();
    GameMode unclaimedStartGm{unclaimedStart.p};
    auto const callbackHit=unclaimedStart.p.traceRay(unclaimedStart.p.reach,true,true);
    ll::service::client.latest={};
    int unclaimedStartOriginals=0;
    bool const unclaimedStartHandled=routeFast(unclaimedStartGm,callbackHit.mBlock,callbackHit.mFacing,
        HandSlot::Mainhand,FastCall::Start,[&](LocalPlayer&){++unclaimedStartOriginals;return true;});
    if (!unclaimedStartHandled) ++unclaimedStartOriginals;
    CHECK(!unclaimedStartHandled);
    CHECK(unclaimedStartOriginals==1 && unclaimedStart.p.uses==0 && !fast::held());

    // Release after routeFast admits a fresh Start but before the synchronous
    // opportunity. The picker must still classify it and return it to vanilla.
    Scene quickOrdinary;
    quickOrdinary.p.world.ghost.clear();
    fast::resetPress();
    GameMode quickOrdinaryGm{quickOrdinary.p};
    hit=quickOrdinary.p.traceRay(quickOrdinary.p.reach,true,true);
    fixtureReleaseBeforeOpportunity=true;
    int quickOrdinaryOriginals=0;
    bool const quickOrdinaryHandled=routeFast(quickOrdinaryGm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,
        FastCall::Start,[&](LocalPlayer&){++quickOrdinaryOriginals;return true;});
    if (!quickOrdinaryHandled) ++quickOrdinaryOriginals;
    CHECK(!quickOrdinaryHandled);
    CHECK(quickOrdinaryOriginals==1 && quickOrdinary.p.uses==0 && !quickOrdinary.p.swaps
        && !fast::held() && fast::lastStop==fast::Stop::Projection);
    fixtureRightButtonDown=true;

    // The same release-before-opportunity quick click must also pass through Use.
    Scene quickUse;
    quickUse.p.world.ghost.clear();
    fast::resetPress();
    GameMode quickUseGm{quickUse.p};
    hit=quickUse.p.traceRay(quickUse.p.reach,true,true);
    fixtureReleaseBeforeOpportunity=true;
    InteractionResult quickUseOutcome{};
    int quickUseOriginals=0;
    bool const quickUseHandled=routeFast(quickUseGm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,
        FastCall::Use,[&](LocalPlayer&){++quickUseOriginals;quickUseOutcome={true,true};return true;},
        &quickUseOutcome);
    if (!quickUseHandled) { ++quickUseOriginals; quickUseOutcome={true,true}; }
    CHECK(!quickUseHandled);
    CHECK(quickUseOriginals==1 && quickUseOutcome.mSuccess
        && quickUse.p.uses==0 && !quickUse.p.swaps && !fast::held());
    fixtureRightButtonDown=true;

    // Fresh Build outside the projection is vanilla regardless of whether the
    // button is already released when the callback enters routeFast.
    for (bool released:{false,true}) {
        Scene ordinaryBuild;
        ordinaryBuild.p.world.ghost.clear();
        fast::resetPress();
        GameMode ordinaryBuildGm{ordinaryBuild.p};
        hit=ordinaryBuild.p.traceRay(ordinaryBuild.p.reach,true,true);
        fixtureRightButtonDown=!released;
        int ordinaryBuildOriginals=0;
        bool const ordinaryBuildHandled=routeFast(ordinaryBuildGm,hit.mBlock,hit.mFacing,
            HandSlot::Mainhand,FastCall::Build,[&](LocalPlayer&){++ordinaryBuildOriginals;return true;});
        if (!ordinaryBuildHandled) ++ordinaryBuildOriginals;
        CHECK(!ordinaryBuildHandled);
        CHECK(ordinaryBuildOriginals==1 && ordinaryBuild.p.uses==0 && !fast::held());
    }
    fixtureRightButtonDown=true;

    // An on-target click with no matching material belongs to LHolo, just as in
    // manual mode. It must not fall back and place the held item into the ghost.
    Scene missingMaterial;
    missingMaterial.p.slots[0]={glass,12};
    fast::resetPress();
    GameMode missingMaterialGm{missingMaterial.p};
    hit=missingMaterial.p.traceRay(missingMaterial.p.reach,true,true);
    int missingMaterialOriginals=0;
    bool const missingMaterialHandled=routeFast(missingMaterialGm,hit.mBlock,hit.mFacing,
        HandSlot::Mainhand,FastCall::Start,[&](LocalPlayer&){++missingMaterialOriginals;return true;});
    if (!missingMaterialHandled) ++missingMaterialOriginals;
    CHECK(missingMaterialHandled);
    CHECK(missingMaterialOriginals==0 && missingMaterial.p.uses==0);
    fast::resetPress();

    // An established LHolo hold still owns off-projection build callbacks.
    // Passing one through would let the same press place a second vanilla block.
    Scene owned;
    owned.start();
    CHECK(owned.p.uses==6 && fastSession.first);
    owned.p.eye.z=1.5f;
    owned.p.world.blocks[{8,0,1}]=stone;
    GameMode ownedGm{owned.p};
    hit=owned.p.traceRay(owned.p.reach,true,true);
    int ownedOriginals=0;
    CHECK(routeFast(ownedGm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,
        FastCall::Build,[&](LocalPlayer&){++ownedOriginals;return true;}));
    CHECK(ownedOriginals==0 && owned.p.uses==6 && fast::held()
        && fast::lastStop==fast::Stop::Projection);

    // Manual mode keeps an on-target quick tap after release. EasyMulti uses
    // the same target admission, then suppresses the released hold's stale Build.
    Scene quickProjection;
    fast::resetPress();
    GameMode quickProjectionGm{quickProjection.p};
    auto& quickProjectionHit=ll::service::client.latest;
    quickProjectionHit=quickProjection.p.traceRay(quickProjection.p.reach,true,true);
    fixtureRightButtonDown=false;
    int quickProjectionOriginals=0;
    CHECK(routeFast(quickProjectionGm,quickProjectionHit.mBlock,quickProjectionHit.mFacing,
        HandSlot::Mainhand,FastCall::Start,[&](LocalPlayer& p){
            ++quickProjectionOriginals;
            return detail::nativeBuildFromHit(p,{},quickProjectionHit).submitted;}));
    CHECK(quickProjectionOriginals==1 && quickProjection.p.uses==1);
    CHECK(routeFast(quickProjectionGm,quickProjectionHit.mBlock,quickProjectionHit.mFacing,
        HandSlot::Mainhand,FastCall::Build,[&](LocalPlayer&){++quickProjectionOriginals;return true;}));
    CHECK(quickProjectionOriginals==1 && quickProjection.p.uses==1 && !fast::held());
    fixtureRightButtonDown=true;
    quickProjectionHit=quickProjection.p.traceRay(quickProjection.p.reach,true,true);
    CHECK(routeFast(quickProjectionGm,quickProjectionHit.mBlock,quickProjectionHit.mFacing,
        HandSlot::Mainhand,FastCall::Start,[&](LocalPlayer& p){
            ++quickProjectionOriginals;
            return detail::nativeBuildFromHit(p,{},quickProjectionHit).submitted;}));
    CHECK(quickProjectionOriginals==2 && quickProjection.p.uses>1);

    // Flexible ownership and a still-pending quick tap both yield Pro Place.
    // Physical release clears only the hold latch; the next clean press rearms.
    Scene external;
    GameMode externalGm{external.p};
    auto& externalHit=ll::service::client.latest;
    externalHit=external.p.traceRay(external.p.reach,true,true);
    state.noteEasyMultiExternalRequest(true);
    int externalOriginals=0;
    CHECK(routeFast(externalGm,externalHit.mBlock,externalHit.mFacing,HandSlot::Mainhand,
        FastCall::Start,[&](LocalPlayer&){++externalOriginals;return true;}));
    CHECK(externalOriginals==0 && !fast::held() && external.p.uses==0);
    fixtureRightButtonDown=false;
    state.observeEasyMultiPhysicalInput(false);
    state.externalPending=true;
    fixtureRightButtonDown=true;
    CHECK(routeFast(externalGm,externalHit.mBlock,externalHit.mFacing,HandSlot::Mainhand,
        FastCall::Start,[&](LocalPlayer&){++externalOriginals;return true;}));
    CHECK(externalOriginals==0 && external.p.uses==0);
    state.externalPending=false;
    CHECK(routeFast(externalGm,externalHit.mBlock,externalHit.mFacing,HandSlot::Mainhand,
        FastCall::Start,[&](LocalPlayer& p){
            return detail::nativeBuildFromHit(p,{},externalHit).submitted;}));
    CHECK(external.p.uses==6);
}


void checkHoldRouting() {
    // Standalone Build/Use can be the first callback for one physical hold.
    // It must not turn into a consumed, non-executable press after one pick.
    for (auto call:{FastCall::Build,FastCall::Use}) {
        Scene scene;
        fast::resetPress();
        fixtureRightButtonDown=true;
        GameMode gm{scene.p};
        auto& hit=ll::service::client.latest;
        hit=scene.p.traceRay(scene.p.reach,true,true);
        int originals=0;
        InteractionResult outcome{};
        auto invoke=[&](LocalPlayer& p) {
            ++originals;
            return detail::nativeBuildFromHit(p,{},hit).submitted;
        };
        bool const handled=call==FastCall::Use
            ? routeFast(gm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,call,invoke,&outcome)
            : routeFast(gm,hit.mBlock,hit.mFacing,HandSlot::Mainhand,call,invoke);
        CHECK(handled && scene.p.uses>0);
        CHECK(fast::held() && fast::pressOwned);

        scene.p.eye.z=1.5f;
        scene.p.world.blocks[{8,0,1}]=stone;
        scene.p.world.ghost[{7,0,1}]=stone;
        int const before=scene.p.uses;
        ++scene.p.tick;
        heldOpportunity(ll::service::client);
        CHECK(scene.p.uses==before+1);
    }

    // stopBuildBlock is not necessarily the physical release edge.
    Scene stop;
    fast::resetPress();
    fixtureRightButtonDown=true;
    GameMode stopGm{stop.p};
    auto& stopHit=ll::service::client.latest;
    stopHit=stop.p.traceRay(stop.p.reach,true,true);
    CHECK(routeFast(stopGm,stopHit.mBlock,stopHit.mFacing,HandSlot::Mainhand,
        FastCall::Start,[&](LocalPlayer& p) {
            return detail::nativeBuildFromHit(p,{},stopHit).submitted;
        }));
    CHECK(fast::held());
    auto const generation=fast::presses.load();
    observeFastStopBuild(stopGm);
    CHECK(fast::held() && fast::physicalDown);

    stop.p.eye.z=1.5f;
    stop.p.world.blocks[{8,0,1}]=stone;
    stop.p.world.ghost[{7,0,1}]=stone;
    stopHit=stop.p.traceRay(stop.p.reach,true,true);
    ++stop.p.tick;
    CHECK(routeFast(stopGm,stopHit.mBlock,stopHit.mFacing,HandSlot::Mainhand,
        FastCall::Build,[&](LocalPlayer& p) {
            return detail::nativeBuildFromHit(p,{},stopHit).submitted;
        }));
    CHECK(fast::presses==generation && fast::held());

    fixtureRightButtonDown=false;
    observeFastStopBuild(stopGm);
    CHECK(!fast::held() && !fast::physicalDown);
    int const beforeStale=stop.p.uses;
    int staleOriginals=0;
    CHECK(routeFast(stopGm,stopHit.mBlock,stopHit.mFacing,HandSlot::Mainhand,
        FastCall::Build,[&](LocalPlayer&) {++staleOriginals;return true;}));
    CHECK(staleOriginals==0 && stop.p.uses==beforeStale);

    // Another player's stop must not corrupt the local physical input state.
    Scene other;
    fast::resetPress();
    fixtureRightButtonDown=true;
    GameMode otherGm{other.p};
    auto& otherHit=ll::service::client.latest;
    otherHit=other.p.traceRay(other.p.reach,true,true);
    CHECK(routeFast(otherGm,otherHit.mBlock,otherHit.mFacing,HandSlot::Mainhand,
        FastCall::Start,[&](LocalPlayer& p) {
            return detail::nativeBuildFromHit(p,{},otherHit).submitted;
        }));
    LocalPlayer otherPlayer;
    GameMode otherPlayerGm{otherPlayer};
    observeFastStopBuild(otherPlayerGm);
    CHECK(fast::held() && fast::physicalDown);

    // Java schematicProPlace classifies the current right-click target rather
    // than latching the first target for the whole physical press.
    Scene switched;
    switched.p.world.ghost.clear();
    fast::resetPress();
    fixtureRightButtonDown=true;
    GameMode switchedGm{switched.p};
    auto& switchedHit=ll::service::client.latest;
    switchedHit=switched.p.traceRay(switched.p.reach,true,true);
    int vanillaOriginals=0;
    bool const offTarget=routeFast(switchedGm,switchedHit.mBlock,switchedHit.mFacing,
        HandSlot::Mainhand,FastCall::Start,[&](LocalPlayer&) {++vanillaOriginals;return true;});
    if (!offTarget) ++vanillaOriginals;
    CHECK(!offTarget && vanillaOriginals==1 && !fast::held());
    switched.p.world.ghost[{7,0,0}]=stone;
    auto const beforeSwitch=fast::presses.load();
    CHECK(routeFast(switchedGm,switchedHit.mBlock,switchedHit.mFacing,
        HandSlot::Mainhand,FastCall::Start,[&](LocalPlayer& p) {
            return detail::nativeBuildFromHit(p,{},switchedHit).submitted;
        }));
    CHECK(switched.p.uses==1 && fast::presses==beforeSwitch+1);

    // A released fresh standalone callback still gets one quick-tap pick, then
    // stops. This guards the !down side of the standalone release condition.
    for (auto call:{FastCall::Build,FastCall::Use}) {
        Scene quick;
        fast::resetPress();
        fixtureRightButtonDown=false;
        GameMode quickGm{quick.p};
        auto& quickHit=ll::service::client.latest;
        quickHit=quick.p.traceRay(quick.p.reach,true,true);
        InteractionResult quickOutcome{};
        auto invoke=[&](LocalPlayer& p) {
            return detail::nativeBuildFromHit(p,{},quickHit).submitted;
        };
        bool const handled=call==FastCall::Use
            ? routeFast(quickGm,quickHit.mBlock,quickHit.mFacing,HandSlot::Mainhand,
                call,invoke,&quickOutcome)
            : routeFast(quickGm,quickHit.mBlock,quickHit.mFacing,HandSlot::Mainhand,call,invoke);
        CHECK(handled && quick.p.uses==1 && !fast::held());
    }
    fixtureRightButtonDown=true;
}
