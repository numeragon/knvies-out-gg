# prepare-asc-key.ps1 - App Store Connect API キー(.p8)を検証して secret 用 base64 を作る
#
#   powershell -ExecutionPolicy Bypass -File tools/ci/prepare-asc-key.ps1 `
#       -P8 "C:\Users\me\Downloads\AuthKey_ABC123DEFG.p8"
#
# 出力された base64 を ASC_KEY_P8 に、ファイル名の ABC123DEFG を ASC_KEY_ID に登録する。
# Issuer ID は App Store Connect の「統合」画面の上部に表示される UUID を ASC_ISSUER_ID に入れる。
param(
    [Parameter(Mandatory = $true)][string]$P8
)

$ErrorActionPreference = "Stop"

function Find-OpenSSL {
    $cmd = Get-Command openssl -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    foreach ($p in @(
            "C:\Program Files\Git\usr\bin\openssl.exe",
            "C:\Program Files\Git\mingw64\bin\openssl.exe")) {
        if (Test-Path $p) { return $p }
    }
    throw "openssl が見つかりません"
}

if (-not (Test-Path $P8)) { throw ".p8 が見つかりません: $P8" }

$name = Split-Path $P8 -Leaf
if ($name -notmatch '^AuthKey_([A-Z0-9]{10})\.p8$') {
    Write-Warning "ファイル名が AuthKey_<10桁ID>.p8 の形式ではありません: $name"
}

$openssl = Find-OpenSSL
$head = (& $openssl pkey -in $P8 -noout -text 2>&1 | Out-String)
if ($head -notmatch 'id-ecPublicKey|P-256|prime256v1') {
    throw "PKCS#8 の EC 秘密鍵として読めません。中身を確認してください。"
}
Write-Host "OK: ECDSA P-256 秘密鍵として読み込めました"

$keyId = if ($name -match '^AuthKey_([A-Z0-9]{10})\.p8$') { $Matches[1] } else { "" }

$b64 = [Convert]::ToBase64String([IO.File]::ReadAllBytes((Resolve-Path $P8)))
Set-Clipboard -Value $b64

Write-Host ""
Write-Host "ASC_KEY_P8 にコピー済み（クリップボード $($b64.Length) 文字）"
if ($keyId) { Write-Host "ASC_KEY_ID : $keyId" } else { Write-Host "ASC_KEY_ID : ファイル名から判定できません（キー ID を手入力）" }
Write-Host "ASC_ISSUER_ID : App Store Connect『統合』画面上部の Issuer ID を貼り付け"
