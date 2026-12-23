# LHolo v26.60.0-sync-v1-rc.11 実機確認

## rc.11 の操作と確認項目

「キー割当」で「ラジアルメニュー」にキーを割り当てます。初期状態は未設定です。長押ししてマウスを動かし、キーを離すと選んだ操作が実行されます。中央に戻すか Esc で取り消せます。

| 上 | 右上 | 右 | 右下 | 下 | 左下 | 左 | 左上 |
|---|---|---|---|---|---|---|---|
| 投影表示切替 | 材料一覧 | 次の層 | 簡単設置 | 全層切替 | 検証画面 | 前の層 | 高速 Easy Place |

- [ ] Tab を割り当てて、実行と中央キャンセルを交互に繰り返します。チャットや通常メニューの入力欄でも Tab が割り込まないことを確認します。
- [ ] ホットバーの使用可能枠を埋めて A、B、A、B の順に置き、一時的に別の材料を挟んでから A、B に戻します。保護枠が動かず、よく使う材料が残るか確認します。
- [ ] 高速設置を長押しして隣の列へ照準を移し、単発操作と比べます。交換中に視点を動かした場合も元の位置に設置されないことを確認します。
- [ ] 各方向を変更し、再起動しても割り当てが残ることを確認します。「割り当てなし」も選べます。材料取得は従来の修飾キーと右クリックで試します。
- [ ] 中央、Esc、ウィンドウ切替でキャンセルされ、ホイール中に視点が動いたり、設置されたりしないことを確認します。チャット入力時にも割り込みがないか確認します。
- [ ] 全層切替で直前のレイヤー表示に戻ることを確認します。全層表示中の前後移動は従来どおり無効です。
- [ ] 簡単設置で階段やドアの支持面が届かない場合、持ち替えが発生しないことを確認します。向きの予測に失敗した場合は元のホットバー枠に戻ります。
- [ ] 柵や階段の隙間を通して奥の実ブロックが狙えるときに、その手前の投影を狙います。手前の実ブロックに当たる角度でも試します。
- [ ] マルチの高速設置で材料を交互に使い、インベントリ再同期時の二重設置、消費、停止を確認します。
- [ ] 材料取得で同じ種類の材料を小さい山と大きい山に分けてチェストに置きます。必要数が大きい山だけで足りる場合はそこから取得し、必要数を超えないことを確認します。
- [ ] 例として石を 60 個持ち、設計図の残りを石 80 個と羊毛 16 個にします。チェストに石 4 個・64 個と羊毛 16 個を用意し、取得後に石が 64 個と 16 個、羊毛が 16 個になることを確認します。再取得しても数が増えず、チェストを開き直すと石が 48 個残ります。
- [ ] マルチで 1 個ずつ分かれた材料を取得し、再接続後も所持数とチェストの残数が合うことを確認します。ログの BATCH_INVENTORY_CONFIRMED は b=1 が応答時、b=0 が通常のティックでの確認です。
- [ ] 同じ材料を一部だけ所持した状態で取得し、既存スタックから埋まることを確認します。

## rc.10 からの回帰確認

- [ ] ダブルハーフは同じ素材のハーフ2枚として集計されます。空きマスと上付き・下付きのハーフから試し、同じ素材だけを重ねること、設置済みの1枚が不足数から引かれることを確認します。
- [ ] トウヒの葉の投影色と、葉の更新状態が異なる場合の持ち替え・設置を確認します。樹種が違う場合は設置しません。
- [ ] 簡単設置で支持面のない階段を狙い、不要な持ち替えが起きず、投影 HUD に理由が出ることを確認します。支持面を追加し、向きと上下が合うことを確認します。
- [ ] 範囲設置で満杯のホットバーを使い、保護枠と中身のあるシュルカーボックスを残して、重複している材料の枠から優先して交換することを確認します。

- [ ] 原木を3軸、エンドロッドを6方向で試し、正しい面の支えがないときは設置が保留されることを確認します。
- [ ] 材料一覧と不足材料 HUD で同じ原木が軸ごとに分割されず、ケーキとトラップチェストの所持数が反映されることを確認します。rc.6 と同様に所持数はアイテム ID 単位で集計します。
- [ ] マルチで材料を交互に使い、補充中に照準を移して古い位置に設置されないことを確認します。

