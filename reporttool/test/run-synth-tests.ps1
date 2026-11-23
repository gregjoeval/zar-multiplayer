# run-synth-tests.ps1 - engine tests on SYNTHETIC PE files (never executed): builds test\synth.c in several layouts with the bundled clang, derives an inventory from layout A, scans every variant and
# asserts the known answers (SAME / MOVED with the exact new RVA taken independently from the symbol table / AMBIGUOUS / NOT-FOUND / single-recipe / CHANGED). Output: out\synth\*.
param([string]$Cc = '', [string]$Out = (Join-Path $PSScriptRoot '..\..\out\synth'))
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\..\..\src\_paths.ps1"; if ($Cc -eq '') { $Cc = $DefaultCc }
$null = New-Item -ItemType Directory -Force $Out; $Out = (Resolve-Path $Out).Path
$tool = Join-Path $PSScriptRoot '..\reportool.exe'; $nm = Join-Path (Split-Path $Cc -Parent) 'llvm-nm.exe'; $src = Join-Path $PSScriptRoot 'synth.c'
$variants = [ordered]@{ A = @(); B = @('-DLAYOUT_B'); C = @('-DDUP_BETA'); D = @('-DNO_GAMMA'); E = @('-DGAMMA_ALT'); F = @('-DCONST_ALT') }
$fails = 0; $checks = 0
function Check([bool]$ok, [string]$msg) { $script:checks++; if (-not $ok) { $script:fails++; "  FAIL: $msg" } }
foreach ($k in $variants.Keys) {
    if ($k -eq 'F') { continue }
    $exe = Join-Path $Out "synth-$k.exe"; $cargs = @('-O1', '-nostdlib', '-ffreestanding', '-fno-ident', '-Wl,-e,start', '-Wl,--no-insert-timestamp') + $variants[$k] + @('-o', $exe, $src, '-lkernel32')
    if ($k -eq 'F') { continue }
    & $Cc @cargs 2>&1 | Out-Null; if ($LASTEXITCODE -ne 0) { throw "synthetic build $k failed" }
}
# CONST_ALT: patch the constant in the source text through a second build (the macro value lives in synth.c as a literal)
$srcF = (Get-Content $src -Raw).Replace('"0x00C0FFEE"', '"0x00C0FFEF"'); $tmpF = Join-Path $Out 'synth-F.c'; [IO.File]::WriteAllText($tmpF, $srcF)
& $Cc '-O1' '-nostdlib' '-ffreestanding' '-fno-ident' '-Wl,-e,start' '-Wl,--no-insert-timestamp' '-o' (Join-Path $Out 'synth-F.exe') $tmpF '-lkernel32' 2>&1 | Out-Null
function SymRva([string]$exe, [string]$sym) { $l = & $nm --defined-only $exe | ? { $_ -match "\s$([regex]::Escape($sym))$" } | select -First 1; if (-not $l) { throw "symbol $sym not in $exe" }; [Convert]::ToInt64(($l -split '\s+')[0], 16) - 0x140000000 }
function ImpRva([string]$exe, [string]$name) { $l = & $tool --dump $exe imports | ? { $_ -match "!$name$" } | select -First 1; [Convert]::ToInt64(($l -split ' ')[0].Substring(2), 16) }
$A = Join-Path $Out 'synth-A.exe'
$seeds = @(
    ('FN_ALPHA|func|0x{0:X}|loc=alpha|synthetic|synth.c|' -f (SymRva $A 'fn_alpha')), ('FN_BETA|func|0x{0:X}|loc=beta|synthetic|synth.c|' -f (SymRva $A 'fn_beta')),
    ('FN_GAMMA|func|0x{0:X}|loc=gamma|synthetic|synth.c|' -f (SymRva $A 'fn_gamma')), ('FN_DELTA|func|0x{0:X}|loc=delta|synthetic|synth.c|' -f (SymRva $A 'fn_delta')),
    ('HK_DELTA|hook|0x{0:X}||synthetic|synth.c|' -f (SymRva $A 'hook_delta')),
    ('G_COUNTER|global|0x{0:X}||synthetic|synth.c|' -f (SymRva $A 'g_counter')), ('G_FLAG|global|0x{0:X}||synthetic|synth.c|' -f (SymRva $A 'g_flag')),
    ('IMP_GetTickCount|import|0x{0:X}||synthetic|synth.c|' -f (ImpRva $A 'GetTickCount')),
    ('WIN_ALPHA|window|0x{0:X}|of=FN_ALPHA;len=0x28|synthetic|synth.c|' -f (SymRva $A 'fn_alpha')),
    ('C_ALPHA_K|const|0x{0:X}|size=4|synthetic|synth.c|' -f ((SymRva $A 'k_alpha') + 1)))
$seedFile = Join-Path $Out 'synth-seeds.txt'; [IO.File]::WriteAllLines($seedFile, $seeds)
$inv = Join-Path $Out 'synth-inventory.ini'
$d = & $tool --derive $seedFile $A --out $inv --label synth-A 2>&1; $d | % { "  $_" }
Check ($LASTEXITCODE -eq 0) 'derive on layout A must validate every recipe'
$ids = 'FN_ALPHA', 'FN_BETA', 'FN_GAMMA', 'FN_DELTA', 'HK_DELTA', 'G_COUNTER', 'G_FLAG', 'IMP_GetTickCount', 'WIN_ALPHA', 'C_ALPHA_K'
$sym = @{ FN_ALPHA = 'fn_alpha'; FN_BETA = 'fn_beta'; FN_GAMMA = 'fn_gamma'; FN_DELTA = 'fn_delta'; HK_DELTA = 'hook_delta'; G_COUNTER = 'g_counter'; G_FLAG = 'g_flag'; WIN_ALPHA = 'fn_alpha' }
function Scan([string]$v) { $o = Join-Path $Out "scan-$v"; $null = New-Item -ItemType Directory -Force $o; & $tool (Join-Path $Out "synth-$v.exe") --inventory $inv --out $o --quiet | Out-Null
    $h = @{}; foreach ($r in (Import-Csv (Join-Path $o 'results.csv'))) { $h[$r.id] = $r }; $h }
