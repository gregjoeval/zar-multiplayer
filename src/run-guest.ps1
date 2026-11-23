# Starts guest <Index> from the game COPY with the window label [GUEST n] and NO command-line arguments. Index is only the label / start order: the host decides who is guest 1 and who is
# an extra guest (slot negotiation), whatever the start order. -HostAddr defaults to 127.0.0.1 (loopback only).
param([Parameter(Mandatory = $true)][int]$Index, [string]$HostAddr = '127.0.0.1', [string]$Key = '', [string]$LogDir = '', [int]$GamePort = 0, [int]$DebugLog = 0, [int]$Pool3 = -1, [int]$Plan3 = -1, [int]$Cursors = -1, [int]$CursorSelftest = -1, [hashtable]$ExtraEnv = @{})
if ($Index -lt 1 -or $Index -gt 7) { throw 'Index must be 1..7' }
& "$PSScriptRoot\_launch-common.ps1" -Role guest -Label "GUEST $Index" -HostAddr $HostAddr -Key $Key -LogDir $LogDir -GamePort $GamePort -DebugLog $DebugLog -Pool3 $Pool3 -Plan3 $Plan3 -Cursors $Cursors -CursorSelftest $CursorSelftest -ExtraEnv $ExtraEnv
