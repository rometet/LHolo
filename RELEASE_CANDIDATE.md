# LHolo — 26.60 source candidate

Status: **v26.60.0-sync-v1-rc.6 release candidate; binary publication pending CI and provenance review**. Windows x64 / Minecraft Bedrock 1.26.60.05 / LeviLamina Client 26.60.8. This is not a 26.70 port.

## Changes

- Consolidated key assignments in a dedicated page and redesigned the two-pane menu.
- Projection-file controls precede schematic-file browsing; placement and building controls share a page.
- Material list: separate required/owned/missing columns, search and shortage ordering; search does not change export scope. Verification and HUD/creation/render pages have clearer controls.
- Includes the prior development work on native placement, projection rotation, Pick Block and container preview. Native-placement QA routes remain explicitly opt-in and are not a release default.

## Build

Use VS 2022 Build Tools, Windows SDK, clang-cl compatible with the pinned SDK, xmake and Python. See dependency declarations in xmake.lua (or companion/xmake.lua). The local development build used clang-cl 23.1.4. Clean public dependency resolution and hosted CI still require verification.

```powershell
xmake f -p windows -a x64 -m release --target_type=client --native_placement_qa=n --waterlogged_geometry_probe=n -y
xmake b -j 4 LHolo LHoloUiTests LHoloMaterialsTests LHoloLogicTests LHoloVerifierRenderTests
```

The native Legacy inventory exchange is now a production route in ordinary Easy and EasyMulti, with no QA flag or environment requirement. It is admitted only for the local Survival/Creative player on the game thread with the sender observation hook available. The existing two-slot after-image and exactly-one-normal-send checks, busy/ownership guards and placement cap are retained. Ambiguous exchanges stop automatic placement until restart; contexts without native admission keep the existing conventional exchange path. The separate native-placement QA and waterlogged probe options remain disabled.

Local verification: a release-configured DLL built successfully; the production-extracted executor fixture passed 3,996 checks, including 67 native exchange/eligibility cases. The fixture uses engine boundary doubles and does not prove real BDS acceptance or actual zero-tick latency. Real-game validation with the old test flag absent remains a binary release gate.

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
