$p = 'C:\ko\cheat\src\cloak.c'
$s = [IO.File]::ReadAllText($p)
$nl = "`r`n"

# 1) install 冒頭の ko_sym 解決を丸ごと interpose 用へ置換
$a = $s.IndexOf('    o_stat = (fn_path)ko_sym("stat");')
$b = $s.IndexOf('    /* libc */')
Write-Host ("a=$a b=$b"); if ($a -lt 0 -or $b -lt 0) { exit 1 }
$tail = [IO.File]::ReadAllText('C:\ko\install_tail.txt').Replace("`r`n", "`r`n")
$s = $s.Substring(0, $a) + $tail + $s.Substring($b + '    /* libc */'.Length)

# 2) interpose 表を install の直前に挿入
$tbl = [IO.File]::ReadAllText('C:\ko\interpose.txt').Replace("`r`n", "`r`n")
$anchor = 'void ko_cloak_install(void)'
$i = $s.IndexOf($anchor)
if ($i -lt 0) { Write-Host "anchor miss"; exit 1 }
$s = $s.Substring(0, $i) + $tbl + $s.Substring($i)

[IO.File]::WriteAllText($p, $s)
Write-Host "spliced"
