# Changelog

## v26.60.0-sync-v1-rc.11 (Windows x64 client candidate)

- Add an optional eight-way radial menu with independent action bindings on the Hotkeys page. Hold to open and release to execute. Return to center or press Escape to cancel.
- Check reachable supports before changing slots for stairs, trapdoors, ladders and doors. Restore the original hotbar selection if a directional prediction fails.
- Allow ordinary Easy Place to aim through partial blocks when the game confirms a farther hit on the same ray.
- Share stack ranking and hotbar placement between ordinary and fast Easy Place. Keep recurring materials available during alternating builds and follow fresh hits during a continuous press.
- Resume a verified target-slot exchange immediately. Back off repeated unconfirmed requests up to 500 ms, then recover as confirmations arrive.
- Fix repeated opening of the radial menu with Tab.
- Speed up client-only material grabbing by ranking compatible source stacks and combining independent materials in one request. Continue on a verified game-thread response once the live counts and stack IDs match. Keep the tick fallback for deferred responses.
- Preserve pending high-speed placement checks across inventory refreshes and limit retries to verified unspent attempts.

## v26.60.0-sync-v1-rc.10 (Windows x64 client candidate)

- Count each double slab as two matching slabs. Include an existing half in progress and use the exposed face to complete the pair.
- Match leaf items by species, ignore decay flags during placement and correct the projected spruce tint.
- Check supports before switching to stairs, trapdoors or doors. Queue verified stable orientations earlier and cancel stale equipment plans.
- Improve stack selection in Range mode, preserve custom stacks during automatic replacement and show placement hints in ordinary Easy Place.

## v26.60.0-sync-v1-rc.9 (Windows x64 client candidate)

- Restore rc.6 material grouping by block name and owned counts by item ID for the list, HUD and material acquisition.
- Easy Place checks eligible blocks before switching, announces refills of the selected slot, and drops stale targets. Both modes share hotbar replacement priorities and recent use history.
- Adapt inventory retry timing to observed responses. Fast Easy Place can retry an unspent placement once after a matching slot update.
- Require real support and a compatible face for logs and end rods. Unsupported orientations are skipped.

## v26.60.0-sync-v1-rc.8 (Windows x64 client candidate)

- Protect individual hotbar slots from placement assistance. Fast Easy Place can restore the starting slot on release and prefers larger matching stacks and duplicate eviction.
- Show temporary fast placement failure hints on the projection HUD.
- Optionally advance a single or cumulative layer after an incomplete view remains complete for 650 ms. Manual changes, hidden projections, all-layer and material views do not trigger advancement.

## v26.60.0-sync-v1-rc.7 (Windows x64 client candidate)

- Keep recently used materials on a full hotbar, refill the selected empty slot and recheck the live hit when the cursor moves on the same face.
- Fast Easy Place shares a 16-attempt safety limit across callbacks per game tick. Check equipment identity and local placement evidence, respect rollback cooldowns and re-evaluate uncertain attempts after inventory resynchronization.
- Support paired doors and beds when both projected cells and the native prediction agree. Keep physical button release and Praxis Flexible ownership checks.
- Include the post-rc.6 material icons, inventory counting, export and chunked capture updates. Restore menu, material, resource reload and rotation regression builds.
- Client only. No Sync server update.

## v26.60.0-sync-v1-rc.6 (release candidate) — 26.60 candidate (2026-12-10)

- Promote native Legacy inventory exchange to the normal Easy/EasyMulti path, preserving local verification, ownership guards and the configured placement cap. No QA flag is required.

- Consolidated key assignments in a dedicated page and redesigned the two-pane menu.
- Projection-file controls precede schematic-file browsing; placement and building controls share a page.
- Material list: separate required/owned/missing columns, search and shortage ordering; search does not change export scope. Verification and HUD/creation/render pages have clearer controls.
- Includes the prior development work on native placement, projection rotation, Pick Block and container preview. Native-placement QA routes remain explicitly opt-in and are not a release default.

This is an unreleased source candidate; offline tests do not establish full gameplay acceptance.

## Unreleased - 2026-12-03 event-driven inventory resume

- Continue ordinary Easy Place from the actual applied inventory after-image instead of waiting for the next `LocalPlayer::tickWorld`. The existing post-origin `InventorySlotPacket`/`InventoryContentPacket` handlers now observe the player inventory after `origin()` applied the packet, then re-read the live receipt, slot identities/counts, owner runtime id, dimension, mode and exact aimed cell/runtime id. A received packet is never itself treated as proof; a partial source-only image, a duplicate packet, a stale/late packet, a mode/world/aim change or a non-current serial cancels the continuation. The same ordinary-Easy dispatch pipeline then revalidates reach, support, projection, rotation ownership, the 40 ms send floor, the 500 ms cell lock and the one-action budget. Range/Manual/Fast Easy keep the original next-tick fallback.
- The continuation ticket is value-only (serial, source/target slots, incoming identity/count, issue/expiry times, dimension, mode, player runtime id, aim cell/runtime id) and is stored with the pending receipt. A new exchange supersedes it; world/mode resets clear it. At most one client-thread request is coalesced. The handler records the tick thread and refuses an immediate native dispatch from any other thread or while a tick is executing; such a request is consumed by the next safe tick. The event path never starts another inventory exchange from inside packet handling.
- A fully applied two-slot after-image that is already visible when `sendInventorySwap` returns continues the same ordinary-Easy tick. Equal-timestamp apply is accepted; target-only evidence is still limited to the ordinary-Easy policy already established in the prior fix.
- Add `inventory-resume-attempted/ready/canceled/fallback/synchronous` counters and a local issue-to-opportunity latency histogram to `EASYPLACE_R16_PERF`. These are local scheduling observations, not server acknowledgement or live-device proof.
- Offline production-extracted fixture: 3,672 checks / 0 failures (17 new event checks; prior 3,655-check suite preserved). `LHoloLogicTests`: 3,534,220 checks / 0 failures. The event case dispatches at +75 ms in the fixture instead of waiting for the 20 Hz tick at +100 ms; synchronous apply dispatches at +0 ms. Live BDS/server acceptance and real-device latency remain NOT_RUN.

