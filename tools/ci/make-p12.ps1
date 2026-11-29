# make-p12.ps1 - Apple が発行した .cer と手元の鍵から .p12 を作り、secret 用の base64 を出す
#
#   powershell -ExecutionPolicy Bypass -File tools/ci/make-p12.ps1 `
#       -Cer cert\distribution.cer -Password 'P12のパスワード'
#
# 成功したら BUILD_CERT_P12 / BUILD_CERT_PASSWORD の 2 つの secret を登録する。
param(
    [Parameter(Mandatory = $true)][string]$Cer,
    [Parameter(Mandatory = $true)][string]$Password,
    [string]$Key = "cert\key.pem",
    [string]$OutDir = "cert"
)

$ErrorActionPreference = "Stop"

function Find-OpenSSL {
    $cmd = Get-Command openssl -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    foreach ($p in @(
            "C:\Program Files\Git\usr\bin\openssl.exe",
            "C:\Program Files\Git\mingw64\bin\openssl.exe",
            "C:\Program Files (x86)\Git\usr\bin\openssl.exe")) {
        if (Test-Path $p) { return $p }
    }
    throw "openssl が見つかりません。Git for Windows を入れるか、PATH に openssl を追加してください。"
}

if (-not (Test-Path $Cer)) { throw ".cer が見つかりません: $Cer" }
if (-not (Test-Path $Key)) { throw "秘密鍵が見つかりません: $Key（make-csr.ps1 で作ったもの）" }

$openssl = Find-OpenSSL
$pem = Join-Path $OutDir "cert.pem"
$p12 = Join-Path $OutDir "distribution.p12"

# Apple の .cer は DER。PEM へ変換
& $openssl x509 -inform DER -in $Cer -out $pem
if ($LASTEXITCODE -ne 0) {
    # すでに PEM のこともある
    & $openssl x509 -in $Cer -out $pem
    if ($LASTEXITCODE -ne 0) { throw ".cer を読めませんでした" }
}

# macOS の security import は PBES2/AES を受け付けないため 3DES + SHA1 で書き出す
& $openssl pkcs12 -export -certpbe PBE-SHA1-3DES -keypbe PBE-SHA1-3DES -macalg sha1 `
    -inkey $Key -in $pem -out $p12 -passout "pass:$Password" -name "Knives Out Distribution"
if ($LASTEXITCODE -ne 0) { throw ".p12 の作成に失敗しました" }

Write-Host ".p12 を作成しました: $p12"
Write-Host ""
Write-Host "BUILD_CERT_P12 にコピーする base64（クリップボードへ入れました）:"
[Convert]::ToBase64String([IO.File]::ReadAllBytes((Resolve-Path $p12))) | Set-Clipboard
Write-Host "  -> 登録済み: $p12"
Write-Host "BUILD_CERT_PASSWORD : $Password"
Write-Host ""
Write-Host "確認（macOS がある場合）:"
Write-Host "  ./tools/ci/check-signing.sh $p12 '$Password' profile.mobileprovision <bundle-id>"