- [ ] 「配置と建築」→「建築補助の詳細」で、1～9 のうち使わない枠をチェック。通常・手動・高速・範囲の設置アシストがその枠の材料を使用せず、空き枠でも交換先にしないことを確認します。通常のゲーム操作やクリエイティブの中央クリックには適用しません。
- [ ] 高速設置では手持ち、ホットバー、バックパックの順で探します。同じ材料の少量・大量スタックを用意し、手持ちが違う材料なら同じ範囲の多い方を優先することを確認します。
- [ ] 高速モードで「高速設置を離したら元の枠に戻す」を有効にし、右クリックを離すと開始時のスロット番号に戻ることを確認します。手動で枠を変更した場合はその選択を優先します。交換したアイテムの並びは戻しません。
- [ ] 投影 HUD を表示して高速設置を試し、材料不足、保護枠、向き違いなどの案内が出ることを確認します。ヒントは初期 ON で、最後の失敗から約 1.6 秒で消えます。
- [ ] 「配置と建築」→「変形」→「レイヤー表示」で自動移動を有効にします。単層と先頭からの累積表示では次の層へ、現在から末尾の表示では前の層へ進みます。表示対象の投影ブロックが未完成から全数一致に変わり、約 0.65 秒安定したときだけ進みます。全層・材料別表示、空の層、最初から完成した層では自動移動しません。

Windows x64、Minecraft Bedrock 1.26.60.05、LeviLamina Client 26.60.8 用です。対象はクライアントのみです。

Minecraft を完全に終了し、既存の mods/LHolo を別の場所にバックアップしてください。ZIP 内の LHolo を mods に上書きし、config と schematics が残っていることを確認します。元に戻す場合もゲームを終了してからバックアップを復元します。

## 公開前のチェック

- [ ] 新規導入と rc.9 からの更新で起動でき、設定、設計図、キー割り当てが維持される。
- [ ] サバイバルでホットバーを満杯にし、3素材を交互に置く。残り1個からの補充、空きスロット、手動の持ち替え、右クリックを離した直後を確認する。
- [ ] 高速設置中にハーフブロックの上下を狙い分ける。ドア下段とベッド足側は床の上面を狙う。両マスを表示し、上段や頭側が塞がっているときは設置しないことを確認する。
- [ ] オブザーバー、ピストン、階段の向きを確認する。通常設置、手動、範囲設置、Praxis Flexible との切り替えも確認する。
- [ ] BDS で連続設置し、再接続後にブロックと所持数が一致するか確認する。ローカルの送信観測だけではサーバーの確定を判断できない。
- [ ] 大規模な設計図の投影、材料アイコン、書き出し、リソースパック変更、ワールド再入場を試し、長時間のメモリ使用量と描画を確認する。

高速モードの安全上限は同一 Tick 合計16回の試行です。従来の 1～4 の設定は旧方式用です。送信結果が不明な場合は、状態変化やインベントリの再同期を待つか、入力を離してから再度操作してください。

## ビルドと配布

LLVM 22.1.8 の clang-cl、VS 2022、Windows SDK、xmake 3.1.1、Python 3、PowerShell 7 を使用します。配布処理はクリーンなコミットで実行します。依存ソースの初回取得に GitHub CLI を使います。

```powershell
xmake f -p windows -a x64 -m release --target_type=client --native_placement_qa=n --waterlogged_geometry_probe=n -y
xmake -b LHolo
python tools/run_fast_placement_fixture.py
python tools/run_placement_executor_fixture.py --out build/rc10-executor
./tools/Package-Client.ps1 -Tag v26.60.0-sync-v1-rc.11
```

公開時は同じコミットの CI と実機結果を確認し、dist 内のクライアント、ソース、依存ソース、ビルド情報を同じタグに添付します。CI で再ビルドした DLL を使う場合はハッシュを再確認し、異なる場合はその DLL でも実機確認してください。PDB やゲーム内のログ、個人設定は配布しません。

---

# Historical rc.6 notes (2026-12-10)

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