## Unreleased - 2026-12-02 inventory exchange resume

- Stop charging the backpack exchange's 200 ms retry floor after the exchange has actually completed. The pending-swap receipt is now reconciled on every active placement tick, not only when the next material requests another exchange. A completed exchange whose incoming stack had already been used up (or whose evicted source stack had been moved) could no longer match either after-image by the time the next material was requested, so the stale floor delayed that exchange by up to 200 ms even though the exchange itself had completed. Clearing the receipt now clears its scheduling floor as one unit. A genuinely in-flight or rejected request still returns `Waiting` and keeps the bounded 200 ms retry floor; the before/after-image proof, the server-synchronized `NormalTransaction`, the 40 ms send floor, the 500 ms cell lock and every placement-safety gate are unchanged.
- Offline production-extracted fixture (inventory-echo model, NOT BDS/server evidence): 3,655 checks / 0 failures. The new regression fails 2 checks on base `9b876be` and passes with this change. Live device latency and server acceptance remain NOT_RUN.

## Unreleased - 2026-11-29 quality gate (review round 8, narrow scope)

- Reduce the time between the crosshair acquiring an eligible visible projected block and the actual held-item change for ordinary Easy Place, independently of placement dispatch. The aimed material is now selected at the first eligible 20 Hz game tick, before the 40 ms global send floor, the 100 ms failed-orientation retry cache and the expensive orientation plan; sidewalk/stairs-style planning and a rejected plan no longer leave the previous material in hand. Placement itself, its one-per-tick legacy ItemUse transaction, reach, visibility, rotation queues, the 500 ms cell lock and the 40 ms floor are unchanged.
- Start the same server-authoritative backpack exchange at that first aim tick (possibly during the send floor), with the existing 200 ms retry floor, before-image receipt and target-after-image confirmation. The item is still not placeable until the local authoritative after-image is observed; no stack is fabricated, mutated or spent client-side.
- Announce a pre-selected slot to the server with the existing `MobEquipment` packet on the dispatch tick (still before the legacy placement), including an empty destination slot selected during a backpack exchange once its after-image arrives. Re-read the real 36-slot inventory immediately before dispatch; a moved, consumed or same-slot material-variant (aux) change aborts the placement (`aim-stack-stale`) instead of naming a stale slot or plan.
- Honour deliberate manual input: an external hotbar change for the same aimed cell suppresses further auto-selection, exchange and placement until the player selects the required material, aims at a new cell, or looks away and back. Mode changes and world/dimension resets clear the transient aim decision, with a generation guard so a concurrent reset cannot be overwritten by a stale game-tick write. Queued native rotation ownership still freezes the selected stack, and GUI/pause/input-disabled states still perform no selection.
- Add a rate-limited diagnostic to the existing 5-second `EASYPLACE_R16_PERF` line: `aimSel`, `aimSwap`, `aimUser`, `aimEquip`, `aimStale` and a 5-bucket `aimSelMs` histogram. These are local 20 Hz selected-slot observations, not server acceptance or proof of real-device latency.
- Offline production-extracted fixture (inventory-echo model, NOT BDS/server evidence): send-floor aim->selected p50/p95 0/0 ms (round-7 baseline 50/50), failed-plan aim->selected 0/0 ms (baseline 100/100), backpack request->receipt 100 ms with receipt->select and select->dispatch 0 ms; the baseline requested at 50 ms and selected at 150 ms. 3,398 fixture checks / 0 failures; the same harness on the round-7 baseline reports 18 failures. Live device QA remains deferred to the user.

## Unreleased - 2026-11-29 quality gate (review round 7, narrow scope)

