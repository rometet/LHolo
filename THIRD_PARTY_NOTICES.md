# Third-party notices

## 26.60 client rc.10

The rc.10 client retains the rc.9 dependency declarations. The accompanying
`third-party-sources-26.60-reviewed.zip` has SHA-256
`263fdee1ac799ec3e3f1454998942b0863bdae696dbdf52688cacc0daf3eb1c8`.
See the licenses directory for the individual notices.

## 26.60 dependency review (2026-12-10)

The client build declarations now select LeviLamina **26.60.8** with client
bedrockdata **v26.60.5-client.16**. The public LeviLamina tag `v26.60.8`
resolves to `db7ea1f1a964baa9c9612845ea60575d76a012ec` (verified by Git remote tag lookup).
Source: https://github.com/LiteLDev/LeviLamina/tree/db7ea1f1a964baa9c9612845ea60575d76a012ec

LevelDB 1.23 and Snappy 1.2.2 are declared SDK dependencies; their upstream
BSD license texts are retained in `licenses/LevelDB/LICENSE` and
`licenses/Snappy/COPYING`. Sources: https://github.com/google/leveldb/tree/1.23
and https://github.com/google/snappy/tree/1.2.2.

The tag lookup is not by itself proof of correspondence between the local SDK
package binaries and upstream source. Verify the exact SDK build provenance,
linked dependency source/notice inventory and any required source archives before
publishing a binary. Preserve historical release metadata below for its original
versions; it does not identify the current candidate's binary.

## Chunker

LHolo 的 Java Edition → Bedrock Edition 方块名称及状态映射表由
[Chunker](https://github.com/HiveGamesOSS/Chunker) 生成。

- Source commit: `f642f8f849bef6adfba67012f49cd8e36abf125d`
- Target Bedrock version: `1.26.20`
- Copyright (c) 2024 Hive Games
- License: MIT

```text
MIT License

Copyright (c) 2024 Hive Games

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```


## Prerelease build dependency sources

The matching source archive and preferred dependency source archive accompany
`v26.51.2-ja.8-rc.1`. LLVM/clang-cl 22.1.8 and the SDK build use LeviLamina Client
26.51.5, SymbolProvider 1.3.0, Dear ImGui 1.91.9, MinHook 1.3.4 (BSD-2-Clause),
zlib 1.3.2 (zlib license), and the header dependencies enumerated in licenses/.
All supplied upstream notices are retained there. LeviBuildScript 0.6.1 is
pinned to 16f0f565951dbbf1161e61c798209d2a35889684; its snapshot has no root
license file, so this notice does not assert an additional license for it.
The LGPL/GPL SDK license texts and SymbolProvider's source-header notice are
included. This mod's GPL license and the Chunker MIT notice above are preserved.

## Ported source

| Date | Source (repo@commit) | Copyright | License | Files | Changes |
|---|---|---|---|---|---|
| 2026-11-24 | LiteLDev/LeviSchematic@e6f803ba11f520bbfe678c13fb79523fc340225b | Copyright (c) LiteLDev and LeviSchematic contributors; LGPL-3.0 (see licenses/LeviSchematic/LICENSE) | LGPL-3.0 | src/structure/MaterialBucketConverter.h, src/io/MaterialJeExport.h, tests/materials_je/MaterialJePortTests.cpp, src/structure/MaterialTracker.cpp (quantity rule) | Ported substituteItem and buildRule from interaction/survival/inventory/MaterialRules.h and csvCell/exportReport column sets from survival/SurvivalAlgorithms.h and service/MaterialService.cpp. Adapted from engine-coupled (Block*/ItemRegistry) to an engine-free state-map API; export renders to string instead of writing files. |
