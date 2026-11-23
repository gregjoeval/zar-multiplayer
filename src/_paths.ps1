# _paths.ps1 - dot-sourced by the development scripts (not part of the shipped package). Resolves where the build tools and the game copy are.
#   $RepoRoot   the repository folder (the parent of src\)
#   $ToolsDir   environment variable ZAR_TOOLS, else <repo>\tools      (llvm-mingw etc.; see scripts\get-tools.ps1)
#   $GameCopy   environment variable ZAR_GAME_COPY, else <repo>\game-copy   (a COPY of your game folder; never point this at your Steam install)
#   $DefaultCc  the llvm-mingw clang inside $ToolsDir
$RepoRoot = Split-Path $PSScriptRoot -Parent
$ToolsDir = if ($env:ZAR_TOOLS) { $env:ZAR_TOOLS } else { Join-Path $RepoRoot 'tools' }
$GameCopy = if ($env:ZAR_GAME_COPY) { $env:ZAR_GAME_COPY } else { Join-Path $RepoRoot 'game-copy' }
$DefaultCc = Join-Path $ToolsDir 'llvm-mingw\llvm-mingw-20261104-ucrt-x86_64\bin\x86_64-w64-mingw32-clang.exe'
# The live tests run against the DEVELOPMENT build (src\build.ps1 -Dev -> <repo>\out\build-dev): the debug pipe and the other development switches exist only in it. The RELEASE build (<repo>\out\build) is what players get;
# live-test-release.ps1 checks that one.
$DevBuildDir = Join-Path $RepoRoot 'out\build-dev'
$ReleaseBuildDir = Join-Path $RepoRoot 'out\build'
