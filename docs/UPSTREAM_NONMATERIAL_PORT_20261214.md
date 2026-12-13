# Selective upstream backport (2026-12-14)

Baseline: local 26.60 development commit 3754638. Do not merge upstream main wholesale.

- dc7c819459: preserve the fork's placement-item mapping and native fallbacks; validate ItemStack's count and native Item reference before reading names and stack sizes. No material-count algorithm changes.
- 871d7e6151: activate the existing stair shape comparator only for matching vanilla stair types with non-straight corners and otherwise equal native states. Native connection handling is unchanged; liquid-layer comparison remains strict.
- 24a4703870: retain the transformed arm/base association in placement snapshots; suppress missing overlay geometry only if its visible base has a proven Correct state. Do not alter correction counts, placement state or material progress. Missing/unknown/wrong bases and out-of-snapshot references retain the marker.
- 05b9a0a297 + 10009f99c6: client capture takes one ready chunk slice per tick, validates server-delivered subchunks, remaps palettes and block-entity indices, and atomically exports only when all slices have been acquired. The existing 512 MiB input-derived cap is retained. Menu status reports chunk progress. A new request or selection/world/dimension change cancels a queued capture. Entity-enabled capture still uses the complete-loaded-region route. No OreUI, single-player forced chunk loading or capture overlay HUD is included.

Material list dynamic subtraction and liquid-source-only accounting are explicitly deferred. No modification to Praxis, EasyPlace, inventory exchange, material grab, live DLLs, BDS or public GitHub.

Offline logic build: PASS; LHoloLogicTests 3,536,713 checks, 0 failures; stair shape comparison 101 checks, 0 failures. Native build and real-world game validation are separate gates.
