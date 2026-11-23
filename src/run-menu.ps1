# Starts N game windows from the game COPY in "menu" mode: no session at start; each window
# shows the MULTIPLAYER MOD launcher, and you host or join from the in-game panel.
# Windows are labelled WINDOW 1..N in the title bar. Nothing is closed automatically.
param([int]$Windows = 3, [int]$GapSeconds = 4)
if ($Windows -lt 1 -or $Windows -gt 8) { throw 'Windows must be 1..8' }
$logDir = Join-Path (Split-Path $PSScriptRoot -Parent) 'logs'
for ($i = 1; $i -le $Windows; $i++) {
    & "$PSScriptRoot\_launch-common.ps1" -Role menu -Label "WINDOW $i" -LogDir $logDir
    if ($i -lt $Windows) { Start-Sleep -Seconds $GapSeconds }
}
"Started $Windows window(s) in menu mode. Open the MULTIPLAYER MOD panel (top left, or Ctrl+Shift+O) in each."