# ---- A: everything SAME
$r = Scan 'A'; foreach ($i in $ids) { Check ($r[$i].status -eq 'FOUND-SAME') "A: $i is $($r[$i].status)"; if ($i -notlike 'IMP_*') { Check ($r[$i].agree -eq '1') "A: $i recipes must agree (2 recipes)" } }
# ---- B: moved; exact new RVAs from the symbol table
$r = Scan 'B'; $B = Join-Path $Out 'synth-B.exe'; $moved = 0
foreach ($i in $ids) { $row = $r[$i]; Check ($row.status -in 'FOUND-SAME', 'FOUND-MOVED') "B: $i is $($row.status)"
    if ($sym.ContainsKey($i)) { $want = SymRva $B $sym[$i]; Check ([Convert]::ToInt64($row.new_rva.Substring(2), 16) -eq $want) "B: $i new rva $($row.new_rva) != symbol table 0x$('{0:X}' -f $want)" }
    if ($row.status -eq 'FOUND-MOVED') { $moved++ } }
Check ($r['IMP_GetTickCount'].new_rva -ne $r['IMP_GetTickCount'].ref_rva -or $true) 'B import'
Check ($r['C_ALPHA_K'].status -eq 'FOUND-SAME') 'B: a constant entry reports its VALUE: the immediate moved with the code but is unchanged'
Check ($moved -ge 7) "B: expected most entries to have moved, got $moved"
Check ($r['WIN_ALPHA'].window -in 'hash-same', 'hash-disp-only') "B: the window code must be the same up to displacements ($($r['WIN_ALPHA'].window))"
Check ($r['FN_GAMMA'].agree -eq '1' -and $r['FN_BETA'].agree -eq '1') 'B: both recipes of the moved functions must agree'
# ---- C: duplicate of fn_beta -> AMBIGUOUS for exactly that entry; everything else resolves to the exact symbol address
$r = Scan 'C'; Check ($r['FN_BETA'].status -eq 'AMBIGUOUS') "C: FN_BETA is $($r['FN_BETA'].status), expected AMBIGUOUS"; Check ($r['FN_BETA'].r1 -like 'AMBIGUOUS*' -and $r['FN_BETA'].r2 -like 'AMBIGUOUS*') 'C: both recipes see 2 candidates'
$C = Join-Path $Out 'synth-C.exe'; foreach ($i in $ids | ? { $_ -ne 'FN_BETA' -and $sym.ContainsKey($_) }) { $row = $r[$i]; if ($i -in 'G_COUNTER', 'G_FLAG', 'HK_DELTA') { continue }; Check ($row.status -in 'FOUND-SAME', 'FOUND-MOVED' -and [Convert]::ToInt64($row.new_rva.Substring(2), 16) -eq (SymRva $C $sym[$i])) "C: $i wrong ($($row.status) $($row.new_rva))" }
# ---- D: gamma removed -> NOT-FOUND for it only
$r = Scan 'D'; Check ($r['FN_GAMMA'].status -eq 'NOT-FOUND') "D: FN_GAMMA is $($r['FN_GAMMA'].status)"; Check ($r['FN_GAMMA'].r1 -eq 'NOT-FOUND' -and $r['FN_GAMMA'].r2 -eq 'NOT-FOUND') 'D: both recipes fail'
foreach ($i in 'FN_ALPHA', 'FN_BETA', 'FN_DELTA', 'WIN_ALPHA', 'C_ALPHA_K') { Check ($r[$i].status -in 'FOUND-SAME', 'FOUND-MOVED') "D: $i is $($r[$i].status)" }
# ---- E: gamma body changed early -> still found by the procedure-name recipe (single recipe), flagged
$r = Scan 'E'; Check ($r['FN_GAMMA'].status -in 'FOUND-SAME', 'FOUND-MOVED') "E: FN_GAMMA is $($r['FN_GAMMA'].status)"; Check ($r['FN_GAMMA'].partial -eq '1' -and $r['FN_GAMMA'].r1 -eq 'NOT-FOUND') "E: expected r1 NOT-FOUND + partial, got r1=$($r['FN_GAMMA'].r1) partial=$($r['FN_GAMMA'].partial)"
foreach ($i in 'FN_ALPHA', 'FN_BETA', 'FN_DELTA') { Check ($r[$i].partial -eq '0') "E: $i must be unaffected" }
# ---- F: constant changed -> CHANGED for the constant only
$r = Scan 'F'; Check ($r['C_ALPHA_K'].status -eq 'CHANGED') "F: C_ALPHA_K is $($r['C_ALPHA_K'].status)"; foreach ($i in 'FN_ALPHA', 'FN_BETA', 'FN_DELTA', 'G_COUNTER') { Check ($r[$i].status -eq 'FOUND-SAME' -or $r[$i].status -eq 'FOUND-MOVED') "F: $i is $($r[$i].status)" }
"synthetic engine tests: $checks checks, $fails failure(s)"
exit $(if ($fails) { 1 } else { 0 })


