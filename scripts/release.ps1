# release.ps1 - builds, checks and (only when asked) publishes a release of the mod. Run it from a clean, pushed main.
#
#   powershell -File scripts\release.ps1             check only: builds the zip and tests it; nothing leaves this PC
#   powershell -File scripts\release.ps1 -Draft      the same, then creates a DRAFT release on GitHub (you publish it on the website)
#   powershell -File scripts\release.ps1 -Publish    the same, then publishes the release and marks it Latest
#
# The version comes from package\make-package.ps1 ($modver); the tag is v<version>. The release notes are docs\releases\v<version>.md (or -NotesFile);
# the script appends the "Files" section with the SHA-256 values itself, so do not write one by hand.
#
# What is checked before anything is created on GitHub (any failure stops the script):
#   1. the working tree is clean, the branch is main, and HEAD is the same commit as origin/main
#   2. the tag v<version> and a release of that name do not exist yet
#   3. no game is running
#   4. package\make-package.ps1 succeeds (it builds twice, compares, and runs its privacy scan)
#   5. the DLLs inside the zip have the SHA-256 values written in README.md
#   6. src\live-test-release.ps1 passes against the same DLL (needs Steam running and a game copy; -SkipLiveTest leaves it out, and the script says so)
#
# Needs git and the GitHub CLI (gh, signed in). Creating the release makes GitHub create the tag on the checked commit; nothing else is pushed.
param([switch]$Draft, [switch]$Publish, [switch]$SkipLiveTest, [string]$NotesFile = '', [string]$Repo = '')
$ErrorActionPreference = 'Stop'
. (Join-Path (Split-Path $PSScriptRoot -Parent) 'src\_paths.ps1')      # $RepoRoot, $DefaultCc, $ReleaseBuildDir
Set-Location $RepoRoot
if ($Draft -and $Publish) { throw 'give -Draft or -Publish, not both' }

function Find-Tool([string]$name, [string]$fallback) {
    $c = Get-Command $name -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    if (Test-Path -LiteralPath $fallback) { return $fallback }
    throw "$name was not found (looked on PATH and at $fallback)"
}
$git = Find-Tool 'git' (Join-Path $env:ProgramFiles 'Git\cmd\git.exe')
function Step([string]$t) { Write-Host "--- $t ---" }
function Sha([string]$path) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToUpperInvariant() }

$pkgScript = Join-Path $RepoRoot 'package\make-package.ps1'
$version = [regex]::Match((Get-Content -Raw $pkgScript), "(?m)^\`$modver = '([0-9.]+)'").Groups[1].Value
if ($version -eq '') { throw 'could not read $modver from package\make-package.ps1' }
$tag = "v$version"
$zip = Join-Path $RepoRoot "dist\zar-multiplayer-$tag.zip"
if ($NotesFile -eq '') { $NotesFile = Join-Path $RepoRoot "docs\releases\$tag.md" }
if (-not (Test-Path -LiteralPath $NotesFile)) { throw "release notes not found: $NotesFile" }
Write-Host "release $tag, notes from $NotesFile"

Step '1: main, clean, same commit as origin/main'
if (& $git status --porcelain) { throw 'the working tree is not clean' }
$branch = & $git branch --show-current
if ($branch -ne 'main') { throw "on branch '$branch', not main" }
& $git fetch origin --tags --quiet
if ($LASTEXITCODE -ne 0) { throw 'git fetch failed' }
$head = & $git rev-parse HEAD
$remote = & $git rev-parse origin/main
if ($head -ne $remote) { throw "HEAD ($head) is not origin/main ($remote): push or pull first" }

Step "2: $tag does not exist yet"
if (& $git tag --list $tag) { throw "tag $tag already exists" }
if ($Draft -or $Publish) {
    $gh = Find-Tool 'gh' (Join-Path $env:ProgramFiles 'GitHub CLI\gh.exe')
    if ($Repo -eq '') { $Repo = & $gh repo view --json nameWithOwner --jq .nameWithOwner }
    if ($LASTEXITCODE -ne 0 -or -not $Repo) { throw 'gh could not name the repository: sign in with "gh auth login" or pass -Repo owner/name' }
    $existing = & $gh release list -R $Repo --limit 200 --json tagName --jq '.[].tagName'
    if ($LASTEXITCODE -ne 0) { throw 'gh release list failed' }
    if (@($existing) -contains $tag) { throw "a release $tag already exists in $Repo (a draft counts)" }
}

