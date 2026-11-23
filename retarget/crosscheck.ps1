# crosscheck.ps1 - mechanical cross-check between the INVENTORY and the mod SOURCES (both directions). PowerShell 5.1, no modules.
#   -Mode original      sources still contain the literals (e.g. the stage-21 tree): every address-like literal must be covered by an inventory entry (or the allow list of known non-address literals),
#                       and every inventory entry that the mod uses must appear in the sources (rva literal; windows also: length + FNV literal; imports: the imported name; signatures: the byte string).
#   -Mode centralised   sources use the GA_* macros (the stage-22 tree): every GA_ macro the inventory generates must be referenced by the sources, and the address-like literals that remain are listed as
#                       "not yet centralised" (they must all be on the allow list, i.e. NOT game addresses, otherwise the check fails).
# Exit code 0 = consistent, 1 = findings. Output: a text report (-Report) and the findings on screen.
param([string]$Inventory = (Join-Path $PSScriptRoot 'inventory.ini'), [string]$Src = (Join-Path $PSScriptRoot '..\src'), [ValidateSet('original', 'centralised')][string]$Mode = 'centralised',
      [string]$AllowFile = (Join-Path $PSScriptRoot 'crosscheck-allow.txt'), [string]$Report = '')
$ErrorActionPreference = 'Stop'
function U([string]$h) { [Convert]::ToUInt64($h, 16) }
# ---- inventory
$ents = New-Object System.Collections.Generic.List[object]; $cur = $null
foreach ($l in [IO.File]::ReadAllLines($Inventory)) {
    if ($l -match '^\[(.+)\]$') { $id = $Matches[1]; if ($id -eq 'META' -or $id.StartsWith('ENUM ')) { $cur = $null } else { $cur = @{ id = $id }; $ents.Add($cur) }; continue }
    if ($cur -and $l -match '^([a-z0-9_]+)=(.*)$') { $cur[$Matches[1]] = $Matches[2] }
}
# ---- entries added AFTER the tree being checked was written (lines "entry:<ID>  <reason>" in the allow file): not required to appear in an old tree (stage 24: G_PENDING_LOBBY)
$newEntries = @{}; if (Test-Path $AllowFile) { foreach ($l in [IO.File]::ReadAllLines($AllowFile)) { if ($l -match '^\s*entry:(\S+)\s+(.*)$') { $newEntries[$Matches[1]] = $Matches[2] } } }
# ---- allow list: "<hex value>  <reason>"
$allow = @{}; if (Test-Path $AllowFile) { foreach ($l in [IO.File]::ReadAllLines($AllowFile)) { if ($l -match '^\s*(0x[0-9A-Fa-f]+)\s+(.*)$') { $allow[(U $Matches[1].Substring(2))] = $Matches[2] } } }
# ---- source scan: strip comments and string/char literal contents, then collect hex literals
$files = Get-ChildItem (Join-Path $Src 'mod'), (Join-Path $Src 'loader') -Include *.h, *.c -Recurse | ? { $_.Name -notlike 'gameaddr*' }
$lits = New-Object System.Collections.Generic.List[object]; $alltext = New-Object System.Text.StringBuilder; $rawtext = New-Object System.Text.StringBuilder
foreach ($f in $files) {
    $t = [IO.File]::ReadAllText($f.FullName); [void]$rawtext.AppendLine($t)
    $t = [regex]::Replace($t, '/\*.*?\*/', { param($m) ($m.Value -replace '[^\r\n]', ' ') }, 'Singleline')
    $t = [regex]::Replace($t, '"(?:\\.|[^"\\\r\n])*"', '""'); $t = [regex]::Replace($t, "'(?:\\.|[^'\\\r\n])+'", "''")
    $t = [regex]::Replace($t, '//[^\r\n]*', ''); [void]$alltext.AppendLine($t)
    $n = 0; foreach ($line in ($t -split "`n")) { $n++; foreach ($m in [regex]::Matches($line, '\b0[xX]([0-9A-Fa-f]{5,16})(?:[uU]?[lL]{0,2})\b')) { $v = U $m.Groups[1].Value; $lits.Add([pscustomobject]@{ file = $f.Name; line = $n; text = $m.Value; val = $v; digits = $m.Groups[1].Value.Length }) } }
}
$code = $alltext.ToString(); $raw = $rawtext.ToString()
$findings = New-Object System.Collections.Generic.List[string]; $notes = New-Object System.Collections.Generic.List[string]
$invAddr = @{}; foreach ($e in $ents) { if ($e.ContainsKey('rva') -and $e.kind -in 'func', 'hook', 'site', 'global', 'data', 'import', 'window') { $invAddr[(U $e.rva.Substring(2))] = $e.id } }
$invFnv = @{}; $invLen = @{}; foreach ($e in $ents) { if ($e.kind -eq 'window') { $invFnv[(U $e.fnv.Substring(2))] = $e.id } }
# window "len=" values and other small values are not RVA-shaped; only 5..8 digit values below 0x1000000 are treated as address candidates
$cand = $lits | ? { $_.digits -le 8 -and $_.val -lt 0x1000000 }
$hashes = $lits | ? { $_.digits -ge 12 }
if ($Mode -eq 'original') {
    foreach ($c in $cand) { if (-not $invAddr.ContainsKey($c.val) -and -not $allow.ContainsKey($c.val)) { $findings.Add("UNCOVERED literal $($c.text) at $($c.file):$($c.line) is in no inventory entry and not on the allow list") } }
    foreach ($h in $hashes) { if (-not $invFnv.ContainsKey($h.val) -and -not $allow.ContainsKey($h.val)) { $findings.Add("UNCOVERED 64-bit literal $($h.text) at $($h.file):$($h.line) matches no window hash in the inventory") } }
    $have = @{}; foreach ($c in $cand) { $have[$c.val] = 1 }; $haveH = @{}; foreach ($h in $hashes) { $haveH[$h.val] = 1 }
    foreach ($e in $ents) {
        $role = $e['role']; $k = $e.kind
        if ($role -in 'anchor', 'semantic' -or $k -in 'const', 'fixed', 'foot') { continue }
        if ($k -eq 'import') { $imp = ($e.id -replace '^IMP_', ''); if ($raw -notmatch [regex]::Escape($imp)) { $findings.Add("ENTRY $($e.id): imported name '$imp' does not appear in the sources") }; continue }
        $rv = U $e.rva.Substring(2); if (-not $have.ContainsKey($rv) -and -not $newEntries.ContainsKey($e.id)) { $findings.Add("ENTRY $($e.id) (rva $($e.rva)) does not appear as a literal in the sources") }
        if ($k -eq 'window') { if (-not $haveH.ContainsKey((U $e.fnv.Substring(2)))) { $findings.Add("ENTRY $($e.id): window hash $($e.fnv) does not appear in the sources") }
            if ($e.len -ne 'fn') { $ln = '0x' + ([Convert]::ToString([Convert]::ToInt64($e.len.Substring(2), 16), 16)); if ($raw -notmatch ('(?i)\b' + $ln + '\b')) { $findings.Add("ENTRY $($e.id): window length $($e.len) does not appear in the sources") } } }
        if ($e.ContainsKey('modsig') -and $raw -notmatch [regex]::Escape($e.modsig)) { $findings.Add("ENTRY $($e.id): the mod's signature string does not appear in the sources") }
    }
} else {
    foreach ($c in $cand) { if ($allow.ContainsKey($c.val)) { $notes.Add("allowed non-address literal $($c.text) at $($c.file):$($c.line): $($allow[$c.val])") } elseif ($invAddr.ContainsKey($c.val)) { $findings.Add("NOT CENTRALISED: $($c.text) at $($c.file):$($c.line) is the address of $($invAddr[$c.val]) - use GA_$($invAddr[$c.val])") } else { $findings.Add("UNKNOWN literal $($c.text) at $($c.file):$($c.line): neither an inventory address nor on the allow list") } }
    foreach ($h in $hashes) { if ($invFnv.ContainsKey($h.val)) { $findings.Add("NOT CENTRALISED: window hash $($h.text) at $($h.file):$($h.line) belongs to $($invFnv[$h.val])") } elseif ($allow.ContainsKey($h.val)) { $notes.Add("allowed 64-bit literal $($h.text) at $($h.file):$($h.line): $($allow[$h.val])") } }
    foreach ($e in $ents) {
        $role = $e['role']; $k = $e.kind; $id = $e.id
        if ($role -in 'anchor', 'semantic' -or $k -in 'const', 'foot') { continue }
        if ($k -eq 'import' -and $id -notlike 'IMP_SteamAPI_*') { continue }      # by-name imports (GetCommandLine*, UploadLeaderboardScore) are patched by name at run time: the slot RVA is not used
        if ($k -eq 'window') { if ($code -notmatch ("\bGA_${id}_FNV\b")) { $findings.Add("UNUSED: GA_${id}_FNV is not referenced by the sources") } ; continue }
        if ($k -eq 'fixed') { if ($code -notmatch ("\bGA_$id\b")) { $findings.Add("UNUSED: GA_$id is not referenced by the sources") }; continue }
        if ($code -notmatch ("\bGA_$id\b")) { $findings.Add("UNUSED: GA_$id (kind $k) is not referenced by the sources") }
        if ($e.ContainsKey('modsig') -and $code -notmatch ("\bGA_${id}_SIG\b")) { $findings.Add("UNUSED: GA_${id}_SIG is not referenced by the sources") }
    }
}
$out = New-Object System.Collections.Generic.List[string]
$out.Add("crosscheck ($Mode): inventory $($ents.Count) entries, source files $($files.Count), address-like literals $(@($cand).Count), 64-bit literals $(@($hashes).Count)")
foreach ($n in ($notes | Select-Object -Unique)) { $out.Add("  note: $n") }
if ($findings.Count) { foreach ($f in $findings) { $out.Add("  FINDING: $f") }; $out.Add("RESULT: $($findings.Count) finding(s)") } else { $out.Add('RESULT: OK (no findings)') }
$out | % { $_ }; if ($Report) { [IO.File]::WriteAllLines($Report, $out) }
exit ($(if ($findings.Count) { 1 } else { 0 }))

