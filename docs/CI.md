# GitHub Actions から TestFlight へアップロード

`.github/workflows/testflight.yml` は、リポジトリのソースから dylib をビルドし、
元 IPA に注入・署名して TestFlight へアップロードします。手動実行専用です。

```
Actions → "Build & upload to TestFlight" → Run workflow
```

## 0. 前提

- **Apple Developer Program（年 99 USD）** に加入済みの Apple ID（2 要素認証必須）
- App Store Connect でアプリを 1 つ作成できる状態
- 署名材料（CSR / p12 / profile / API キー）はここで作り方を示します。
  CSR と p12 は本リポジトリのスクリプトで生成できます。

### Bundle ID を先に決める

`com.netease.ko` は NetEase が App Store で使用中のため、**同じ Bundle ID のアプリを新規作成できません**。
独自のもの（例 `com.yourteam.knives`）を決めてください。ワークフローの入力 `bundle_id` に
その値を渡すと、署名前に `Info.plist` を書き換えます（未指定なら IPA のまま＝衝突します）。

以降は `BUNDLE_ID=com.yourteam.knives` を例にします。

## 1. 元 IPA の置き場所（3 通り）

復号済み IPA は約 2.4GB、注入後は約 2.9GB あり、GitHub の制約に引っかかります。

| 方法 | 向き | 設定 |
| --- | --- | --- |
| **A. 外部 URL**（推奨） | 社内ストレージ / R2 / S3 | 入力 `ipa_url` か secret `IPA_URL` |
| **B. 分割して Release 添付** | GitHub だけで完結 | secret `IPA_PART_URLS` にカンマ区切りの URL |
| **C. Git LFS でコミット** | 小規模運用 | `ipa/*.ipa` を LFS 追跡（無料枠 1GB/月では足りない） |

B の作り方（各パートを 2GB 未満に）:

```bash
split -b 1900m com.netease.ko_v232_und3fined.ipa ipa.part.
# 生成物を Release に添付 → 各アセットの URL をカンマ区切りで secret IPA_PART_URLS へ
```

Release アセットの URL は、アップロード後にブラウザで右クリック → 「リンクのアドレスをコピー」。
**署名付き URL が必要なストレージなら、有効期限を長めに**してください。

## 2. 各 secret の取得

`Settings → Secrets and variables → Actions`（または environment `testflight`）に登録します。
どれも**中身を git にコミットしない**でください。

### 2-1. `BUILD_CERT_P12` / `BUILD_CERT_PASSWORD`（配布証明書）

CSR（署名要求）はこのリポジトリのスクリプトで作れます。`cert/knives-out.csr` に
仮のメールアドレスで 1 本生成済みなので、自分のアドレスで作り直してください。

```powershell
Remove-Item -Recurse -Force cert
powershell -ExecutionPolicy Bypass -File tools/ci/make-csr.ps1 -Email you@example.com
```

1. 出力された `cert/knives-out.csr` をアップロードする
   https://developer.apple.com/account/resources/certificates/add → **Apple Distribution**
2. 生成された `.cer` をダウンロードし、同じ鍵で `.p12` にする

```powershell
powershell -ExecutionPolicy Bypass -File tools/ci/make-p12.ps1 `
  -Cer cert\distribution.cer -Password (New-Guid).Guid
```

成功すると base64 がクリップボードに入り、パスワードも表示されます。
`BUILD_CERT_P12` に base64、`BUILD_CERT_PASSWORD` にそのパスワードを登録してください。

> - `.p12` は macOS の `security import` が読めるよう 3DES/SHA1 で書き出しています（AES だと `MAC verification failed` になります）。
> - `cert/key.pem` は秘密鍵です。コミットしないでください（`.gitignore` 済み）。
> - 既存の配布証明書を使う場合は、管理者から**秘密鍵付きの .p12** を受け取る形でも構いません。
> - macOS ならキーチェーンアクセスの「認証局に証明書を要求」でも同じものが作れます。

### 2-2. `PROVISIONING_PROFILE`（App Store 用プロファイル）

1. 先に **Identifiers → ＋ → App IDs → App** で `com.yourteam.knives` を登録
2. **Profiles → ＋ → Distribution → App Store** → 上の App ID を選択
3. 2-1 で作った証明書を選択 → プロファイル名を付けて Generate → Download
4. base64 化して `PROVISIONING_PROFILE` に登録

```powershell
[Convert]::ToBase64String([IO.File]::ReadAllBytes("profile.mobileprovision")) | Set-Clipboard
```

> Ad Hoc / 開発用プロファイルでもビルドは通りますが、配信には **App Store 用**が必要です。

### 2-3. `ASC_KEY_ID` / `ASC_ISSUER_ID` / `ASC_KEY_P8`（アップロード用 API キー）

App Store Connect → **ユーザとアクセス → 統合（Integrations）→ App Store Connect API**。

1. 「キーを生成」→ 名前は任意（例 `ci-upload`）→ ロール **App Manager**（または Admin）
2. 表示される **Issuer ID** をコピー → `ASC_ISSUER_ID`
3. キー行の **キー ID** をコピー → `ASC_KEY_ID`
4. `AuthKey_XXXXXXXXXX.p8` をダウンロード（**この 1 回しか落とせません**）
5. base64 化して `ASC_KEY_P8` に登録（検証つきの補助スクリプトを使う）

```powershell
powershell -ExecutionPolicy Bypass -File tools/ci/prepare-asc-key.ps1 `
  -P8 "$env:USERPROFILE\Downloads\AuthKey_XXXXXXXXXX.p8"
```