- Speed up ordinary Easy Place material switching without changing cadence, reach, prediction or the proven legacy dispatch. When a backpack material must be exchanged into a completely full hotbar, ordinary Easy now evicts, in order, a duplicate building stack (no distinct material is lost) or the least recently used non-selected building stack instead of always overwriting the held slot. The item definition is consulted so a unique tool, weapon, armor, food, bucket, projectile or utility stack is never pushed into the backpack while a building stack can be reused; an all-tool bar falls back to the old held-slot behaviour. Alternating two materials therefore stops swapping them back and forth through one slot. The transient recency table is world/session state and is cleared with the pending receipts and other transient placement state on a world/dimension reset; it is never persisted.
- Ordinary Easy may confirm a pending inventory exchange from the target hotbar after-image alone: before the request that slot could not hold the requested material (the material finder would have used that hotbar stack instead of requesting an exchange). Moving the evicted stack out of the backpack source therefore no longer forces the full 200 ms retry wait when the next aimed material still needs an exchange. Range, Manual and Fast Easy keep the stricter two-slot proof. Unconfirmed or rejected exchanges still retry no faster than the existing 200 ms floor in all modes.
- Keep Fast Easy, Range and Manual on their previous selected-slot fallback: the new full-bar target policy is used only by ordinary Easy Place. Selection/equipment ordering, one placement per tick, orientation, reach, the no-far-placement rule, server-authoritative inventory and Pick Block are unchanged.
- Offline production-extracted fixture measurement (inventory-echo model, NOT server/BDS evidence) for 8 alternating full-hotbar targets: swaps 7 -> 1 and target-to-dispatch ticks 15 -> 9; two alternating backpack-only materials: swaps 8 -> 2 and ticks 16 -> 10. Empty-hotbar, slow-echo, rejection/recovery, depleted-stack and tool-preservation cases pass. The echo model validates before-images and rejects a stale resend instead of applying it twice. Live device QA remains deferred to the user.

## Unreleased - 2026-11-28 quality gate (review round 6, narrow scope)

- Repair creative projection Pick Block for an item absent from the entire inventory. After the native `LocalPlayer::pickBlock` call and the existing hotbar/backpack fallbacks, a genuinely Creative player now acquires the resolved block item through the game's documented `Player::addAndRefresh` path (`Player::add` plus `Mob::refreshInventory` -> `Player::sendInventory(true)`), the same native full-inventory sync the engine uses after ordinary block picking. No ItemStack is fabricated and no inventory packet is handcrafted.
- Verify the acquisition from the real 36-slot inventory instead of the add return value: exactly one matching item must appear. The acquisition branch aborts before adding if any match already exists, so a partial stack is never merged into; the pure decision matrix also classifies a +1 growth as verified for completeness. A no-op logs `PICKBLOCK_ACQUIRE_FAILED reason=no-op`; a loss, duplication, or change without a successful add logs `reason=unexpected` and is never selected or reported as success. Successful acquisition selects the hotbar slot, or uses the existing server-synced backpack swap, and logs `PICKBLOCK_ACQUIRE`/`PICKBLOCK_ACQUIRE_SELECT`/`PICKBLOCK_ACQUIRE_SWAP`.
- Preserve ordinary Easy Place, Fast Easy, Range, Manual, native selection, placement dispatch/cadence, scan/reach, settings/keys and all projection/render/edit/sync behavior. `src/place/PlacementExecutor.cpp` is byte-identical to baseline `3f87666`.

## Unreleased - 2026-11-28 quality gate (review round 5, narrow scope)

- Restore the proven ordinary Easy Place dispatch: one server-authoritative ItemUse transaction per visible crosshair cell, with the verified `PlayerInventory::selectSlot` selection and one explicit selected-equipment notification in the SAME tick. Round 4's native `GameMode::buildBlock` route is retained only for the explicit Fast Easy mode. Live round-4 counters showed 11 of 15 native attempts returning false; ordinary placement no longer waits on a rejected native call, and a material switch no longer costs an extra deferred tick.
- Pick Block now reconciles the real inventory after the native `LocalPlayer::pickBlock` call instead of treating a normal return as success. If the native call produced no visible change, a matching stack already in the hotbar is selected through `PlayerInventory::selectSlot`; a matching backpack stack is requested into the hotbar through the existing server-synced exchange; otherwise the outcome is logged as `PICKBLOCK_UNSUPPORTED` and no item is fabricated. New `PICKBLOCK_INVENTORY` before/after diagnostics record the selected slot, held/wanted item, matching hotbar/backpack slots, item counts and the native-change decision.
- Preserve Fast Easy multi-placement, Range, Manual, placement persistence/mode keys, projection rendering/editing/sync and all other functions. No new setting, hotkey slot, wire-protocol, settings-schema, or out-of-scope feature change.

## Unreleased - 2026-11-28 quality gate (review round 4)

- Fix the creative projection Pick Block crash path: the window procedure no longer resolves a world/player/HitResult or calls `LocalPlayer::pickBlock` itself. It records one physical middle-button edge; the proven `LocalPlayer` simulation tick revalidates the same window, session, creative/local-player state and visible crosshair ghost before one native pick. The real middle click is never consumed, so vanilla input is preserved for every ineligible press.
- Pin the native pick to a strongly owned, region-scoped snapshot of the projection view. The immutable lookup and every `Block` pointer stay alive across the call, and a different `BlockSource` on the same thread cannot observe the projected ghost (no server-validation bypass). Pre/native/post diagnostics now report the cell, block, face, thread ids, selected slot, ghost-read count and explicit rejection reason; a returned call that never read the ghost is logged as `PICKBLOCK_NOSUB` instead of being treated as success.
- Restore ordinary Easy Place responsiveness: a supported opaque block with a real support now uses the same single native `GameMode::buildBlock` placement as Fast Easy instead of an unpredicted legacy ItemUse transaction. The client world advances immediately instead of waiting for a server round trip plus the 500 ms cell lock. Ordinary Easy still places at most one block per tick and never scans a floor band or hidden column. (Superseded by round 5: live counters showed the native call frequently returning false, so ordinary Easy Place is back on the explicit ItemUse transaction; the native route remains Fast Easy only.)
- Avoid redundant inventory exchanges: a compatible stack already in the hotbar is preferred over an exact-identity backpack stack, a completed backpack swap whose incoming stack was already used is recognized instead of holding the full 200 ms retry floor, and hotbar preselection uses the verified `PlayerInventory::selectSlot` path.
- No new setting, hotkey slot, wire-protocol or settings-schema change.

