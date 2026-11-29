# Knives Out iOS overlay (ESP + Aimbot)

荒野行動（com.netease.ko v232 / 復号化済み IPA）向けの外部オーバーレイ型チートです。
ゲームバイナリへ dylib を注入し、`TestFlight / 開発署名で配布できる IPA` を作れる状態まで
自動化しています。

- ジャンル: ESP（ボックス / 塗り / 名前 / 距離 / HP / スナップライン / スケルトン）、Aimbot（FOV 円、距離フィルタ、視認のみ、スムージング）
- UI: 画面左上の ☰ をタップでメニュー（ESP / AIM / MISC の 3 タブ）。ドラッグでスクロール、設定は自動保存
- 位置情報は **ゲーム内 Python（CPython）** から取得、描画は CoreGraphics のオーバーレイウィンドウ
- バンドル改変を隠すステルス層つき（9 章）

---

## 1. できあがるもの

```
build/
  KnivesOverlay.dylib              ← 注入するオーバーレイ本体（arm64, platform=iOS）
  KnivesOut_cheat_unsigned.ipa     ← 注入済み IPA（**未署名**）
  payload/Payload/Game.app/...     ← 展開済み Payload（macOS での署名作業用）
```

`KnivesOut_cheat_unsigned.ipa` はそのままではインストールできません。**必ず署名**してください（手順 3）。

## 2. リビルド方法（Windows）

必要: Node.js 18+、zig 0.17（`ZIG` 環境変数で zig.exe を指定）

```powershell
$env:ZIG = "C:\path\to\zig.exe"
node tools/build.js                                   # dylib ビルド（ペイロード埋め込み込み）
node tools/inject.js com.netease.ko_v232_und3fined.ipa # IPA へ注入 + 再梱包
```

`tools/build.js` は `cheat/payload/esp.py` を C 文字列へ変換してから dylib をビルドします。
`tools/inject.js` は以下を行います。

1. IPA を `build/payload` へ展開
2. `Game` の Mach-O ヘッダ末尾の**ゼロパディング**に `LC_LOAD_DYLIB @rpath/KnivesOverlay.dylib` を上書き追加
   （セクションのファイルオフセットを動かさないので、コード内の PC 相対参照は一切変化しない）
3. `Frameworks/KnivesOverlay.dylib` を配置
4. `_CodeSignature` と `META-INF` を削除
5. Unix パーミッションを保持したまま zip を自前生成（`Game` と dylib は 0755）

## 3. 署名（macOS 必須）

### 3-A. 実機テスト（開発署名）

```bash
# プロファイルは KO_PROFILE で明示するか、~/Library/MobileDevice/Provisioning Profiles に置く
chmod +x tools/sign.sh
./tools/sign.sh build/KnivesOut_cheat_unsigned.ipa build/KnivesOut_signed.ipa \
  "Apple Development: you@example.com (XXXXXXXXXX)"

# インストール（iOS 16 以降はデベロッパモードを有効に）
xcrun devicectl device install app --device <UDID> build/KnivesOut_signed.ipa
```

Sideloadly / Zsign / TrollStore でも可（Frameworks 内 dylib まで署名されるものを使う）。

### 3-B. TestFlight

TestFlight は **App Store 配布用プロファイル + 配布証明書**が必要です。

1. App Store Connect でアプリを新規作成（Bundle ID はこの IPA の `Info.plist` の
   `CFBundleIdentifier` と同じもの）
2. App Store 用プロビジョニングプロファイルを作成（`KO_PROFILE` で指定）
3. 配布証明書で署名:

```bash
./tools/sign.sh build/KnivesOut_cheat_unsigned.ipa build/KnivesOut_dist.ipa \
  "Apple Distribution: Your Team (XXXXXXXXXX)"
```

4. Transporter.app（または `xcrun altool --upload-app -f build/KnivesOut_dist.ipa -t ios --apiKey ... --apiIssuer ...`）でアップロード
5. App Store Connect でビルドの処理完了を待ち、内部テストへ追加

> 注意
> - 配布プロファイルでも審査に出さない「内部テスト」ならビルドは通りやすいが、**復号バイナリ由来なので FairPlay は外れた状態**。難読化や追加暗号はかけていません。
> - `CFBundleVersion` が既存と重複するとアップロードが弾かれる。`Info.plist` の `CFBundleVersion` を上げるか、別 Bundle ID にしてください。
> - TestFlight は最大 90 日で期限切れ。継続利用は再アップロード。

### 3-C. GitHub Actions で自動アップロード

