#include "place/ForwardedOrientationProof.h"
#include <cassert>
#include <limits>
#include <thread>
using lholo::place::detail::ForwardedOrientationProof;
int main() {
    ForwardedOrientationProof proof;
    int player=0, otherPlayer=0, session=0, otherSession=0, world=0, otherWorld=0;
    auto const thread=std::this_thread::get_id();
    std::thread::id otherThread{};
    assert(!proof.matches(&player,&session,&world,thread,4,8,11,20,90));
    proof.observe(&player,&session,&world,thread,4,8,10,20,-270);
    assert(proof.matches(&player,&session,&world,thread,4,8,11,20,90));
    assert(!proof.matches(&player,&session,&world,thread,4,8,10,20,90));
    assert(!proof.matches(&player,&session,&world,thread,4,8,9,20,90));
    assert(!proof.matches(&otherPlayer,&session,&world,thread,4,8,11,20,90));
    assert(!proof.matches(&player,&otherSession,&world,thread,4,8,11,20,90));
    assert(!proof.matches(&player,&session,&otherWorld,thread,4,8,11,20,90));
    assert(!proof.matches(&player,&session,&world,otherThread,4,8,11,20,90));
    assert(!proof.matches(&player,&session,&world,thread,5,8,11,20,90));
    assert(!proof.matches(&player,&session,&world,thread,4,9,11,20,90));
    assert(!proof.matches(&player,&session,&world,thread,4,8,11,20,91));
    assert(!proof.matches(&player,&session,&world,thread,4,8,11,21,90));
    assert(!proof.matches(&player,&session,&world,thread,4,8,11,20,90.05F));
    assert(!proof.matches(&player,&session,&world,thread,4,8,11,20.05F,90));
    proof.observe(&player,&session,&world,thread,4,8,12,
        std::numeric_limits<float>::quiet_NaN(),90);
    assert(!proof.matches(&player,&session,&world,thread,4,8,13,20,90));
    proof.observe(&player,&session,&world,thread,4,8,20,20,90);
    proof.clear(); // native ownership, cancellation, or forwarding failure
    assert(!proof.matches(&player,&session,&world,thread,4,8,21,20,90));
    proof.observe(&player,&session,&world,thread,4,8,22,20,90,true,31,32);
    assert(!proof.matches(&player,&session,&world,thread,4,8,23,20,90));
    assert(!proof.matches(&player,&session,&world,thread,4,8,23,20,90,true,31,33));
    assert(!proof.matches(&player,&session,&world,thread,4,8,23,20,90,true,33,32));
    assert(proof.matches(&player,&session,&world,thread,4,8,23,20,90,true,31,32));
    proof.observe(&player,&session,&world,thread,4,0,24,20,90);
    assert(!proof.matches(&player,&session,&world,thread,4,0,25,20,90));
    using lholo::place::detail::sameNativeBuildOwner;
    assert(sameNativeBuildOwner(11,11));
    assert(!sameNativeBuildOwner(11,12)); // reentrant queue in same millisecond
    assert(!sameNativeBuildOwner(0,0));
    using lholo::place::detail::coherentForwardedLook;
    assert(coherentForwardedLook(0,0,0,0,0,0,0,1));
    assert(!coherentForwardedLook(0,0,0,90,0,0,0,1));
    assert(!coherentForwardedLook(0,0,0,0,90,0,0,1));
    assert(!coherentForwardedLook(0,0,0,0,0,1,0,0));
    assert(!coherentForwardedLook(0,0,0,0,0,0,0,
        std::numeric_limits<float>::quiet_NaN()));
    using lholo::place::detail::nativeRotationReadyAfterForward;
    using lholo::place::detail::NativeRotationRoute;
    unsigned primes=0; bool wait=false;
    assert(!nativeRotationReadyAfterForward(NativeRotationRoute::FixedTwoPrime,primes,wait,false));
    assert(primes==1 && nativeRotationReadyAfterForward(NativeRotationRoute::FixedTwoPrime,primes,wait,false));
    primes=0; wait=false;
    assert(nativeRotationReadyAfterForward(NativeRotationRoute::FixedTwoPrime,primes,wait,true));
    assert(primes==0); // skip only a redundant earlier prime, not this input
    assert(!nativeRotationReadyAfterForward(NativeRotationRoute::OnePrime,primes,wait,false));
    assert(wait && nativeRotationReadyAfterForward(NativeRotationRoute::OnePrime,primes,wait,false));
    wait=false;
    assert(nativeRotationReadyAfterForward(NativeRotationRoute::OnePrime,primes,wait,true));
    assert(nativeRotationReadyAfterForward(NativeRotationRoute::PostOrigin,primes,wait,false));
}