## Unreleased - 2026-11-28 quality gate (review round 3)

- Restore ordinary Easy Place to one visible crosshair target and one legal native placement per tick/action. Ordinary Easy no longer scans a floor band or a hidden column, and no longer honors `easyPlaceMaxPerTick`/`easyPlaceColumnDepth`; old configs therefore migrate to the conservative behavior without an automatic escalation.
- Add an explicit Fast Easy Place (multi-placement) mode, disabled by default, with its own forced-exclusive checkbox, direct key, and persisted hotkey. Only this mode may use the multi-send cap, floor-band scan and hidden-column expansion; reach, native prediction, material, queue and authorization checks are unchanged.
- Validate floor/column candidates with the same reach and visible-face checks as ordinary placement, so a target hidden behind an unrelated solid block is rejected.
- Persist the selected assisted-placement mode (Easy/Fast Easy/Range/Manual) and restore it after restart, reconnect and world/dimension changes while clearing the previous world's placement queues, caches and aimed target first.
- Add independent, assignable Easy Place, Fast Easy Place and Range Place toggle hotkeys alongside the existing Manual Place toggle; all four routes remain exclusive. Older `toggleEasyHotkey`/`toggleRangeHotkey` bindings are read as fallbacks.
- Remove the experimental-consent gate from normal assisted-placement toggles. Authorization and placement-safety checks are unchanged; material grab (chests) keeps its explicit experimental consent.
- Replace the fixed Alt+wheel projection-offset gesture with a configurable modifier chord on the Projection page. Alt stays mandatory (choose Alt, Ctrl+Alt, Alt+Shift or Ctrl+Alt+Shift) so the wheel is never stolen from sprint/sneak scrolling; Alt is the only modifier claimed at key-down.
- ~~Put bind/reset/clear controls for every applicable action directly on its feature page.~~ Superseded on 2026-12-09: every editable key and both gesture modifiers are configured only on the Hotkeys page. Feature pages keep read-only shortcut reminders, their enable switches and the material-grab consent gate. Same slots, defaults, persistence, conflicts, capture rules and reserved keys; no key value changes by opening a page.
- Show every hotkey collision (not only direct menu routes), cancel a pending rebind when the menu closes or focus is lost, and never render a raw VK number as a key name (layout-aware names, including JIS keys, with a localized unknown-key fallback).
- Report why a selected placement mode is currently inactive (no projection loaded or placement hooks unavailable).
- Add a creative-only contextual Pick Block: while a projection is displayed, one ordinary middle click on a visible projected ghost resolves that one cell through the existing crosshair ray and calls the native `LocalPlayer::pickBlock` under the projection's virtual-world scope. The game selects an existing hotbar item or performs its normal creative acquisition/server validation; real blocks, entities, Survival/Adventure, GUI/capture, hotkey-owned middle clicks and unsupported blocks keep vanilla behavior. No setting is added and no item is created client-side.
- Localize the remaining material-grab and load-at-origin controls and update the operation guide and settings documentation.

## Unreleased - Integrated Sync V1 26.60 port (review only)

- Port optional LHolo client/server shared-schematic synchronization to the Bedrock 1.26.60.05 and LeviLamina 26.60.0 SDKs; keep the normal client-only mode available.
- Preserve the 26.60 client render, multi-region, and Easy Place work from main. Runtime multiplayer verification on 26.60 is still required.


## v26.60.0-port.6 - 2026-11-10

- Port upstream correction state and bounded comparison work with bulk world events, stable progress counts and section-scoped snapshots.
- Stream projection mesh residency and preserve large-schematic rendering when moving away and back.
- Fix single-layer model, liquid and comparison face visibility, including face culling at section boundaries.
- Fast layer switching: retain transformed palette and native block-actor ownership, rebuild changed/adjacent sections, refresh newly exposed correction sections, and hide stale meshes until upload.
- Keep existing water, lava, glass transparency and Praxis integration behavior.
- Target Minecraft Bedrock Windows 1.26.60.05 with LeviLamina Client 26.60.0. Release tests and user in-game coverage are specific to this environment.
- Earlier stable release v26.60.0-port.5 remains available.

## Unreleased — upstream verifier state fixes (2026-11-02)

