# アンチチート BAN 回避（再署名バンドルの検出対策）

## 0. 確定した事実

- **ビルド 25（dylib を一切注入しない純粋な再署名のみ）でも、ゲストログイン→ゲーム開始で永久停止**。
  → 検出は「オーバーレイ」ではなく **再署名バンドルそのものの差分**。
- 端末は **非脱獄**（JB 検出はスコープ外）。
- Mac なし。ログは端末内で取得して Files アプリから取り出す方式にする。
- 現在のパイプラインは TestFlight 提出を通すために次の差分を必然的に作る:
  `CFBundleIdentifier` 変更 / `PlugIns` 削除 / `Game` の `LC_ENCRYPTION_INFO` 書き換え（cryptid 0・範囲正規化）・`__TEXT.maxprot=7` / `LC_LOAD_DYLIB` 追加 / `_CodeSignature` と `embedded.mobileprovision` の差し替え / mtime 変化。

## 1. ゴールと成功条件

- ゲストアカウントが BAN されずにログイン〜試合開始〜終了できる。
- 成功条件: **新規ゲスト 3 連続**で 24 時間 BAN されない。ESP は従来どおり動作。
- 失敗条件: 検出箇所の特定ができず当てずっぽうの連打になること。

## 2. 方針

1. **まず実測**。検出に使われている API とファイルを端末内トレースで特定する（推測でフックを増やさない）。
2. **差分を消す**（拡張の復元・mtime 一致）→ 残った差分を**偽装**する（ID・plist・ハッシュ入力・dyld 情報）。
3. 偽装は層ごとにフラグで個別 ON/OFF でき、BAN 時に切り分けられるようにする。

## 3. フェーズ 0: 前提整備（実装エージェント向け）

1. `Info.plist` にログ取り出し用の 2 キーを追加（トレース時のみでも可）:
   `UIFileSharingEnabled=true` / `LSSupportsOpeningDocumentsInPlace=true`
2. **`LC_LOAD_DYLIB` を先頭へ移動**する。`tools/inject.js` の `patchBinary` で、挿入位置を `32` にして
   既存ロードコマンド列を 56 バイト**右へずらす**（セクションの fileoff は不変、パディング内に収まる）。
   目的: アンチチートフレームワーク（`PharosDynamic` 等）のコンストラクタより先にフックを仕込む。
3. `cloak.c` に層別フラグを追加（`cfg.cloak_id`, `cfg.cloak_hash`, `cfg.cloak_files`, 既定 1）と、
   メニュー MISC に個別トグル + `Trace` ボタン（トレース開始）。
4. 拡張の復元準備: `com.knivesoutez.koez.NSE` / `.VisionWidget` / `.VisionWidgetIntent` の App ID と
   App Store プロファイルを secret（`PROFILE_NSE` / `PROFILE_VW` / `PROFILE_VWI`）に登録し、
   `tools/sign.sh` で各 appex を**自分のプロファイル・entitlements・ID** で署名する（`KO_KEEP_PLUGINS=1` を既定化）。

## 4. フェーズ 1: 診断ビルド（`KO_TRACE=1`）

`cloak.c` に以下を**記録専用フック**として追加（動作は変えない）。ログは `Documents/kotrace.log` に
呼び出し元イメージ（`dladdr`）付きで 1 キー 1 回だけ書く。最大 4000 行でローテーション。

- ファイル: `open`, `openat`, `stat`, `lstat`, `fstatat`, `access`, `fopen`, `readlink`,
  `NSFileManager`: `fileExistsAtPath:`, `attributesOfItemAtPath:error:`, `contentsOfDirectoryAtPath:error:`
- 読取/ハッシュ: `read`, `pread`, `fread`, `memcpy`, `memcmp`,
  `CC_MD5`, `CC_SHA1`, `CC_SHA256`, `CC_SHA512`, `CCDigest`, `CCHmac`
- 署名・プロセス: `csops`, `SecStaticCodeCheckValidity*`, `SecCodeCopySigningInformation`,
  `sysctl`, `proc_regionfilename`, `_dyld_image_count`, `_dyld_get_image_name`, `dladdr`
- ID: `NSBundle`.
  `bundleIdentifier`, `objectForInfoDictionaryKey:`, `infoDictionary`, `localizedInfoDictionary`

取得手順（ユーザー作業）: トレース有効ビルドを入れ、**新規ゲスト**でログイン→試合開始（BAN されても続行）→
Files アプリ「この iPhone 内 → Knives Out → kotrace.log」を共有。実装エージェントはログから
「AC が触ったファイル・ハッシュ対象・Bundle 照会」を列挙して対策を確定する。

