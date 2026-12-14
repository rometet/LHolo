# Unified material ledger (2026-12-14)

Base: 7e111b7. Branch: port/material-ledger-20261214.

- Projection correction records quantity-aware observations independently of block-state correctness. Unloaded cells retain their last observation; never-observed cells remain unknown. Origin/transform changes invalidate observations.
- A shared ledger derives whole-blueprint and visible-scope counts from immutable blueprint cells and the existing bounded correction delta history. Menu/HUD share inventory snapshots; acquisition retains its fresh inventory read and excludes unknown requirements. Item ID plus aux distinguishes material variants. Multi-cell paired materials and partial quantities are accounted for; fluid sources are counted separately from consumable inventory items.
- Menu exposes total, placed, remaining, unknown, owned and shortage; exclusions affect HUD/acquisition. The HUD/acquisition scope toggle is session-local. Multiplier applies to planned totals only. Verifier no longer performs a separate material pass. TSV/CSV/JSON use the same snapshot.
- No changes to placement executor or placement transaction logic. No deployment or push performed.

Validation: release DLL build/link passed. LHoloLogicTests 3,547,271 checks / 0 failures (includes 10,000 deterministic observation updates compared with independent full sums); LHoloMaterialsTests 214 checks PASS; LHoloMaterialJePortTests 131 checks PASS; LHoloUiTests 76,185 checks / 11,880 frames / 0 ImGui errors. The UI suite noted missing optional fonts. These are offline tests, not evidence of live Minecraft behavior.

Limitations: initial baseline and scope change/history overflow perform asynchronous recounts of blueprint cells, not additional world scans. Ledger retains one additional byte of observations per cell plus sparse pair metadata. Live native item conversions, double-slab and paired-block edge cases, BDS acquisition behavior, chunk transitions, and 1M/10M-cell real workload/FPS remain to be measured. Water/lava rows represent required sources, not one consumable bucket per cell; automatic acquisition is disabled for those rows. Keep candidate separate from the active installation until live verification.