- Port four narrowly scoped upstream comparison fixes for scaffolding stability markers, daylight detector output, leaf persistence/update bits, and native door/trapdoor property gating.
- Preserve the fork's existing door-direction comparison, independent waterlogged checks, and all render/placement paths. No upstream UI or performance scheduler changes.
- Backports: MarmieQi/LHolo `f43114f`, `aa92e8b`, `89e9d2d` (leaves only), `b0e41e5` (door/trapdoor guards only).

## v26.51.2-ja.12-rc.1 — 2026-10-26

- Moved client-only silent schematic material grabbing into the Experimental menu with a translated ON/OFF switch and the existing experimental-consent gate.
- The preference saves to the ordinary LHolo settings file and applies without restarting; ON means no-GUI Alt + right-click material transfer, OFF means ordinary chest operation with no automatic material grabbing.
- First-run migration imports an existing client_only_grab.enabled marker only if JSON setting is absent. Subsequent JSON ON/OFF wins regardless of leftover marker files; no file creation is needed.
- Added Japanese, English, Simplified/Traditional Chinese and Russian menu translations, settings migration and UI regression coverage.
- Retains ja.11 upstream render optimization, native bubble-column geometry, shared outlines and no-server-addon material grab implementation.

## v26.51.2-ja.11-rc.1 — 2026-10-26

- **Upstream performance port:** Per-section frustum culling, visible-first geometry build scheduling and CPU draw-list caching, while keeping Praxis glass/liquid paths.
- **Async schematic loading:** Preserve the requested player anchor from the click, even if loading completes after movement.
- **Bubble columns:** Use vanilla bubble geometry when generic tessellation emits no vertices, without placeholder cubes; retain animated sprite overlays and dry/wet layer classification.
- **Wireframe outlines:** Share the selection and schematic bounds mesh code, use exact bounding edges and scoped shader color, and retain existing verifier/X-ray behavior.
- **Compatibility:** Retains client-only Alt + right-click material grab. Minecraft Bedrock Windows 1.26.51.01 / LeviLamina Client 26.51.5.
- **Tests:** Release build and culling/cache, overlay, materials, translucency, waterlogged, bubble, UI and graphics regression suites PASS. User reported in-game changes looked good before release.
- See `docs/RELEASE_JA11_RENDER_20261026.md`.
## v26.51.2-ja.10-rc.1 — 2026-10-26

- **Added:** Opt-in client-only schematic material grab. Hold Alt + right-click on a chest to transfer missing materials; no server-side add-on is required.
- **Fixed:** Silent container handling for local and external servers, keeping world HUD/hotbar visible during material grabs. Remote right-click detection now also observes outgoing interactions and the incoming container-open event.
- **Fixed:** Server-authoritative inventory transfer with the vanilla `container_items` / `Place` request and reconciliation of accepted destination slots.
- **Improved:** Easy Place orientation and latency, including stairs, trapdoors and connected blocks; material/verifier HUD consistency.
- **Improved:** Waterlogged and animated bubble projection behavior. Glass R5 and native resource reload ABI v4 are retained.
- **Limitations:** Prerelease; client-only material grab must be explicitly enabled; not every container or multiplayer configuration has been verified. Prior settings-save/hot-unload limitations are not claimed fixed.
- See [release details](docs/dev/RELEASE_JA10_CLIENT_ONLY_20261026.md).

## v26.51.2-ja.9-rc.1 — 2026-10-21

- Native LHolo resource reload ABI v4, real owner/epoch/GPU lifecycle checks.
- Keeps Glass R5 translucent projection blend/depth and liquid safeguards.
- Compatible with Praxis R33 v0.1.3-rc.1 in a specific offline test clone.
- User confirmed RP OFF and third-person avatar recovery; not general world tested.
- 700 resource checks, 606 translucency checks, 5,891 water replay checks PASS.
- LHolo config save and shutdown teardown warnings remain unresolved.

## [26.51.2] - 2026-09-23

### Fixed

- 修复退出世界或快速进入新世界时，旧投影、结构会话、辅助放置状态和捕获选区残留，避免旧结构在新世界中被重新激活。
- 修复世界销毁、投影渲染和 Mesh Worker 并发清理期间的生命周期竞态，避免提交旧任务、释放后访问和客户端崩溃。
- 修复插件禁用后重新启用时 Overlay 键盘/鼠标状态残留，以及 Mesh Worker 降级标志不恢复的问题。
- 修复 Overlay 尚未初始化或 Present 尚未执行时的世界退出清理依赖，世界退出信号现在会在渲染路径和 Overlay 路径中安全处理。
- `.mcstructure` 兼容 1.26.5x 新格式的 `List<IntArray>` 单索引层，并校验索引层数量、类型和结构体积；拒绝包含多余索引层的损坏文件。

## [26.51.1-ja.1] - 2026-09-21

### Added

- Added a complete Japanese interface and Windows Japanese font fallback; Japanese is the default on fresh installs.
- Added a centered, rounded, purple-accented panel layout inspired by Praxis Client, with a clearer sidebar and card-based settings sections.
- Added a Japanese usage guide at `docs/README_JA.md`.

### Changed

- Changed the fresh-install and reset default menu hotkey from `Alt + M` to `Insert`. Upstream defaults migrate once; custom user bindings remain untouched.

## [26.51.1] - 2026-09-20

### Added

- 添加繁体中文、俄语支持。

