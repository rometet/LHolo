// Actual routeFast template, including nested-origin ownership.
struct GameMode { LocalPlayer& mPlayer; };
enum class HandSlot { Mainhand,Offhand };
struct InteractionResult {bool mSuccess,mSwing;};
namespace resourcepacks {
enum class Role {Projection};
struct Lease {bool enter(Role){return true;}};
Lease state(){return {};}
}
namespace app {
void invokeNativeCallback(auto run,auto){run();}
void reportNativeCallbackFailure(char const*,char const*){}
}
namespace lholo::place {
std::atomic_int gGameTickThread{1};
std::atomic_bool gTickActive{};
#include "FastOpportunity.inc"
}
using ClientInstance=ll::service::Client;
bool fastMode(){return state.mode && fast::hooksReady;}
#include "FastHeld.inc"
#include "FastRoute.inc"

void checkInput(){
    Scene a;
    fast::building=false;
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
    fast::release();
    GameMode direct{b.p};
    hit=b.p.traceRay(b.p.reach,true,true);
    InteractionResult outcome{};
    CHECK(routeFast(direct,hit.mBlock,hit.mFacing,HandSlot::Mainhand,FastCall::Use,
        [](LocalPlayer&){CHECK(false);return false;},&outcome));
    CHECK(outcome.mSuccess && b.p.swaps==1 && b.p.uses==6);
    CHECK(!fast::held());
    Scene c;
    c.p.world.ghost.erase({7,0,0});
    GameMode mismatch{c.p};
    hit=c.p.traceRay(c.p.reach,true,true);
    CHECK(routeFast(mismatch,hit.mBlock,hit.mFacing,HandSlot::Mainhand,FastCall::Start,
        [](LocalPlayer&){CHECK(false);return false;}));
    CHECK(c.p.uses==0 && !c.p.swaps);
}
