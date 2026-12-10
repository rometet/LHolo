# LHolo — 26.60 source candidate

Status: **unreleased; source review required**. Windows x64 / Minecraft Bedrock 1.26.60.05 / LeviLamina Client 26.60.8. This is not a 26.70 port.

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

The installed development DLL was built with the explicit native-placement QA option. The public candidate uses the default off setting. In particular, the zero-tick inventory exchange route used in the tested development build is compiled out: PlacementExecutor.cpp falls back to the ordinary inventory receipt/reconciliation path. Do not advertise identical placement latency or full behavioral parity. Preserve the QA boundary until a separate production-policy review and real-device verification are complete.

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
- **Do not release the current DLL under the existing historical version/tag.** Assign a new version, rebuild from the final tagged source, and include full notices and corresponding-source metadata. Hosted CI, binary/source correspondence for all linked dependencies, and real-game verification of the exact release build remain required.
