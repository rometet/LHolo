// Standalone portable ownership policy regression; no Minecraft/BDS dependency.
#include "place/NativeBuildRouting.h"
#include <cassert>

int main() {
    using lholo::place::detail::NativeBuildOwner;
    NativeBuildOwner owner;
    assert(owner.schedule(1, 100));
    assert(!owner.schedule(2, 200));
    assert(owner.busy(1100));
    // A delayed task has not entered the engine: expiration permits recovery.
    assert(!owner.busy(1101));
    assert(!owner.begin(1, 1101));
    assert(owner.schedule(2, 1101));
    assert(!owner.begin(1, 1102));
    assert(owner.begin(2, 1102));
    // Execution never times out, even after cancellation and a long delay.
    owner.cancelScheduled();
    assert(owner.busy(100000));
    assert(!owner.schedule(3, 100000));
    owner.complete(1);
    assert(owner.busy(100001));
    owner.complete(2);
    assert(!owner.busy(100001));
    assert(owner.schedule(3, 100001));
    owner.cancelScheduled();
    assert(!owner.begin(3, 100002));
    assert(owner.schedule(4, 100002));
    owner.complete(3); // stale callback cannot clear the newer owner
    assert(owner.busy(100003));
    assert(owner.begin(4, 100003));
    owner.complete(4);
    assert(!owner.busy(100004));
}