Step '3: no game is running'
if (@(Get-Process 'zombies-arent-real' -ErrorAction SilentlyContinue).Count) { throw 'a game is running: close it first' }

Step '4: build the zip'
& powershell -NoProfile -ExecutionPolicy Bypass -File $pkgScript | ForEach-Object { Write-Host "  $_" }
if ($LASTEXITCODE -ne 0) { throw 'make-package.ps1 failed' }
if (-not (Test-Path -LiteralPath $zip)) { throw "make-package.ps1 did not write $zip" }

Step '5: the DLLs in the zip are the ones README.md names'
$readme = Get-Content -Raw (Join-Path $RepoRoot 'README.md')
$wantLoader = [regex]::Match($readme, '(?m)^dbghelp\.dll\s+([0-9A-F]{64})').Groups[1].Value
$wantMod = [regex]::Match($readme, '(?m)^zar-multiplayer\.dll\s+([0-9A-F]{64})\s+\(release\)').Groups[1].Value
if ($wantLoader -eq '' -or $wantMod -eq '') { throw 'could not read the two build hashes from README.md' }
$unz = Join-Path $RepoRoot 'out\release-check'
if (Test-Path -LiteralPath $unz) { Remove-Item -LiteralPath $unz -Recurse -Force }
Expand-Archive -LiteralPath $zip -DestinationPath $unz
$gotLoader = Sha (Join-Path $unz 'dbghelp.dll')
$gotMod = Sha (Join-Path $unz 'mods\zar-multiplayer\zar-multiplayer.dll')
if ($gotLoader -ne $wantLoader) { throw "dbghelp.dll in the zip is $gotLoader, README.md says $wantLoader" }
if ($gotMod -ne $wantMod) { throw "zar-multiplayer.dll in the zip is $gotMod, README.md says $wantMod" }
if (-not (Select-String -LiteralPath (Join-Path $unz 'mods\zar-multiplayer\version.txt') -SimpleMatch "mod-version=$version" -Quiet)) { throw "version.txt in the zip does not say $version" }
Remove-Item -LiteralPath $unz -Recurse -Force
$zipHash = Sha $zip

if ($SkipLiveTest) {
    Step '6: live test SKIPPED (-SkipLiveTest)'
} else {
    Step '6: live test of the player build'
    & (Join-Path $RepoRoot 'src\build.ps1') -Cc $DefaultCc -Out $ReleaseBuildDir | Out-Null
    if ((Sha (Join-Path $ReleaseBuildDir 'zar-multiplayer.dll')) -ne $gotMod) { throw 'the DLL in out\build differs from the one in the zip' }
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $RepoRoot 'src\live-test-release.ps1') | ForEach-Object { Write-Host "  $_" }
    if ($LASTEXITCODE -ne 0) { throw 'live-test-release.ps1 failed' }
}

$notes = (Get-Content -Raw -Encoding UTF8 $NotesFile).TrimEnd() + @"


## Files

``````
zar-multiplayer-$tag.zip  $zipHash
dbghelp.dll                $gotLoader
zar-multiplayer.dll        $gotMod
``````
"@
$notesOut = Join-Path $RepoRoot "dist\release-notes-$tag.md"
[IO.File]::WriteAllText($notesOut, $notes, (New-Object Text.UTF8Encoding($false)))

Write-Host ''
Write-Host "checked: $tag at $head"
Write-Host "zip    : $zip"
Write-Host "SHA-256: $zipHash"
Write-Host "notes  : $notesOut"
if (-not ($Draft -or $Publish)) {
    Write-Host 'nothing was created on GitHub. Run again with -Draft or -Publish to release.'
    return
}

Step $(if ($Draft) { "create DRAFT release $tag in $Repo" } else { "publish release $tag in $Repo" })
$ghArgs = @('release', 'create', $tag, $zip, '-R', $Repo, '--target', $head, '--title', "zar-multiplayer $version", '--notes-file', $notesOut)
if ($Draft) { $ghArgs += '--draft' } else { $ghArgs += '--latest' }
& $gh @ghArgs
if ($LASTEXITCODE -ne 0) { throw 'gh release create failed' }
$digest = & $gh release view $tag -R $Repo --json assets --jq '.assets[0].digest'
if ($digest -ne ('sha256:' + $zipHash.ToLowerInvariant())) { throw "GitHub reports $digest for the uploaded zip, expected sha256:$($zipHash.ToLowerInvariant())" }
Write-Host 'the uploaded zip has the expected SHA-256'
if ($Draft) { Write-Host 'the draft has no tag yet: GitHub creates it when you publish the draft.' }
