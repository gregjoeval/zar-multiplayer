# run-all-tests.ps1 - everything that can be checked WITHOUT a second game build, in one go (PowerShell 5.1). Needs the game exe v0.44.0 (default: zombies-arent-real.exe in the game copy, see src\_paths.ps1; or set ZAR_REFERENCE_EXE).
#   1 self-test: scan the reference exe -> 100 % FOUND-SAME, no ambiguity, every two-recipe entry agrees, semantic checks OK; totals by kind
#   2 cross-check inventory <-> sources (original stage-21 sources, only meaningful for the old v0.43.1 inventory, skipped unless ZAR_ORIGINAL_SRC is set: literals covered both ways; stage-22 sources: macros used, nothing address-like left)
#   3 gameaddr-check: the generated header equals the values pinned in src\mod\gameaddr_frozen.h (compile-time asserts)
#   4 synthetic-PE engine tests   5 mutation tests on copies of the reference exe
# Output: out\selftest\*, out\crosscheck-*.txt, out\synth\*, out\mutation-report.txt, out\all-tests-summary.txt. Exit code 0 = all passed.
param([string]$Exe = '', [string]$Out = (Join-Path $PSScriptRoot '..\out'))
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\..\src\_paths.ps1"; if ($Exe -eq '') { $Exe = if ($env:ZAR_REFERENCE_EXE) { $env:ZAR_REFERENCE_EXE } else { Join-Path $GameCopy 'zombies-arent-real.exe' } }
$null = New-Item -ItemType Directory -Force $Out; $Out = (Resolve-Path $Out).Path; $Exe = (Resolve-Path $Exe).Path
$tool = Join-Path $PSScriptRoot 'retarget.exe'; $inv = Join-Path $PSScriptRoot 'inventory.ini'; $sum = New-Object System.Collections.Generic.List[string]; $bad = 0
function Step([string]$name, [bool]$ok, [string]$detail) { $s = "{0,-58} {1}  {2}" -f $name, $(if ($ok) { 'PASS' } else { 'FAIL' }), $detail; $script:sum.Add($s); $s; if (-not $ok) { $script:bad++ } }
# 1 self-test
$sd = Join-Path $Out 'selftest'; $sw = [Diagnostics.Stopwatch]::StartNew(); & $tool $Exe --inventory $inv --out $sd --spans --quiet; $sw.Stop()
$rows = @(Import-Csv (Join-Path $sd 'results.csv')); $notSame = @($rows | ? { $_.status -ne 'FOUND-SAME' }); $notAgree = @($rows | ? { $_.r2 -ne '' -and $_.agree -ne '1' }); $part = @($rows | ? { $_.partial -eq '1' -or $_.review -eq '1' })
Step 'self-test: every entry FOUND-SAME' ($notSame.Count -eq 0) "$($rows.Count) entries, $($notSame.Count) not same, scan time $([int]$sw.Elapsed.TotalMilliseconds) ms"
Step 'self-test: all recipes agree where two or more exist' ($notAgree.Count -eq 0) "$(@($rows | ? { $_.r2 -ne '' }).Count) multi-recipe entries, $($notAgree.Count) disagree"
Step 'self-test: no single-recipe / review flags' ($part.Count -eq 0) "$($part.Count) flagged"
$sem = @(Import-Csv (Join-Path $sd 'results-semantic.csv')); Step 'self-test: semantic checks (enums, constants) all OK' (@($sem | ? { $_.status -ne 'OK' }).Count -eq 0) "$($sem.Count) checks"
$sum.Add('  totals by kind (reference exe):'); foreach ($k in ($rows | Group-Object kind)) { $sum.Add(('    {0,-8} {1,3} entries, {2} FOUND-SAME, {3} with two or more recipes' -f $k.Name, $k.Count, @($k.Group | ? { $_.status -eq 'FOUND-SAME' }).Count, @($k.Group | ? { $_.r2 -ne '' }).Count)) }
$hdr = Join-Path $PSScriptRoot '..\src\mod\gameaddr.generated.h'; $same = (Get-Content (Join-Path $sd 'gameaddr.generated.h') -Raw) -eq (Get-Content $hdr -Raw); Step 'generated header == the header the sources are built with' $same 'src\mod\gameaddr.generated.h'
# 2 cross-checks
# the original (stage-21) sources are not in this repository: this step runs only when ZAR_ORIGINAL_SRC points at a copy of them
if ($env:ZAR_ORIGINAL_SRC -and (Test-Path $env:ZAR_ORIGINAL_SRC)) { & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'crosscheck.ps1') -Src $env:ZAR_ORIGINAL_SRC -Mode original -Report (Join-Path $Out 'crosscheck-original.txt') | Out-Null; Step 'cross-check inventory <-> original (stage-21) sources' ($LASTEXITCODE -eq 0) 'out\crosscheck-original.txt' } else { $sum.Add('cross-check inventory <-> original (stage-21) sources   SKIPPED  (ZAR_ORIGINAL_SRC not set; sources not in this repository)'); 'cross-check against the original sources: SKIPPED' }
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'crosscheck.ps1') -Src (Join-Path $PSScriptRoot '..\src') -Mode centralised -Report (Join-Path $Out 'crosscheck-centralised.txt') | Out-Null; Step 'cross-check inventory <-> refactored (stage-22) sources' ($LASTEXITCODE -eq 0) 'out\crosscheck-centralised.txt'
# 3 header equality
$g = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'make-gameaddr-check.ps1') 2>&1; Step 'gameaddr-check (generated header == pinned values)' ($LASTEXITCODE -eq 0) (($g | select -Last 1) -join '')
# 4 synthetic, 5 mutation
$s4 = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'test\run-synth-tests.ps1') 2>&1; Step 'synthetic PE engine tests' ($LASTEXITCODE -eq 0) (($s4 | select -Last 1) -join '')
$s5 = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'test\run-mutation-tests.ps1') -Exe $Exe 2>&1; Step 'mutation tests on copies of the reference exe' ($LASTEXITCODE -eq 0) (($s5 | ? { $_ -like 'mutation tests:*' } | select -First 1) -join '')
[IO.File]::WriteAllLines((Join-Path $Out 'all-tests-summary.txt'), $sum); "ALL: $(if ($bad) { "$bad step(s) FAILED" } else { 'every step passed' })"; exit $(if ($bad) { 1 } else { 0 })
