# LHolo — 26.60 source candidate

Status: **v26.60.0-sync-v1-rc.6 release candidate; binary distribution blocked by L-10 pending native render isolation, CI and provenance review**. Windows x64 / Minecraft Bedrock 1.26.60.05 / LeviLamina Client 26.60.8. This is not a 26.70 port.

## Changes

- Consolidated key assignments in a dedicated page and redesigned the two-pane menu.
- Projection-file controls precede schematic-file browsing; placement and building controls share a page.
- Material list: separate required/owned/missing columns, search and shortage ordering; search does not change export scope. Verification and HUD/creation/render pages have clearer controls.
- Includes the prior development work on native placement, projection rotation, Pick Block and container preview. Native-placement QA routes remain explicitly opt-in and are not a release default.

## Build

Use VS 2022 Build Tools, Windows SDK, clang-cl compatible with the pinned SDK, xmake and Python. See dependency declarations in xmake.lua and the canonical client version in client_version.lua. The LLVM bin directory must be on PATH. The local 2026-12-18 build used clang-cl 23.1.4, resolved LeviLamina 26.60.8 and linked the DLL successfully; hosted CI still requires verification.

```powershell
xmake f -p windows -a x64 -m release --target_type=client --native_placement_qa=n --waterlogged_geometry_probe=n -y
xmake b -j4 LHolo LHoloUiTests LHoloMaterialsTests LHoloLogicTests LHoloVerifierRenderTests
```

After publication, install the explicit client variant. This package has no unlabeled default variant:

```powershell
lip install github.com/rometet/LHolo#client@26.60.0-sync-v1-rc.6
```

The native Legacy inventory exchange is now a production route in ordinary Easy and EasyMulti, with no QA flag or environment requirement. It is admitted only for the local Survival/Creative player on the game thread with both the sender observation and inventory content hooks available. The existing two-slot after-image and exactly-one-normal-send checks, busy/ownership guards and placement cap are retained. Ambiguous exchanges stop automatic placement until a complete inventory image matches the local slots and exchange owner or a world/dimension reset resolves the pending state. Contexts without native admission keep the existing conventional exchange path. The separate native-placement QA and waterlogged probe options remain disabled.

**L-10 blocks distribution.** Native material icons are enabled again. Minecraft UI still draws temporary tiles and markers on the visible back buffer before Present copies them. They may appear in the displayed frame. The previous local ZIP is withdrawn.

The SDK routes item drawing through Minecraft's ScreenContext. Binding an overlay RTV cannot guarantee that the game renderer uses that target, especially on the separate D3D11On12 overlay context. Distribution requires a dedicated native render target and a verified completion boundary before readback. The staging texture and device context now remain owned through Unmap.

The 2026-12-19 L-10 release build succeeded. BlockIcon passed 1,122 checks, RenderContract 3,805, Graphics 1,638, Materials 222 and UI 76,297. WARP verified synthetic offscreen RTV draws, staging readback, ownership through Unmap and unchanged pixels on a separate simulated display surface. Production back-buffer isolation remains unverified. Physical GPU, Minecraft and BDS were NOT_RUN.

Before the L-10 recheck on 2026-12-19, local release-mode tests passed 3,547,553 Logic checks, 3,805 RenderContract checks, 1,118 BlockIcon checks and 5,103 production-extracted executor checks. Fixtures use engine boundary doubles and do not prove real BDS acceptance, native prediction or actual zero-tick latency. A separate earlier lip 0.37.0 temporary-workspace test passed empty installation and existing config.json preservation using #client, a local package archive and a loopback release-ZIP URL; dependencies and scripts were disabled. This does not validate the remote release download or Minecraft. Real-game and real-BDS validation remain binary release gates.

## Publication gates

- Preserve LICENSE, third-party notices, attribution and source obligations. Historical dependency archive metadata refers to previous releases. The public 26.60.8 source tag is recorded in THIRD_PARTY_NOTICES.md; verify local SDK correspondence and complete license/source inventory before binary distribution.
- Run candidate build/tests and independent review. Do not claim exhaustive live validation from headless tests.
- Publish reviewed corresponding source before distributing binaries; assign a new version/tag and record source SHA, binary SHA-256, dependency versions and build options.
- Do not include private PDBs, raw development logs, local configuration, world data or private development history.
- Native hot reload is unsupported; fully exit Minecraft before replacing the mod.

## Final local audit (2026-12-10)

- Local candidate client build and selected regression tests passed. Public GitHub main was unchanged from the candidate parent at audit time.
- PE x64 debug directory contains a filename-only PDB reference; targeted source and binary scans found no matching private workspace paths, account name, tunnel addresses or common credential patterns. This is a scoped scan, not a guarantee of secret absence.
- LeviLamina GPL/LGPL texts match the exact upstream v26.60.8 tag. LevelDB and Snappy texts were checked against upstream versions 1.23 and 1.2.2.
- **New version v26.60.0-sync-v1-rc.6 is reserved for the current candidate.** Rebuild from the final tagged source, and include full notices and corresponding-source metadata. Hosted CI, binary/source correspondence for all linked dependencies, and real-game verification of the exact release build remain required.

User reported successful real-game 0tick exchange and successful PickBlock after the canonical creative registry fix. This is targeted user acceptance, not comprehensive BDS/server testing.

The official LeviLamina v26.60.8 client release archive was downloaded and verified against GitHub release asset SHA-256 `0c616bc19f739358bc4554115519ee21e701d8c7cbfa1d6e3a685ddd82afb423`. Its runtime DLL SHA-256 is `ce9788675dca20ac3c1416517676529addc4c8bca7acc2bca930a71989c0839a`, matching the Praxis runtime guard. The local xmake SDK import library was compiled separately; the local SDK runtime binary is not claimed to be the official distributed runtime. Do not redistribute either SDK binary as part of these client packages.
