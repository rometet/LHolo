# Retired rotation-delivery fixture

`RotationDeliveryFixture.cpp` is retained only as historical evidence. It targets the removed single-tick/R18-R19 delivery contract and no longer compiles against the current SDK boundary and two-prime warmup implementation.

The active replacement is `../BdsRotationDeliveryFixture.cpp`, run by `../../../tools/run_bds_rotation_delivery_fixture.py`. The old `tools/run_rotation_delivery_fixture.py` command remains as a compatibility wrapper to that active fixture.

Coverage ported from the old fixture includes vertical pitch/yaw, invalid and NaN pitch rejection, native stack-request preservation, stack-request flags, wrong-thread rejection, packet restoration, ambiguous-forward no-replay, stale owner/session/material/support rejection, and strict stair delivery. Stair coverage now asserts the current genuine-two-prime behavior rather than the removed R18/R19 angle-matching shortcut. SDK and network boundaries remain doubles; this is not a live BDS acceptance test.
