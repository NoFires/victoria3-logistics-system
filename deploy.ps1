# DLL deployment: version.dll bootstrap + freight/freight.dll with embedded resources.
param(
  [string]$GameRoot = 'C:\Program Files (x86)\Steam\steamapps\common\Victoria 3',
  [switch]$Uninstall,
  [switch]$InstallMod # Backward-compatible spelling; does not install a playset mod.
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $MyInvocation.MyCommand.Path
$bin = Join-Path $GameRoot 'binaries'
$dll = Join-Path $bin 'version.dll'
$backup = Join-Path $bin 'version.dll.ironroad-backup'
$distDll = Join-Path $repo 'dist\version.dll'
$runtime = Join-Path $bin 'freight'
$core = Join-Path $runtime 'freight.dll'
$distCore = Join-Path $repo 'dist\freight\freight.dll'
if (-not (Test-Path -LiteralPath $bin)) { throw "Game binaries folder not found: $bin" }
if (Get-Process victoria3 -ErrorAction SilentlyContinue) { throw 'Close Victoria 3 before deploying.' }

$proxyMarker = 'Ironroad freight loader: %s (error=%lu)'
$coreMarker = '=== Ironroad Victoria 3 overlay %04d-%02d-%02d %02d:%02d:%02d pid=%lu ==='
function Test-FreightDll($path, $marker) {
  if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { return $false }
  return [bool](& findstr.exe /m /l "/c:$marker" "$path" 2>$null)
}

if ($Uninstall) {
  if (Test-FreightDll $dll $proxyMarker) {
    Remove-Item -LiteralPath $dll -Force
    Write-Host 'Removed Ironroad DLL.'
  }
  if ((Test-Path -LiteralPath $backup) -and -not (Test-Path -LiteralPath $dll)) {
    Move-Item -LiteralPath $backup -Destination $dll
    Write-Host 'Restored original version.dll.'
  }
  if (Test-FreightDll $core $coreMarker) {
    Remove-Item -LiteralPath $core -Force
    Write-Host 'Removed freight core DLL.'
  }
  Write-Host 'Preferences, logs and automatically generated caches were retained in binaries\freight.'
  exit 0
}

if (-not (Test-FreightDll $distCore $coreMarker) -or -not (Test-FreightDll $distDll $proxyMarker)) {
  throw 'Missing or unrecognized Freight build. Run native\build.ps1 first.'
}
if ((Test-Path -LiteralPath $dll) -and -not (Test-FreightDll $dll $proxyMarker)) {
  throw 'Another version.dll is installed. Freight cannot share this slot. Existing files and backups were left untouched.'
}
if ((Test-Path -LiteralPath $core) -and -not (Test-FreightDll $core $coreMarker)) {
  throw 'A foreign freight.dll already exists; it was not overwritten.'
}
New-Item -ItemType Directory -Force -Path $runtime | Out-Null
# Publish the payload before the bootstrap so a fresh installation is complete.
function Install-FreightDll($source, $target) {
  $tmp = $target + '.' + [IO.Path]::GetRandomFileName()
  try {
    [IO.File]::Copy($source, $tmp)
    Move-Item -LiteralPath $tmp -Destination $target -Force
  } finally {
    if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Force }
  }
}
Install-FreightDll $distCore $core
Install-FreightDll $distDll $dll
Write-Host 'Existing mods and playsets were preserved. Disable the legacy ironroad_arrow mod if still active.'
Write-Host "Installed bootstrap -> $dll"
Write-Host "Installed freight core -> $core"
Write-Host 'No launcher mod, playset entry or external runtime data is required.'
Write-Host "Settings, logs and automatically managed caches: $runtime"
Write-Host 'Launch normally. The optional debug panel is closed by default; Insert toggles it.'
Write-Host 'Rollback: powershell -ExecutionPolicy Bypass -File deploy.ps1 -Uninstall'