### Fixed

- 修复不含水/含水方块的 `.mcstructure` 加载失败并提示“原版 StructureTemplate 缺少副方块索引层”：1.26.51 起原版加载器在副方块索引层没有任何方块时会把整层收成空值（表示该结构没有水与含水方块），此前被误判为结构损坏。现在副层缺失按全空索引处理，仅当文件自身第二层仍统计出占用格子或层长度与体积不符时才拒绝加载。
- 修复投影中栅栏、玻璃板等连接方块互不连接、全部显示为光杆：1.26.51 起原版改为从方块自身的派生连接状态读取连接臂，而结构调色板从不存储这些状态。现在网格化前调用原版 `connectionUpdate` 按当前邻域重算连接，旋转和镜像后连接方向保持正确。
- 修复纠错系统把已按投影建好的栅栏、玻璃板误报为“状态错误”（黄标）：真实世界的连接方块带有派生连接状态而调色板没有，现在改为与按其真实邻域重算后的期望方块比较。
- 连接重算期间通过线程局部抑制与 `BlockSource::setBlock` 钩子拦截原版更新对区域的写入，投影不会在真实世界留下可选中、有碰撞的方块。

## [26.51.0] - 2026-09-19

适配 Minecraft Bedrock `1.26.51.01`。

## [26.40.0] - 2026-09-16

适配 Minecraft Bedrock `1.26.40.05`。

## [26.20.11] - 2026-09-16

### Added

- 热键页新增“`Alt + 滚轮 调整结构位置`”开关，可整体关闭固定的 Alt+滚轮结构偏移：关闭后模组不再认领裸 `Alt`、不接管滚轮、也不锁定快捷栏，滚轮恢复切换手持栏位；单击该页的“恢复默认快捷键”会连同该开关一起恢复为开启。
- 渲染页底部新增提示：使用本模组时建议关闭灵动视效（Vibrant Visuals），两种界面语言均有文案。

### Changed

- 配置文件版本 12：新增 `altWheelOffsetEnabled`（固定 Alt+滚轮结构偏移开关），并把移动快捷键的键名从世界轴改为方向名（`moveXMinusHotkey` 等 → `moveLeftHotkey` 等）。旧配置缺少字段或仍沿用旧键名时会自动回退读取，开关默认开启、绑定全部保留，无需手工迁移。
- 移动快捷键改为按玩家朝向移动：`Ctrl + 方向键` 相对玩家朝向产生水平位移（左右垂直于朝向、前后沿朝向），忽略俯仰且只取主轴的整块步进，不再固定对齐世界 X/Z 轴；`Shift + ↑/↓` 仍为世界垂直方向。默认键位与绑定方式不变，固定 Alt+滚轮仍沿视线方向移动（含俯仰，斜视时保持对角步进）；热键页文案由“结构偏移 X -1”等改为“结构左移/右移/前移/后移/上移/下移”。
- 底部提示条（关闭投影、退出世界、放置被拒时的提示）改用与两个 HUD 相同的主题中性底色与透明度，不再使用与界面主题不搭的紫色。

### Fixed

- 修复俯视地面（尤其是单层显示模式）时投影整片变黑：投影使用的 ItemInHand/Entity 材质从常量缓冲区 CB0 的 TileLightColor 取漫反射光照，视野内没有方块实体会残留选中描边写过的光照，现在提交投影网格前显式用 `Brightness::MAX()` 初始化 actor 常量，各视角下投影亮度保持一致。

## [26.20.10] - 2026-09-11

### Fixed

- 与其它覆盖层模组的兼容性：修复打开菜单后鼠标被锁死在屏幕中心、无法移动的问题。菜单此前使用 ImGui 自绘光标，会把系统光标从屏幕上移除；而部分覆盖层模组以“系统光标是否显示”判断游戏是否仍抓着鼠标，于是持续把光标夹回客户区中心（在同时安装 ChiyanMap 的客户端上可稳定复现）。菜单现在改用系统光标并保持其可见，关闭后恢复由游戏隐藏。
- 菜单可见期间，客户端区域的 `WM_SETCURSOR` 不再交给游戏处理，避免光标被重新隐藏；窗口边框等非客户端区域不受影响。

### Changed

- 菜单内的鼠标指针由 ImGui 自绘箭头改为系统光标，指针形状会跟随控件变化（输入框为文本光标、拖拽为缩放箭头）。外观与以往略有不同，属预期变化。

## [26.20.9] - 2026-09-10

### Added

- 界面支持简体中文与 English：菜单、投影 HUD、材料 HUD、底部提示和结构文件对话框全部接入语言表，在“界面设置”页切换即可，默认简体中文，切换后立即生效、无需重启。
- 新增“界面设置”页，原“界面缩放”页更名为它，并在其中新增语言选择（简体中文 / English）。
- 新增结构偏移：按住 `Alt` 滚动滚轮，结构沿视线方向整体移动。
- 结构偏移键按住期间锁定快捷栏，滚轮不再切换手持物品；松开后恢复，模组自身的放置换槽不受影响。
- 分层轴新增“按材料”：所有方块按用量从多到少分组，可配合“单层”“当前层及以下”“当前层及以上”按材料查看和分阶段施工。
- 手动放置支持按住右键连续放置，准心扫过的投影方块会按节奏依次落地。
- HUD 新增当前辅助放置模式显示（手动/轻松/范围）。
- 热键页每条快捷键新增单独的“恢复默认”按钮。