macOS が無い場合は CI で署名〜TestFlight まで実行できます。
手順・secret の作り方は **docs/CI.md** を参照してください。

```
Actions → "Build & upload to TestFlight" → Run workflow
```
> TestFlight では復号 IPA 由来の検出（ITMS-90125 等）を避けるため、署名時に
> `__TEXT` を RWX に戻し暗号範囲を正規化、armv7 スライス除去、entitlements の自チーム化、
> PlugIns 削除を自動で行います（`docs/CI.md` 7 章）。

## 4. 仕組み

### 4-1. オーバーレイ

`cheat/src/ui.c` — 透過 `UIWindow`（windowLevel 12）をシーンにぶら下げ、`CADisplayLink` で毎フレーム再描画。
ルートビューの `-hitTest:withEvent:` はメニュー領域以外 `nil` を返すので、ゲームのタッチはそのまま通ります。

### 4-2. Python ブリッジ

`cheat/src/py.c` — ゲームは CPython を静的リンクしておりシンボルは全て剥奪済みのため、
**文字列リテラル → adrp/add 参照 → 関数先頭** の順で実行時にシンボルを解決します。
各候補は命令パターンで検証（`_PyEval_EvalFrameDefault` / `PyUnicode_FromStringAndSize` /
`Py_BuildValue` / `PyObject_Call` / `PyDict_GetItem`）。

解決できたら `_PyEval_EvalFrameDefault` の先頭 16 バイトを絶対分岐（`ldr x16,#8; br x16`）で
自前トランポリンへ差し替え、インタプリタフレームから `f_globals` / `f_builtins` を回収して
`exec(src, globals, globals)` でペイロードを実行します。以降は 128 フレームごと（最大 30Hz）に
`__ko_tick()` を呼びます。

v232 では解決先は次のとおり（自動解決に失敗した場合の参考値・スライド加算前のファイルオフセット）:

| シンボル | offset |
| --- | --- |
| `_PyEval_EvalFrameDefault` | `0x299cc50` |
| `PyUnicode_FromStringAndSize` | `0x2b02b4c` |
| `_Py_BuildValue` | `0x2a52cf4` |
| `PyObject_Call` | `0x2b94ee4` |
| `PyDict_GetItem` | `0x29dcf54` |

### 4-3. データ受け渡し

`ko_sh`（`cheat/src/ko.h`）を dylib からエクスポートし、Python 側は `ctypes` で
`in_dll` して同じ構造体を直接読み書きします（C 側の変換関数不要）。
カメラ情報・エンティティ配列を Python が書き、C が描画、メニュー状態は C が書き Python が読む。

### 4-4. ゲーム API の探索

`cheat/payload/esp.py` は `sys.modules` を走査して
`all_player` / `player_list` / `soldier` 等の名前のコレクション、`mainplayer` 等のローカルプレイヤー、
`world_to_screen` / `rotate` 等の関数、`yaw/pitch` を持つカメラを探します。
見つからない場合は自前の簡易投影で描画します。

## 4-5. メニュー

左上の ☰ をタップすると設定パネルが開きます。ヘッダをドラッグで移動、X で閉じます。

- **ESP**: マスター / ボックス / ボックス幅 / 塗り / 名前 / 距離 / HP バー / スナップライン / スケルトン / 各色（10 色パレットをタップで循環）
- **AIM**: マスター / 強さ / Humanize（±度の揺らぎ）/ 反応遅延 ms / FOV 半径 / 最大距離 / ターゲット部位（head, chest, feet）/ 優先度（クロスヘア, 距離, 残 HP）/ 視認のみ / ダウン除外 / AIM リセット
- **MISC**: ステルス / チーム ID 偽装 / ランダム化 / 偽装値 / 再抽選 / API ダンプ / 保存 / 全リセット

スライダーは行を左右にドラッグで調整、ボタン行はタップで値を送ります。

### チーム ID 偽装

`MISC` の **Team id spoof** で自プレイヤー（および `team_id` / `camp` / `group` 等を持つゲーム側オブジェクト）のチーム ID を任意値に書き換えます。`Randomise id` で一定間隔ごとに値を振り直し、`Re-roll id` で即時に再抽選できます。ESP の味方判定は偽装前の実値を保持して行うため、偽装しても味方/敵の色分けは崩れません。
## 5. 不具合切り分け / デバッグ

- メニュー下部に `py:run / idle / ERR`、tick 数、エンティティ数、`ko_sh.log` が出ます
- `py:ERR` のときは log に理由（`cpython api not resolved` など）が出ます
- メニューの **Dump API** を押すと `Documents/kodump.txt` に
  `sys.modules` の全モジュール名と属性名を書き出します。
  Xcode の Devices か Filza で吸い上げて送ってもらえれば、実際の API 名に合わせて
  `esp.py` の候補リストを確定できます。
