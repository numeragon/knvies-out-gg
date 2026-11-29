# split-ipa.ps1 - 元 IPA を Release 添付用に分割する（各 1.9GB 未満）
#
#   powershell -ExecutionPolicy Bypass -File tools/ci/split-ipa.ps1 -Ipa com.netease.ko_v232_und3fined.ipa
#
# 出力: cert/ipa.part.aa, ipa.part.ab, ... と cert/ipa-parts.txt（アップロード順）
param(
    [Parameter(Mandatory = $true)][string]$Ipa,
    [string]$OutDir = "cert",
    [int]$Bytes = 1992294400   # 1.9 GiB
)

$ErrorActionPreference = "Stop"
if (-not (Test-Path $Ipa)) { throw "IPA が見つかりません: $Ipa" }

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
Get-ChildItem $OutDir -Filter "ipa.part.*" -ErrorAction SilentlyContinue | Remove-Item -Force

$suffixes = @()
foreach ($a in [char[]]'abcdefghijklmnopqrstuvwxyz') { foreach ($b in [char[]]'abcdefghijklmnopqrstuvwxyz') { $suffixes += "$a$b" } }

$src = [IO.File]::OpenRead((Resolve-Path $Ipa))
$buf = New-Object byte[] (4MB)
$parts = @()
$i = 0
try {
    while ($src.Position -lt $src.Length) {
        $name = Join-Path $OutDir ("ipa.part." + $suffixes[$i])
        $parts += (Split-Path $name -Leaf)
        $dst = [IO.File]::Create($name)
        try {
            $written = 0L
            while ($written -lt $Bytes -and $src.Position -lt $src.Length) {
                $want = [Math]::Min($buf.Length, $Bytes - $written)
                $got = $src.Read($buf, 0, $want)
                if ($got -le 0) { break }
                $dst.Write($buf, 0, $got)
                $written += $got
            }
        } finally { $dst.Close() }
        $i++
    }
} finally { $src.Close() }

if ($i -lt 2) { Write-Host "分割不要（2GB 未満）。単体 URL で構いません。" }
Set-Content (Join-Path $OutDir "ipa-parts.txt") ($parts -join "`n")

Write-Host ""
Write-Host "作成: $($parts.Count) 個"
$parts | ForEach-Object { $p = Join-Path $OutDir $_; Write-Host ("  {0}  {1:N1} MB" -f $_, ((Get-Item $p).Length / 1MB)) }
Write-Host ""
Write-Host "次の手順:"
Write-Host "  1. https://github.com/numeragon/knvies-out-gg/releases/new で tag を付け、下書き保存"
Write-Host "  2. $OutDir\ipa.part.* を全部添付して公開"
Write-Host "  3. 各アセットの URL を ipa-parts.txt の順にカンマ区切りで secret IPA_PART_URLS へ"