### Changed

- 配置文件版本 11：新增 `language` 字段（界面语言），旧配置缺少该字段时默认简体中文，无需手工迁移；其余缺失字段同样继续使用默认值。
- 材料清单中的水与熔岩名称改为随界面语言显示（此前固定为中文）。
- 已加载的投影、材料清单与底部提示中的文案在切换语言后同步更新，不会残留上一语言。
- 材料清单、材料分层和实际放置统一使用同一套材料身份与稳定排序规则。
- 分层轴和显示范围在运行时改用明确枚举；整数编码仅保留在配置文件和界面控件边界。
- “按材料”相关选项与 HUD 文案改为按材料清单顺序表达，并统一使用从 1 开始的显示序号。

### Fixed

- 修复按住 `Alt` 滚动投影时可能通过全局选槽 Hook 影响数字键、手柄或其他模组选槽的问题；现在只在 Bedrock 鼠标输入边界接管对应滚轮事件。
- 修复没有活动投影时仍拦截 `Alt` 按键的问题。
- 修复按材料显示完整结构时，多余方块纠错可能被错误隐藏的问题。
- 修复树苗被误判为方块状态错误：`.litematic` 的 `stage` 会映射为树苗的生长阶段，而游戏在玩家放置树苗时会重置它，导致已种下的树苗持续显示黄色纠错提示。现在同种原版树苗之间只忽略该生长阶段差异，其它方块状态仍严格比较。
- 修复手动放置的重复右键回调可能反复重置长按计时或重复创建首次放置请求的问题。
- 修复放置 Hook 使用错误返回值条件判断安装结果，以及卸载未成功安装 Hook 的问题。
- 修复“材料已备齐”提示中的特殊符号在部分游戏字体下显示成问号的问题。

## [26.20.8] - 2026-09-01

### Added

- 新增“材料清单”，可查看当前投影显示范围内的方块总数、材料种类、物品标识符和需求数量。
- 新增“缺失材料”HUD。
- 新增未放置标记和错误标记的独立穿透显示开关。
- 新增“多余方块”纠错提示，并可在 HUD 中独立显示多余方块数量。
- 新增加载投影和关闭投影快捷键。
- 快捷键绑定支持鼠标中键、侧键 1 和侧键 2。
- `.litematic` 遇到 Chunker 映射表中不存在、但 Java 与基岩版名称相同的方块时，会尝试使用基岩版同名方块显示，减少方块完全缺失的情况。

### Changed

- 材料统计改为后台计算并缓存结果，渲染线程只读取已完成的快照。
- 同一投影重复打开材料清单时复用方块到物品的解析缓存，避免大型投影重复计算。
- 材料按实际放置物品归类，相同物品对应的不同方块状态会合并统计。
- 材料 HUD 设置统一归入“HUD 信息显示”页面。
- 投影纠错统一处理未放置、方块类型错误、方块状态错误和多余方块，减少重复扫描与重复网格。
- 切换维度时不再直接关闭投影：进入其他维度后暂停投影并隐藏相关 HUD，返回投影所在维度后自动恢复。
- 退出单人世界或服务器时完整关闭投影并清理 HUD 状态。
- 配置文件版本升级到 10；旧配置缺少新增字段时继续使用默认值。

### Fixed

- 修复打开 LHolo 菜单时，鼠标点击可能穿透到 Minecraft 原生页面的问题。
- 修复打开过 LHolo 菜单后调整游戏窗口大小可能导致客户端闪退的问题。
- 修复 Overlay 可能错误处理其他模组交换链的问题；现在只处理已绑定的 Minecraft 主交换链。
- 修复图形后端初始化失败时可能遗留部分 COM 资源并反复初始化的问题。
- 修复退出世界后投影 HUD、材料 HUD 或状态信息仍残留在屏幕上的问题。
- 修复切换维度后原维度投影 HUD 仍继续显示的问题。
- 修复材料 HUD 异步更新时在旧结果、统计中和库存未刷新状态之间闪烁的问题。
- 修复大型投影反复打开材料清单时可能出现明显卡顿或闪退的问题。
- 修复手动放置缺少材料时被误提示为“未瞄准投影”的问题。
- 修复部分运行态方块、连接类方块、门、半砖、中继器和比较器的放置或状态判断不正确的问题。

## [26.20.7] - 2026-08-25

### Added

- HUD 的准心名称提示扩展为所有投影蓝图方块，并可在辅助放置关闭时独立使用；配置读取兼容旧的方块实体名称开关。
- `.litematic` 会读取并转换普通/悬挂告示牌的正反面文字、发光和蜡封数据，复用原版 Bedrock 方块实体渲染链显示文字。
- 轻松放置和范围放置（自动放置）会在投影位置的实体方块被破坏后跳过该位置 10 秒，手动放置不受影响。

### Changed

- HUD 的准心投影方块名称改用普通文字颜色显示。
- 辅助放置的背包交换失败重试间隔由 50 ms 调整为 200 ms；成功交换后的下一 tick 放置行为不变。

