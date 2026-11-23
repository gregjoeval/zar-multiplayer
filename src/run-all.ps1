# Starts host + guests 1..N (default 2) on THIS PC from the game COPY (loopback only), in order, with a pause between each so the previous one is up. No command-line arguments anywhere.
# Windows are titled [HOST], [GUEST 1] ... [GUEST n]. Nothing is closed automatically. PIDs go to <repo>\logs\last-run-pids.txt.
param([int]$Guests = 2, [int]$GapSeconds = 6, [string]$Key = '', [string]$LogDir = '', [int]$DebugLog = 0, [int]$Pool3 = -1, [int]$Plan3 = -1, [int]$Cursors = -1, [int]$CursorSelftest = -1)
if ($Guests -lt 1 -or $Guests -gt 7) { throw 'Guests must be 1..7' }
& "$PSScriptRoot\run-host.ps1" -Key $Key -LogDir $LogDir -DebugLog $DebugLog -Pool3 $Pool3 -Plan3 $Plan3 -Cursors $Cursors -CursorSelftest $CursorSelftest
for ($i = 1; $i -le $Guests; $i++) {
    Start-Sleep -Seconds $GapSeconds
    & "$PSScriptRoot\run-guest.ps1" -Index $i -Key $Key -LogDir $LogDir -DebugLog $DebugLog -Pool3 $Pool3 -Plan3 $Plan3 -Cursors $Cursors -CursorSelftest $CursorSelftest
}
"All started (host + $Guests guest(s)). Windows are titled [HOST], [GUEST 1] ... [GUEST $Guests]."
