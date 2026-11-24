# run-mutation-tests.ps1 - mutation tests on COPIES of the reference exe (written to out\mut\, never executed, deleted afterwards). Each mutation must change exactly the entries it is
# supposed to change: the scan result of every entry (status, new rva, per-recipe results, flags) is compared with the unmutated scan.
param([string]$Exe = '', [string]$Out = (Join-Path $PSScriptRoot '..\..\out\mut'), [switch]$Keep)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\..\..\src\_paths.ps1"; if ($Exe -eq '') { $Exe = if ($env:ZAR_REFERENCE_EXE) { $env:ZAR_REFERENCE_EXE } else { Join-Path $GameCopy 'zombies-arent-real.exe' } }
$tool = (Resolve-Path (Join-Path $PSScriptRoot '..\retarget.exe')).Path; $inv = (Resolve-Path (Join-Path $PSScriptRoot '..\inventory.ini')).Path; $Exe = (Resolve-Path $Exe).Path
$null = New-Item -ItemType Directory -Force $Out; $Out = (Resolve-Path $Out).Path
$fails = 0; $checks = 0; function Check([bool]$ok, [string]$msg) { $script:checks++; if (-not $ok) { $script:fails++; "  FAIL: $msg" } }
$lat = [Text.Encoding]::GetEncoding(28591); $orig = [IO.File]::ReadAllBytes($Exe); $latin = $lat.GetString($orig)
# --- PE section table: rva -> file offset
$pe = [BitConverter]::ToInt32($orig, 0x3C); $ns = [BitConverter]::ToUInt16($orig, $pe + 6); $soh = [BitConverter]::ToUInt16($orig, $pe + 20); $secs = @()
for ($i = 0; $i -lt $ns; $i++) { $o = $pe + 24 + $soh + 40 * $i; $secs += [pscustomobject]@{ va = [BitConverter]::ToUInt32($orig, $o + 12); raw = [BitConverter]::ToUInt32($orig, $o + 20); size = [BitConverter]::ToUInt32($orig, $o + 16) } }
function Off([long]$rva) { foreach ($s in $secs) { if ($rva -ge $s.va -and $rva -lt $s.va + $s.size) { return [long]($s.raw + $rva - $s.va) } }; throw "rva 0x$('{0:X}' -f $rva) not in a section" }
# --- inventory entries (id -> recipes)
$ents = @{}; $cur = $null; foreach ($l in [IO.File]::ReadAllLines($inv)) { if ($l -match '^\[(.+)\]$') { $cur = @{ id = $Matches[1] }; if ($cur.id -ne 'META' -and -not $cur.id.StartsWith('ENUM ')) { $ents[$cur.id] = $cur } else { $cur = $null } } elseif ($cur -and $l -match '^([a-z0-9_]+)=(.*)$') { $cur[$Matches[1]] = $Matches[2] } }
function Scan([string]$exe, [string]$name, [switch]$Spans) {
    $o = Join-Path $Out "scan-$name"; $null = New-Item -ItemType Directory -Force $o; $a = @($exe, '--inventory', $inv, '--out', $o, '--quiet'); if ($Spans) { $a += '--spans' }; & $tool @a | Out-Null
    $h = @{}; foreach ($r in (Import-Csv (Join-Path $o 'results.csv'))) { $h[$r.id] = ($r.PSObject.Properties | % { $_.Value }) -join '|' }
    $sem = @{}; foreach ($r in (Import-Csv (Join-Path $o 'results-semantic.csv'))) { $sem[$r.name] = $r.status }
    @{ rows = $h; sem = $sem; dir = $o } }