## 5. フェーズ 2: 対策実装（トレース結果で採否確定、下記は実装順の候補）

1. **`NSBundle` の同一性偽装** — `bundleIdentifier` / `objectForInfoDictionaryKey:` / `infoDictionary` が
   `CFBundleIdentifier` を返す場合は `com.netease.ko` を返す（他キーは素通し）。
2. **`Info.plist` の内容偽装** — 生バイトを `cheat/assets/Info.plist.orig` として埋め込み、
   `open/read/stat` で当該パスが来たら元バイトを返す（`CFBundleVersion` も元の `19.3` に見せる）。
3. **ハッシュ入力の修復** — `CC_*` 系に入力バッファが `__TEXT[0..0x2400)` またはフック済みコード域と
   重なる場合は、スナップショットを適用した一時コピーを渡す（既存の `ko_snap_into` を再利用）。
   全ファイルハッシュ（`Game` 全体）もバッファ全体コピーで対応。
4. **拡張の復元** — `PlugIns` を残し、appex ごとに固有プロファイルで署名（フェーズ 0-4）。
5. **mtime 一致** — `Game` と `Info.plist` の mtime を元 IPA の値に合わせる（`touch -r` 相当をビルド時に）。
6. **`proc_regionfilename` / `sysctl`** — 自イメージのパスを返す経路があれば Game 扱いに差し替え。
7. **`_CodeSignature/CodeResources` と `embedded.mobileprovision`** — トレースで読まれていたら、
   内容偽装（前者は元ファイル同梱）または一覧からの非表示を検討。

既存実装で流用するもの: `_dyld_*`・`dladdr` の自イメージ除外、ファイル存在の ENOENT 化、
`memcmp/memcpy` のヘッダ復元、`readdir`/`NSFileManager` 一覧からの除外。

## 6. フェーズ 3: 検証

1. `KO_TRACE=0` で対策版をビルドし、新規ゲストでログイン→試合。
2. BAN されたら該当層のフラグだけ OFF にして再試行（2 回まで）。
3. 通ったら 3 連続・24 時間で確認。`Stealth`（全体）と層フラグはメニューから操作可能に。
4. 併せて ESP 動作（`py:run`・`ents>0`・描画）と、キーチャンログイン等の副作用を確認。

## 7. フェーズ 4: エスカレーション（通らない場合）

- 元 `embedded.mobileprovision`/TeamID の偽装（`csops` の TeamID 返却値の書き換えを含む）。
- `mach_vm_region`/`vm_region` で自イメージの `maxprot` を 5 として返す。
- `SecStaticCodeCheckValidity*` を `errSecSuccess` 固定にし、`SecCodeCopySigningInformation` に
  元の TeamID・識別子を返す。
- 最終手段として「拡張を全部外し、バンドル ID を `com.netease.ko` に寄せた開発署名ビルド」で
  サーバー側の判定が ID 起因かどうかを確認する（TestFlight は不可、実機インストールのみ）。

## 8. リスク / ロールバック

- ID の全体偽装でキーチェーン・URL スキーム・課金がずれる可能性 → 層フラグで即 OFF 可能にする。
- フック対象が増えるほど起動は不安定化しうる → フックは `cloak_install` 内で失敗しても致命にしない。
- 一度 BAN されたゲストは再利用不可。必ず新規ゲストで検証する。
- すべての対策は `Stealth` OFF で完全素通しに戻せること（現行仕様を維持）。

## 9. 変更予定ファイル

- `cheat/src/cloak.c`（トレース、ID/plist/ハッシュ偽装、層フラグ、`proc_regionfilename`）
- `cheat/src/ko.h` / `cheat/payload/esp.py`（フラグ追加・メニュー行・ミラー）
- `cheat/src/ui.c`（Trace ボタン、層トグル）
- `cheat/src/df.h`（CommonCrypto/`csops` 宣言）
- `tools/inject.js`（LC 先頭化、`Info.plist.orig` 同梱、mtime 調整）
- `tools/build.js`（`Info.plist.orig` の埋め込み）
- `tools/sign.sh` / `.github/workflows/testflight.yml`（appex 個別署名、`PROFILE_*` secret、`KO_KEEP_PLUGINS` 既定化）

## 10. 未確定事項

- BAN 判定が「ファイルハッシュ」由来か「Bundle ID / 証明書」由来か（フェーズ 1 で確定）。
- `_CodeSignature`/`mobileprovision` が読まれるか（同上）。
- 拡張の App ID 名は上記で良いか（ユーザー作成時に確定）。
