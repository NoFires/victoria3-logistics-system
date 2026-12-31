param([string]$GoraFile,
      [string]$GameRoot = $env:V3_GAME_ROOT,
      [string]$Toolchain = $env:V3_TOOLCHAIN,
      [ValidateSet('1.15.1','1.15.3')][string]$Profile = '1.15.3')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
# Capture the host Python before prepending MSYS2 to PATH (MSYS2 may ship its own python.exe).
$pythonCmd = Get-Command python -ErrorAction SilentlyContinue
if (-not $pythonCmd) { $pythonCmd = Get-Command python3 -ErrorAction SilentlyContinue }
if (-not $pythonCmd) { throw 'Python not found in PATH.' }
$python = $pythonCmd.Source
if (-not $Toolchain) {
  $localHint = Join-Path $root '.local\toolchain.txt'
  if (Test-Path -LiteralPath $localHint) {
    $Toolchain = (Get-Content -LiteralPath $localHint | Where-Object { $_.Trim() } | Select-Object -First 1)
    if ($Toolchain) { $Toolchain = $Toolchain.Trim() }
  }
}
if (-not $Toolchain) {
  $gxx = Get-Command g++.exe -ErrorAction SilentlyContinue
  if ($gxx) { $Toolchain = Split-Path -Parent $gxx.Source }
}
if (-not $Toolchain) { $Toolchain = 'C:\msys64\ucrt64\bin' }
if (-not (Test-Path -LiteralPath (Join-Path $Toolchain 'g++.exe'))) {
  throw "MSYS2 UCRT64 g++.exe not found in '$Toolchain'. Pass -Toolchain, set V3_TOOLCHAIN, or write the path to .local/toolchain.txt."
}
$env:Path = "$Toolchain;$env:Path"
$build = Join-Path $root 'native\build\tests'
New-Item -ItemType Directory -Force -Path $build | Out-Null
$exe = Join-Path $build 'native_gui_test.exe'
$profileFlags = @()
if ($Profile -eq '1.15.3') { $profileFlags += '-DFREIGHT_PROFILE_1153' }
& (Join-Path $Toolchain 'g++.exe') @profileFlags -std=c++20 -O2 -static -municode -DNOMINMAX -DUNICODE -D_UNICODE "-I$root\native\src" "$root\native\test\native_gui_test.cpp" "$root\native\src\native_gui.cpp" "$root\native\src\util.cpp" -lshell32 -lole32 -luuid -o $exe
if ($LASTEXITCODE -ne 0) { throw 'native GUI test compilation failed' }
$game = if ($GameRoot) { $GameRoot } else { 'C:\Program Files (x86)\Steam\steamapps\common\Victoria 3' }
$cache = Join-Path $build 'native-gui-test-cache'
$optional = @()
if ($GoraFile) { $optional += $GoraFile }
$archive = & $exe "$root\dist\freight\freight.dll" $game $cache @optional
if ($LASTEXITCODE -ne 0) { throw 'native GUI runtime tests failed' }
& $python -B "$root\tools\test_native_gui_archive.py" $archive
if ($LASTEXITCODE -ne 0) { throw 'native GUI archive validation failed' }
