# Downloads the portable tools for the zar-multiplayer project into <repo>\tools (or %ZAR_TOOLS%) and unpacks each
# into its own folder. Nothing is installed: delete the tools folder to remove them.
# Re-runnable: an archive already downloaded with the expected hash is not fetched again.
#
# Every archive is checked against the SHA-256 written into THIS script (the $items table below). An archive whose hash differs, or an item without a hash,
# is NEVER unpacked: the script says so and ends with a non-zero exit code. The hash lookup against the publisher's API at run time is only an extra
# (a note if it disagrees with the pinned value); it is never the only check.
#
# Where the pinned values come from (confirmed when they were pinned):
#   ghidra, llvm-mingw, x64dbg  the `digest` field of the GitHub release API of the publisher's release (equal to the SHA-256 of the archive that was downloaded)
#   jdk                         the Adoptium (Temurin) release jdk-25.0.5+8: the GitHub release API digest of the zip and the publisher's own .zip.sha256.txt file agree
#   minhook                     a GitHub tag SOURCE archive (v1.3.4): GitHub publishes no digest for it and does not promise such archives stay byte-identical for ever.
#                               The hash below is that of the archive that was used. If it ever mismatches, do not just pin the new value: unpack the new archive
#                               somewhere else and compare its files with src\minhook (that is what the build uses; Compare-Object / fc /b on the files shows
#                               at once whether anything but the packaging changed); only then update the constant.
param([string]$Root = (Split-Path $PSScriptRoot -Parent))

$ErrorActionPreference = 'Stop'
$failed = 0

# ZAR_TOOLS (if set) must be an absolute path that is not a drive root: the script writes and deletes (re-unpacking) folders below it.
if ($env:ZAR_TOOLS) {
    $zt = $env:ZAR_TOOLS.Trim()
    if ($zt -notmatch '^([A-Za-z]:[\\/]|\\\\)') { "ZAR_TOOLS must be an absolute path (got a relative or empty value): refusing to run."; exit 2 }
    $full = [IO.Path]::GetFullPath($zt).TrimEnd('\', '/')
    if ($full -match '^[A-Za-z]:$' -or $full -match '^\\\\[^\\]+(\\[^\\]+)?$') { "ZAR_TOOLS must not be a drive root or a bare network share: refusing to run."; exit 2 }
    $tools = $full
} else {
    $tools = Join-Path $Root 'tools'
}
$dl = Join-Path $tools '_downloads'
New-Item -ItemType Directory -Force -Path $dl | Out-Null
$ua = @{ 'User-Agent' = 'release-lookup' }

# Optional extra: the digest the publisher's GitHub release lists for an asset ($null if the lookup fails). Never used instead of the pinned value.
function GithubDigest([string]$repo, [string]$tag, [string]$asset) {
    try {
        $rel = Invoke-RestMethod "https://api.github.com/repos/$repo/releases/tags/$tag" -Headers $ua
        $a = $rel.assets | Where-Object name -eq $asset
        if ($a -and $a.digest -match '^sha256:(.+)$') { return $Matches[1].ToLower() }
    } catch {}
    return $null
}

# Ghidra 12.2 needs Java 25 or newer (application.java.min in its application.properties).
$items = @(
    @{ name='ghidra';     file='ghidra_12.2_PUBLIC_20261016.zip'
       url='https://github.com/NationalSecurityAgency/ghidra/releases/download/Ghidra_12.2_build/ghidra_12.2_PUBLIC_20261016.zip'
       sha='2c2cd776db3c1f6a097ba418922378ac3649cadd5e844a6f5f088ae628a7be67'
       api=@('NationalSecurityAgency/ghidra', 'Ghidra_12.2_build') },
    @{ name='jdk';        file='OpenJDK25U-jdk_x64_windows_hotspot_25.0.5_8.zip'
       url='https://github.com/adoptium/temurin25-binaries/releases/download/jdk-25.0.5%2B8/OpenJDK25U-jdk_x64_windows_hotspot_25.0.5_8.zip'
       sha='636bdc13dc649ddc7d5921c5c7d23cca6e44fd19d662b45cc9c02135a6c96c42'
       api=@('adoptium/temurin25-binaries', 'jdk-25.0.5%2B8') },
    @{ name='llvm-mingw'; file='llvm-mingw-20261104-ucrt-x86_64.zip'
       url='https://github.com/mstorsjo/llvm-mingw/releases/download/20261104/llvm-mingw-20261104-ucrt-x86_64.zip'
       sha='552191b5754c49a5a20723276a6fc56541ea1922c4c50b7b669022333fc1b40f'
       api=@('mstorsjo/llvm-mingw', '20261104') },
    @{ name='x64dbg';     file='snapshot_2026-05-27_12-11.zip'
       url='https://github.com/x64dbg/x64dbg/releases/download/2026.05.27/snapshot_2026-05-27_12-11.zip'
       sha='d41966dfc5b435a372798245300ca0ab7bb8e48bdbf48512c6fb20fcca427697'
       api=@('x64dbg/x64dbg', '2026.05.27') },
    @{ name='minhook';    file='minhook-1.3.4-src.zip'
       url='https://github.com/TsudaKageyu/minhook/archive/refs/tags/v1.3.4.zip'
       sha='172708123daa0c98d20d3a980b16a50be14af243dc95dee6f79c24193ad010e4'
       api=$null }   # a tag source archive: no published digest (see the comment at the top: what to do on a mismatch)
)

foreach ($it in $items) {
    $zip  = Join-Path $dl $it.file
    $dest = Join-Path $tools $it.name
    $exp  = if ($it.sha) { ([string]$it.sha).ToLower() } else { '' }
    if ($exp -notmatch '^[0-9a-f]{64}$') { "{0,-11} NO EXPECTED SHA-256 in this script -- not downloaded, not unpacked" -f $it.name; $failed++; continue }
    $have = $null
    if (Test-Path $zip) { $have = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower() }
    if ($have -ne $exp) {
        $part = "$zip.part"
        & curl.exe -L --fail --silent --show-error --retry 3 -o $part $it.url
        if ($LASTEXITCODE -ne 0) { "{0,-11} DOWNLOAD FAILED (curl exit {1})" -f $it.name, $LASTEXITCODE; Remove-Item $part -Force -ErrorAction SilentlyContinue; $failed++; continue }
        $got = (Get-FileHash $part -Algorithm SHA256).Hash.ToLower()
        if ($got -ne $exp) { "{0,-11} HASH MISMATCH: downloaded {1}, expected {2} -- not unpacked" -f $it.name, $got, $exp; Remove-Item $part -Force -ErrorAction SilentlyContinue; $failed++; continue }
        Move-Item $part $zip -Force
        $have = $got
    }
    $note = 'sha256 matches the value pinned in this script'
    if ($it.api) {
        $pub = GithubDigest $it.api[0] $it.api[1] $it.file
        if ($pub -and $pub -ne $exp) { $note += "; NOTE: the publisher's API now lists $pub (the pinned value is what was verified; check before changing it)" }
        elseif ($pub) { $note += '; also equals the digest the publisher lists' }
    }
    if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
    New-Item -ItemType Directory -Force -Path $dest | Out-Null
    & tar.exe -xf $zip -C $dest
    if ($LASTEXITCODE -ne 0) { "{0,-11} UNPACK FAILED (tar exit {1})" -f $it.name, $LASTEXITCODE; $failed++; continue }
    "{0,-11} ok  {1:N0} MB  {2}" -f $it.name, ((Get-Item $zip).Length / 1MB), $note
}
if ($failed) { "{0} item(s) failed: see above." -f $failed; exit 1 }
exit 0