- `ESP` は出るが位置がズレる → カメラ行列/投影の推定が外れています。dump から
  正式な `world_to_screen` を特定してください。
- ゲームが起動直後に落ちる/ファイルが読めない → メニューの **Stealth** を OFF にして切り分け。

## 6. 更新（新バージョン対応）

- `Game` のビルドが変わると文字列が消えることがあります。その場合は `py.c` の `ko_resolve` 呼び出しの
  ヒント文字列を新しいバイナリの近い文言に差し替えてください。
- `inject.js` は `@rpath/KnivesOverlay.dylib` を追加するだけなので、IPA が変わってもそのまま使えます。

## 7. ディレクトリ

```
cheat/src/df.h        SDK 非依存の宣言（-undefined dynamic_lookup 前提）
cheat/src/ko.h        共有構造体・プロトタイプ
cheat/src/hook.c      汎用インラインフック（__TEXT 内トランポリン）
cheat/src/cloak.c     検出回避（dyld / ファイル / ヘッダ / コード偽装）
cheat/src/py.c        CPython 解決 + フック + ペイロード実行
cheat/src/tramp.S     フックトランポリン
cheat/src/ui.c        ウィンドウ / メニュー / ESP 描画
cheat/src/start.c     コンストラクタ
cheat/payload/esp.py  Python ペイロード（探索・ESP データ・Aimbot）
tools/build.js        dylib ビルド（zig cc, aarch64-ios）
tools/inject.js       IPA 注入・再梱包
tools/sign.sh         macOS 署名
tools/ci/             CI 用（IPA 取得・バージョン更新・署名プリフライト）
.github/workflows/    TestFlight アップロード
docs/CI.md           CI セットアップ手順
```

## 8. 既知の制約

- iOS 実機での動作確認は未実施（Windows 環境のため）。初回は 5 章の手順でログを取得してください。
- Aimbot のカメラ操作は `rotate` / `set_yaw` 系の API がある場合のみ有効。無い場合は ESP のみ。

## 9. ステルス（改造検出対策）

NetEase の対チートはバンドル改変（追加 dylib・ヘッダ改変・コード改変）を検出して
アカウント停止に至ることがあるため、`cheat/src/cloak.c` で次を偽装します。

| 検出経路 | 対策 |
| --- | --- |
| `_dyld_image_count` / `_dyld_get_image_name` / `_dyld_get_image_header` / `_dyld_get_image_vmaddr_slide` | 自イメージを一覧から除外（インデックス詰め直し、`__dyld_*` 版も同時） |
| `dladdr()` | 自イメージのアドレスはメイン実行ファイル扱いに |
| `stat` / `lstat` / `fstatat` / `access` / `open` / `openat` / `fopen` | 自 dylib・設定ファイル・dump を ENOENT に |
| `readdir` / `NSFileManager contentsOfDirectoryAtPath:` / `fileExistsAtPath:` / `attributesOfItemAtPath:` | Frameworks の一覧から自 dylib を除去 |
| `read` / `pread` / `fread` / `memcpy` / `memmove` / `memcmp` | メイン実行ファイルの先頭ヘッダを**注入前の状態**で返す（追加した LC を伏せる） |
| 同上 | フックで書き換えた関数の先頭 16 バイトを元の命令で返す |

スナップショットは起動時に実ファイルを読み、注入した `LC_LOAD_DYLIB` を消して
整合の取れた旧ヘッダを再構成します（オフライン検証で差分 0 バイトを確認済み）。
注入ファイルのサイズは元と同一、`mtime` 以外のメタデータも変化していません。

メニューの **Stealth** で ON/OFF できます（既定 ON）。OFF にすると完全に素通しになります。

### まだ伏せられないもの

- 署名は自分（開発/配布証明書）のものなので、**署名チーム ID まで照合**されると不一致。
  その場合は `embedded.mobileprovision` の偽装が別途必要です。
- mmap したページを自前ループでハッシュ化された場合は `memcpy` フックが効きません
  （`NSData` 経由の読み出しなら概ね効きます）。
- 一度 BAN されたアカウントの履歴は消えないため、**新規アカウントで検証**してください。
  原理的に通信を変えない ESP 単体が最も検出要素が少なく、Aimbot を常用するなら
  Smooth 3〜5 程度で「人の動き」に寄せるのが安全側です。