### Fixed

- 方块状态旋转和镜像改用当前 Bedrock 的通用状态变换 API，修复铁轨方向未随投影旋转的问题。
- 手动放置会捕获指向空气的右键操作，修复无法放置浮空投影方块的问题。

## [26.20.6] - 2026-08-22

### Changed

- 手动放置、轻松放置和范围放置改为仅当前游戏会话有效，不再从配置恢复或写入配置；辅助放置页会明确提示当前临时开启的模式。
- 水和岩浆投影现在会根据 `liquid_depth` 和相邻液体列生成带高度差的顶面与侧面，可直观显示液体流向；液源保持原版源液面高度，浸没格保持满高。
- 投影纠错状态在首次有界扫描后改为响应方块变化和子区块加载事件，稳定世界不再持续轮询整份结构。
- dirty section 的 `BlockTessellator` 与 CPU 几何生成移入单 Worker 后台线程，渲染主线程仅准备只读快照并上传已完成的 `MeshData`；大型投影初次生成和方块更新时的渲染卡顿显著降低。
- 后台构建优先处理玩家附近 section 和增量方块更新，普通更新会保留旧 Mesh 直到新 Mesh 就绪；Worker 初始化或连续构建失败时会自动回退到同步构建。

### Fixed

- 修复无旋转、无镜像时仍重映射方块状态，导致部分方向或组合状态与源结构不一致的问题。
- 修复投影中相邻箱子未正确配对为双箱的问题。
- 辅助放置在发送前会重新确认目标格仍为空气，并避免将同类半砖作为点击支撑而意外合并，减少无效重试和重复放置。
- 修复 Worker 中群系着色权重未按方块刷新，导致草方块偶发显示为白色的问题。
- 修复点击“关闭投影”时，渲染 Hook 在 Worker 退出窗口中重新加载旧结构的竞态问题。

## [26.20.5] - 2026-08-20

### Added

- 新增客户端“创建结构”页，支持两点选区、红色整体线框、实体开关和原版 `.mcstructure` 导出。
- HUD 新增总体进度，建造进度改为显示当前分层可见范围的进度。

### Changed

- 完善 `.litematic` 的 Java 至 Bedrock 方块映射和状态转换，映射生成工具仅保留在开发流程中。
- 调整设置导航顺序和“创建结构”页文案。

### Fixed

- 修复关闭投影后网格资源未完整释放、网格重建后未重新预检查，以及空结构反复尝试渲染的问题。
- 投影中隐藏活塞臂碰撞方块，避免错误渲染。
- 修复树叶投影缺少原版群系着色而显示为白色的问题。

## [26.20.4] - 2026-08-19

### Changed

- `.litematic` 的 Java 方块名称和状态改为使用由 Chunker 生成、集中维护的 Bedrock 1.26.20 完整映射表，并按源文件 `MinecraftDataVersion` 选择记录。
- 支持将 Java 含水状态拆分到基岩结构的第二液体层。

### Fixed

- 菜单打开及关闭输入过渡期间，在客户端阻止本地玩家开始或持续破坏方块；本地存档和远程服务器均有效，不影响其他玩家或正常移动。
- 修复退出世界后重新进入并加载或恢复 `.litematic` 投影时，复用已经失效的方块映射缓存导致客户端崩溃。
- 未进入服务器或单人存档时加载 `.litematic`，现在会提示尚未进入世界，不再导致客户端崩溃。
- 修复 Litematic 区域 `Size` 为负时错误倒序读取方块数组，导致整体结构被镜像或旋转、方向方块与 Java 源文件不一致的问题。

## [26.20.3] - 2026-08-16

### Added

- 范围放置：自动放置玩家周围半径内的投影缺块

## [26.20.2] - 2026-08-16

### Added

- 轻松放置：准心对准投影的缺块位置，自动放置对应方块
- 箱子、告示牌等方块在投影中显示为贴图占位外壳
- HUD 可显示准心指向的方块实体名称

### Changed

- 菜单界面调整（轻松放置开关、投影样式入口位置）
- 配置版本升级到 5，新增两项设置

### Fixed

- 修复打开/关闭菜单后光标消失的问题

## [26.20.1] - 2026-08-15

### Fixed

- Fix water and lava projections not rendering.

## [26.20.0] - 2026-08-15

### Added

- Structure projection for `.mcstructure` and `.litematic` files using vanilla block models.
- Correction overlays for missing blocks (blue), wrong block types (red), and wrong states (directions, yellow), with configurable fill/outline opacity.
- Build progress HUD with placed/total counts and separate type/state error counters.
- Rotation, mirroring, XYZ offsets, and Y/X layer slicing with four display ranges.
- Textured water and lava projections drawn from the vanilla terrain atlas, purely client-side.
- Alt+M or `lholo` chat command opens the injected Dear ImGui menu; chat command stays local.
- Projection state persistence (last file, anchor, transform) and hotkey configuration.

### Fixed

- Structure loading on remote servers now resolves through the client-side multiplayer level instead of the integrated-server level.
- The OS cursor display counter is snapshotted while the menu is open and restored after closing, preventing an invisible cursor.