function Mutate([string]$name, [scriptblock]$edit) { $b = [byte[]]$orig.Clone(); & $edit $b; $p = Join-Path $Out "m-$name.exe"; [IO.File]::WriteAllBytes($p, $b); $p }
function DiffResults($base, $new) { $c = New-Object System.Collections.Generic.List[string]; foreach ($k in $base.rows.Keys) { if ($base.rows[$k] -ne $new.rows[$k]) { $c.Add($k) } }; foreach ($k in $base.sem.Keys) { if ($base.sem[$k] -ne $new.sem[$k]) { $c.Add("semantic:$k") } }; ($c | Sort-Object) }
function Row($s, [string]$id) { $p = $s.rows[$id] -split '\|'; [pscustomobject]@{ status = $p[2]; partial = $p[6]; r1 = $p[9]; r2 = $p[10] } }
$base = Scan $Exe 'baseline' -Spans; $again = Scan $Exe 'baseline2'
Check ((DiffResults $base $again).Count -eq 0) 'determinism: two scans of the same exe must give identical results'
$allSame = ($base.rows.Values | ? { ($_ -split '\|')[2] -notin 'FOUND-SAME' }).Count; Check ($allSame -eq 0) 'baseline: every entry FOUND-SAME'
$spans = @{}; foreach ($r in (Import-Csv (Join-Path $base.dir 'spans.csv'))) { $spans[$r.id] = @($r.ranges -split ';' | ? { $_ } | % { $a = $_ -split '-'; , @([Convert]::ToInt64($a[0].Substring(2), 16), [Convert]::ToInt64($a[1].Substring(2), 16)) }) }
function Covering([long]$rva) { ($spans.Keys | ? { $e = $_; $spans[$e] | ? { $rva -ge $_[0] -and $rva -lt $_[1] } } | Sort-Object) }
$report = New-Object System.Collections.Generic.List[string]
function Report([string]$name, [string]$what, $expected, $actual) { $m = "mutation $name : $what`n    expected changed: $($expected -join ', ')`n    actually changed: $($actual -join ', ')"; $script:report.Add($m); $m }
# ---- M1: corrupt one concrete byte inside a located pattern (FN_LINK_SEND r1)
$id = 'FN_LINK_SEND'; $pat = [regex]::Match($ents[$id].r1, 'sig\("([^"]+)"\)').Groups[1].Value -split ' '; $k = 1; $m1lo = $spans[$id][0][0]; $site = $m1lo + $k
$p = Mutate 'pattern' { param($b) $b[(Off $site)] = $b[(Off $site)] -bxor 0x01 }; $s = Scan $p 'pattern'; $d = DiffResults $base $s; $exp = @(Covering $site)
Report 'pattern' "flip one unmasked byte of $id's r1 pattern at rva 0x$('{0:X}' -f $site)" $exp $d | % { $_ }
Check ($d -contains $id) 'M1: the entry whose pattern was corrupted must change'; $row = Row $s $id; Check ($row.r1 -eq 'NOT-FOUND' -and $row.status -eq 'FOUND-SAME' -and $row.partial -eq '1') "M1: r1 NOT-FOUND, r2 still finds it (single recipe), got r1=$($row.r1) status=$($row.status) partial=$($row.partial)"
foreach ($x in $d) { Check ($exp -contains $x) "M1: unexpected collateral change in $x" }
# ---- M1b: corrupt the pattern AND overwrite the anchor string -> NOT-FOUND (both recipes fail)
$anchorText = [regex]::Match($ents[$id].r2, 'locfn\("([^"]+)"\)').Groups[1].Value; $needle = $anchorText
$p = Mutate 'both' { param($b) $b[(Off $site)] = $b[(Off $site)] -bxor 0x01; $i = 0; while (($i = $latin.IndexOf($needle, $i, [StringComparison]::Ordinal)) -ge 0) { $o = $i; $b[$o] = [byte][char]'Q'; $i += $needle.Length } }
$s = Scan $p 'both'; $d = DiffResults $base $s; $row = Row $s $id; $expStr = @($ents.Keys | ? { $ents[$_].r1 -like "*locfn(`"$needle`"*" -or $ents[$_].r2 -like "*locfn(`"$needle`"*" -or $ents[$_].r3 -like "*locfn(`"$needle`"*" }) + $exp | Sort-Object -Unique
Report 'both' "flip the byte at 0x$('{0:X}' -f $site) and overwrite every '$needle' string" $expStr $d | % { $_ }
Check ($row.status -eq 'NOT-FOUND') "M1b: $id must be NOT-FOUND, got $($row.status)"; foreach ($x in $d) { Check ($expStr -contains $x) "M1b: unexpected collateral change in $x" }
# ---- M2: duplicate the pattern elsewhere (copy FN_LINK_SEND's r1 match into an int3 padding run) -> AMBIGUOUS
$len = $pat.Count; $dest = $null; foreach ($l in (& $tool --dump $Exe fnlist)) { $a = $l -split ' '; $b0 = [Convert]::ToInt64($a[0].Substring(2), 16); $e0 = [Convert]::ToInt64($a[1].Substring(2), 16); if ($b0 -gt 0x400000 -and ($e0 - $b0) -ge 64 -and [int]$a[3] -eq 0) { $dest = $b0; break } }
Check ($dest -ne $null) 'M2: found a function without any reference to hide the duplicate in'
$p = Mutate 'dup' { param($b) [Array]::Copy($orig, (Off $m1lo), $b, (Off $dest), $len) }; $s = Scan $p 'dup'; $d = DiffResults $base $s; $row = Row $s $id
Report 'dup' "copy the $len bytes of $id's r1 match over the start of the unreferenced function at rva 0x$('{0:X}' -f $dest)" @($id) $d | % { $_ }
Check ($row.status -eq 'AMBIGUOUS' -and $row.r1 -like 'AMBIGUOUS*') "M2: $id must become AMBIGUOUS, got $($row.status) r1=$($row.r1)"; foreach ($x in $d) { Check ($x -eq $id) "M2: unexpected collateral change in $x" }
# ---- M3: change an enum member name in .odinti (rdata string) -> that enum CHANGED, no entry changes
$mem = 'Menu_Hold'; $p = Mutate 'enum' { param($b) $i = 0; $n = 0; while (($i = $latin.IndexOf($mem, $i, [StringComparison]::Ordinal)) -ge 0) { $b[$i] = [byte][char]'X'; $n++; $i += $mem.Length }; if ($n -eq 0) { throw 'member not found' } }
$s = Scan $p 'enum'; $d = DiffResults $base $s; Report 'enum' "rename the member $mem (every occurrence of the string)" @('semantic:enum:main.Coop_Op') $d | % { $_ }
Check ($s.sem['enum:main.Coop_Op'] -eq 'CHANGED') 'M3: enum main.Coop_Op must be CHANGED'; foreach ($x in $d) { Check ($x -eq 'semantic:enum:main.Coop_Op') "M3: unexpected collateral change in $x" }
# ---- M4: change the protocol constant (9 -> 10 at the cmp immediate) -> CHANGED for that constant only
$cp = [Convert]::ToInt64($ents['C_PROTO_VERSION'].rva.Substring(2), 16); $p = Mutate 'proto' { param($b) $b[(Off $cp)] = 10 }; $s = Scan $p 'proto'; $d = DiffResults $base $s
Report 'proto' "change the Hello version compare immediate at 0x$('{0:X}' -f $cp) from 9 to 10" @('C_PROTO_VERSION', 'semantic:const:C_PROTO_VERSION') $d | % { $_ }
Check ((Row $s 'C_PROTO_VERSION').status -eq 'CHANGED') 'M4: C_PROTO_VERSION must be CHANGED'; foreach ($x in $d) { Check ($x -in 'C_PROTO_VERSION', 'semantic:const:C_PROTO_VERSION') "M4: unexpected collateral change in $x" }
# ---- M5: change code inside a verified window (one byte in the middle of WIN_COOP_SAY's function body): hash CHANGED, review flag
$w = 'WIN_COOP_SAY'; $wl = [Convert]::ToInt64($ents[$w].rva.Substring(2), 16); $site5 = $wl + 0x100
$p = Mutate 'window' { param($b) $b[(Off $site5)] = $b[(Off $site5)] -bxor 0x40 }; $s = Scan $p 'window'; $d = DiffResults $base $s; $exp5 = @(Covering $site5)
Report 'window' "flip one byte at 0x$('{0:X}' -f $site5) inside the $w window" $exp5 $d | % { $_ }
Check ($d -contains $w) 'M5: the window entry must change'; $wr = ($s.rows[$w] -split '\|'); Check ($wr[8] -eq 'hash-CHANGED' -and $wr[7] -eq '1') "M5: window must report hash-CHANGED + review, got $($wr[8]) review=$($wr[7])"; foreach ($x in $d) { Check ($exp5 -contains $x) "M5: unexpected collateral change in $x" }
# ---- M6: enum member comparison. The reference side is edited in a copy of the inventory (the exe stays the unmutated reference), so each case is "inventory enum -> what the exe has"; the report text must name exactly the difference
$invLines = [IO.File]::ReadAllLines($inv); $enumRef = @{}; for ($i = 0; $i -lt $invLines.Count - 1; $i++) { if ($invLines[$i] -match '^\[ENUM (.+)\]$') { $enumRef[$Matches[1]] = $invLines[$i + 1].Substring(8) } }
function EnumCase([string]$enum, [string]$members, [string]$name) {
    $ii = Join-Path $Out "inv-$name.ini"; $o = Join-Path $Out "scan-$name"; $ol = New-Object System.Collections.Generic.List[string]; $hit = $false
    for ($i = 0; $i -lt $invLines.Count; $i++) { if ($invLines[$i] -eq "[ENUM $enum]") { $ol.Add($invLines[$i]); $ol.Add("members=$members"); $i++; $hit = $true } else { $ol.Add($invLines[$i]) } }
    if (-not $hit) { throw "enum $enum not in the inventory" }; [IO.File]::WriteAllLines($ii, $ol, (New-Object Text.UTF8Encoding($false))); & $tool $Exe --inventory $ii --out $o --quiet | Out-Null
    $m = [regex]::Match([IO.File]::ReadAllText((Join-Path $o 'report.txt')), "(?m)^\s*enum $([regex]::Escape($enum))\s+(\S+)(?: : (.*?))?\r?$"); if (-not $m.Success) { throw "no report line for $enum" }
    [pscustomobject]@{ status = $m.Groups[1].Value; detail = $m.Groups[2].Value } }
function EnumCheck([string]$name, [string]$enum, [string]$members, [string]$status, [string]$detail) { $r = EnumCase $enum $members $name; Check ($r.status -eq $status -and $r.detail -eq $detail) "M6 $name : expected $status '$detail', got $($r.status) '$($r.detail)'"; $script:report.Add("mutation enum-$name : $enum -> $($r.status) '$($r.detail)'") }
$dk = @($enumRef['main.Deploy_Kind'] -split ','); $si = @($enumRef['main.Stock_Item'] -split ','); Check ($dk.Count -ge 5) 'M6: Deploy_Kind must have its 5 members in the inventory'; Check ($si.Count -ge 39) 'M6: Stock_Item must have its 39 members in the inventory'
$last = $dk[-1]; $lastName = $last.Split('=')[0]; $lastVal = [int]$last.Split('=')[1]
EnumCheck 'unchanged' 'main.Deploy_Kind' $enumRef['main.Deploy_Kind'] 'OK' ''
EnumCheck 'appended' 'main.Deploy_Kind' (($dk[0..($dk.Count - 2)]) -join ',') 'CHANGED' "added $last"
EnumCheck 'inserted' 'main.Deploy_Kind' ((@($dk[0..1]) + @($dk[3..4] | % { $p = $_.Split('='); "$($p[0])=$([int]$p[1] - 1)" })) -join ',') 'CHANGED' "value changed $($dk[3].Split('=')[0]): 2 -> 3; value changed $lastName`: $($lastVal - 1) -> $lastVal; added $($dk[2])"
EnumCheck 'removed' 'main.Deploy_Kind' ($enumRef['main.Deploy_Kind'] + ',Extra=9') 'CHANGED' 'removed Extra=9'
EnumCheck 'renamed' 'main.Deploy_Kind' ($enumRef['main.Deploy_Kind'].Replace($dk[2].Split('=')[0] + '=', 'Tank=')) 'CHANGED' "renamed Tank -> $($dk[2].Split('=')[0]) (=2)"
EnumCheck 'valuechanged' 'main.Deploy_Kind' ($enumRef['main.Deploy_Kind'].Replace($dk[3], $dk[3].Split('=')[0] + '=7')) 'CHANGED' "value changed $($dk[3].Split('=')[0]): 7 -> 3"
EnumCheck 'stock-unchanged' 'main.Stock_Item' $enumRef['main.Stock_Item'] 'OK' ''
EnumCheck 'stock-appended' 'main.Stock_Item' (($si[0..($si.Count - 2)]) -join ',') 'CHANGED' "added $($si[-1])"
EnumCheck 'stock-first-added' 'main.Stock_Item' (($si[1..($si.Count - 1)]) -join ',') 'CHANGED' "added $($si[0])"
EnumCheck 'stock-removed' 'main.Stock_Item' ($enumRef['main.Stock_Item'] + ',Extra=39') 'CHANGED' 'removed Extra=39'
EnumCheck 'stock-renamed' 'main.Stock_Item' ($enumRef['main.Stock_Item'].Replace($si[20].Split('=')[0] + '=', 'Renamed_Member=')) 'CHANGED' "renamed Renamed_Member -> $($si[20].Split('=')[0]) (=$($si[20].Split('=')[1]))"
EnumCheck 'stock-order' 'main.Stock_Item' ((@($si[1]) + @($si[0]) + @($si[2..($si.Count - 1)])) -join ',') 'CHANGED' 'same members, different order'
$lines = New-Object System.Collections.Generic.List[string]; $lines.Add("mutation tests: $checks checks, $fails failure(s)"); $report | % { $lines.Add($_) }; [IO.File]::WriteAllLines((Join-Path $Out '..\mutation-report.txt'), $lines)
$lines | % { $_ }
if (-not $Keep) { Get-ChildItem $Out -Filter 'm-*.exe' | Remove-Item -Force }
exit $(if ($fails) { 1 } else { 0 })





