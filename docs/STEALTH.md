# ステルス / アンチチート対策

再署名したバンドルは NetEase のアンチチートに検出され、ゲストログイン後に永久停止されます
（**dylib を注入しない純粋な再署名のみでも停止**することを実測済み）。
そのため「元アプリとの差分を消す」＋「残った差分を偽装する」方針で対処します。

## 層（メニュー MISC から個別に ON/OFF 可／`Stealth` が全体スイッチ）

| 層 | 内容 |
| --- | --- |
| `Cloak files` | 自 dylib / framework / 設定ファイルをファイルシステムから隠す（`stat`/`open`/`fopen`/`access` = ENOENT、`readdir`・`NSFileManager` 一覧から除外） |
| `Cloak bundle id` | `NSBundle.bundleIdentifier` / `objectForInfoDictionaryKey:` が `com.netease.ko` を返す。`Info.plist` の内容も改変前のバイト列で返す |
| `Cloak hashes` | `__TEXT` 先頭ヘッダとフック済みコードのハッシュ入力を元バイトに修復（`memcpy`/`memcmp`/`read`/`pread`/`fread`/`CC_MD5`/`CC_SHA1`/`CC_SHA256`/`CC_SHA512`/`CCDigest`） |
| `Stealth`（親） | 自イメージを dyld 一覧・`dladdr`・`proc_regionfilename` から除外 |

ハッシュ修復は「注入した `LC_LOAD_DYLIB` を消す」「暗号情報と `__TEXT.maxprot` を元値へ戻す」
まで行うため、`__TEXT` のハッシュは**改変前のバイナリと完全一致**します
（オフライン検証で差分 0 バイト）。ファイルサイズも元と同一です。

## 元アプリとの差分を減らす（ビルド時）

- `PlugIns`（通知・ウィジェット拡張）を残し、拡張ごとの App ID / プロファイルで署名
  （secret `PROFILE_NSE` / `PROFILE_VW` / `PROFILE_VWI` が揃うと自動で有効）
- `Game` と `Info.plist` の mtime を固定値に揃える
- `Info.plist` の改変はバンドル ID・ビルド番号・最低 iOS・Files 共有のみ
- バンドル ID の変更は不可避（App Store Connect は Bundle ID が全球一意）ため実行時に偽装する

## Trace（検出経路の実測）

メニューの `Trace log` を ON（またはワークフロー入力 `trace: true`）で起動すると、
アンチチートが触った API とファイルを `Documents/kotrace.log` に記録します
（呼び出し元イメージ名つき・重複除去）。

取得: Files アプリ →「この iPhone 内」→ Knives Out → `kotrace.log` を共有。
`UIFileSharingEnabled` を付けているので表示されます。

記録対象: ファイル API、`NSFileManager`、CommonCrypto ハッシュ、`csops`、
`_dyld_*`、`dladdr`、`NSBundle` 照会。

## 既知の限界

- 署名は自チームの証明書。`csops` の CDHash / TeamID をサーバーが照合する場合は別途偽装が必要
- 拡張を残す場合、拡張側から見た親アプリの ID も偽装対象（NSBundle フックはプロセス内のみ）
- 一度 BAN されたゲストは再利用不可。検証は毎回新規ゲストで行う
