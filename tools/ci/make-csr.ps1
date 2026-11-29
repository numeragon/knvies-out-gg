# make-csr.ps1 - 配布証明書用の CSR（署名要求）と秘密鍵を作る
#
#   powershell -ExecutionPolicy Bypass -File tools/ci/make-csr.ps1 -Email you@example.com
#
# 出力（cert/ 配下・コミットしない）:
#   key.pem   … 秘密鍵。p12 化まで厳重に保管する
#   knives-out.csr … これを Developer ポータルへアップロードする
param(
    [Parameter(Mandatory = $true)][string]$Email,
    [string]$CommonName = "Knives Out Distribution",
    [string]$Country = "JP",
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

$openssl = Find-OpenSSL
Write-Host "openssl: $openssl"

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$key = Join-Path $OutDir "key.pem"
$csr = Join-Path $OutDir "knives-out.csr"

if (Test-Path $key) {
    Write-Host "既存の秘密鍵 $key を使います（作り直すなら削除してから実行）"
} else {
    & $openssl genrsa -out $key 2048
    if ($LASTEXITCODE -ne 0) { throw "秘密鍵の生成に失敗しました" }
    Write-Host "秘密鍵を作成: $key"
}

$subj = "/emailAddress=$Email/CN=$CommonName/C=$Country"
& $openssl req -new -key $key -out $csr -subj $subj -sha256
if ($LASTEXITCODE -ne 0) { throw "CSR の生成に失敗しました" }

Write-Host ""
Write-Host "CSR を作成しました: $csr"
Write-Host ""
Write-Host "次の手順:"
Write-Host "  1. https://developer.apple.com/account/resources/certificates/add"
Write-Host "     → Apple Distribution を選択 → この CSR をアップロード"
Write-Host "  2. 生成された .cer をダウンロードして tools/ci/make-p12.ps1 に渡す"
Write-Host "     powershell -ExecutionPolicy Bypass -File tools/ci/make-p12.ps1 -Cer cert\distribution.cer -Password '任意のパスワード'"
Write-Host ""
Write-Host "cert\key.pem は絶対にコミットしないこと。"
