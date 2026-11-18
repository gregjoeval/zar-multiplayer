# Uninstall.ps1 - deletes ONLY the separate game copy made by Install.ps1 (it must contain zar-coop-installed.txt). The real game and Steam are never touched.
# You can also simply delete that folder yourself in Explorer; that does the same.
[CmdletBinding()]
param([string]$Game = '', [switch]$Yes, [Alias('WhatIf')][switch]$DryRun)
$ErrorActionPreference = 'Stop'
$rec = Join-Path $PSScriptRoot 'installed.txt'
if ($Game -eq '') {
    if (Test-Path -LiteralPath $rec) { $Game = (Get-Content -LiteralPath $rec -TotalCount 1).Trim() }
    if ($Game -eq '') { $Game = Join-Path $PSScriptRoot 'game' }
}
$Game = ([IO.Path]::GetFullPath($Game)).TrimEnd('\')
Write-Host ''
Write-Host 'Uninstall: removes your separate game copy. The real game in Steam is not touched.'
if (-not (Test-Path -LiteralPath $Game)) { Write-Host "Nothing to remove: '$Game' does not exist."; exit 0 }
if (-not (Test-Path -LiteralPath (Join-Path $Game 'zar-coop-installed.txt'))) {
    Write-Host "Refusing: '$Game' does not look like a copy made by Install.ps1 (zar-coop-installed.txt is missing). Delete the folder yourself if you are sure." -ForegroundColor Red
    exit 1
}
if (($Game -match '(?i)\\steamapps(\\|$)') -or ($Game.Length -le 3) -or ($Game -match '(?i)^[A-Z]:\\Program Files')) { Write-Host 'Refusing: that folder looks like a Steam or Program Files folder.' -ForegroundColor Red; exit 1 }
if (Get-Process -Name 'zombies-arent-real' -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($Game, [StringComparison]::OrdinalIgnoreCase) }) { Write-Host 'The game copy is running. Close it first.' -ForegroundColor Red; exit 1 }
Write-Host "Will delete: $Game"
if ($DryRun) { Write-Host 'DRY RUN: nothing deleted.' -ForegroundColor Yellow; exit 0 }
if (-not $Yes) { $a = Read-Host 'Type YES to delete it'; if ($a -cne 'YES') { Write-Host 'Cancelled.'; exit 0 } }
Remove-Item -LiteralPath $Game -Recurse -Force
if ((Test-Path -LiteralPath $rec) -and ((Get-Content -LiteralPath $rec -TotalCount 1).Trim() -ieq $Game)) { Remove-Item -LiteralPath $rec -Force }
Write-Host 'Removed. You can now delete the package folder too.' -ForegroundColor Green