キー ID はファイル名 `AuthKey_<10桁>.p8` から自動で表示されます。

> キーは最大 50 個。ロールは App Manager 以上が必要です。
> 漏れたら失効させ、新しいキーで secret を差し替えてください。


### 2-4. `PROFILE_NSE` / `PROFILE_VW` / `PROFILE_VWI`（拡張用・任意だが推奨）

元アプリの PlugIns（通知・ウィジェット拡張）を残すと再署名の差分が減ります。3 つ揃うと自動で有効化されます。

1. Identifiers で次の 3 つの App ID を登録（本体と同じチーム）
   - `<本体ID>.NSE`（Notification Service Extension）
   - `<本体ID>.VW`（VisionWidgetExtension）
   - `<本体ID>.VWI`（VisionWidgetIntent）
2. それぞれ **Distribution → App Store** プロファイルを作成し、本体と同じ配布証明書を選択
3. base64 にして secret へ（作り方は 2-2 と同じ）

未設定でもビルドは通ります（その場合 PlugIns は削除されます）。

## 3. ローカルでの事前確認（macOS・推奨）

```bash
chmod +x tools/ci/check-signing.sh
./tools/ci/check-signing.sh cert.p12 'YOURPASS' profile.mobileprovision com.yourteam.knives
```

`NG` が出たら、Bundle ID・証明書種別・プロファイル種別を見直してください。

## 4. 実行

```
Actions → "Build & upload to TestFlight" → Run workflow
  ipa_url        : (空なら secret / ipa/ を使用)
  bundle_id      : com.yourteam.knives
  build_number   : 空でOK（run_number が入ります）
  skip_upload    : 最初は true で署名検証まで
```

1 回目は `skip_upload: true` で通し、`Show signature` まで成功することを確認してから
アップロードしてください。

## 5. 実行時の挙動

1. dylib をビルド（zig 0.17.1 を `mlugg/setup-zig` で導入）
2. 元 IPA を取得して注入（`tools/inject.js`）
3. Bundle ID を差し替え、`CFBundleVersion` を採番
4. 一時キーチェーンに証明書とプロファイルを導入
5. Bundle ID とプロファイルの一致を検証（不一致なら署名前に停止）
6. `tools/sign.sh` で Frameworks 内 dylib から順に署名 → `.ipa` 再梱包
7. `xcrun altool --upload-app --apiKey ... --apiIssuer ...` でアップロード
8. キーチェーンと API キーを後始末（`always()`）


## 7. TestFlight 固有の落とし穴（実測済み）

復号 IPA をそのまま上げると以下の順に弾かれるため、ワークフロー側で自動処理しています。

| 症状 | 原因 | 対策（実装済み） |
| --- | --- | --- |
| macos-14 が即キャンセル | このアカウントでラベル未提供 | `runs-on: macos-latest` |
| zig がリンクで SIGSEGV | zig 0.17 の iOS リンク不具合 | macOS では Xcode の clang を使用 |
| ITMS-90163/90164（entitlements） | 元の entitlements が NetEase のチーム ID | プロファイルから entitlement を生成し自チーム ID に置換、PlugIns は削除 |
| ITMS-90125（binary invalid） | 復号で `__TEXT` の maxprot が 5、暗号範囲が 1 ページ不足 | `__TEXT` を RWX に戻し、cryptid 0 のまま暗号範囲を `__TEXT` 全体に正規化 |
| ITMS-90125（別件） | armv7 スライス入り framework | `lipo -thin arm64` で除去 |

参考: `-Wl,-encryptable` 相当の状態（cryptid 0 + RWX + 全範囲）が提出用の正解で、
cryptid 1 や cryptid 0 + 範囲ゼロでは通らないことを実測で確認しています。

## 6. 注意

- `macos-14`（Apple Silicon）を使用。実行 20〜40 分、転送量が大きいため従量課金に注意。
- 2.9GB の無署名 IPA は artifact の 2GB 制限に当たることがあります（失敗しても続行）。dylib は必ず残ります。
- `CFBundleVersion` の重複はアップロードで弾かれます。自動採番の `run_number` を使ってください。
- 処理完了まで数分〜十数分かかります。App Store Connect → TestFlight で状態を確認します。
- Bundle ID を変えると別アプリ扱いになりますが、ゲーム内ログインは影響を受けません。
