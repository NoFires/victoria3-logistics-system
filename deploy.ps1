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
  $needle = [Text.Encoding]::ASCII.GetBytes($marker)
  if ($needle.Length -eq 0) { throw 'Empty DLL marker.' }
  $stream = $null
  try {
    $stream = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
  } catch {
    throw "Cannot read '$path' (file may be locked or inaccessible): $($_.Exception.Message)"
  }
  try {
    $overlap = $needle.Length - 1
    $buffer = New-Object byte[] (1048576 + $overlap)
    $carry = 0
    while ($true) {
      $read = $stream.Read($buffer, $carry, 1048576)
      if ($read -le 0) { return $false }
      $total = $carry + $read
      $limit = $total - $needle.Length
      if ($limit -ge 0) {
        $idx = [Array]::IndexOf($buffer, $needle[0], 0, $limit + 1)
        while ($idx -ge 0) {
          $matched = $true
          for ($j = 1; $j -lt $needle.Length; $j++) {
            if ($buffer[$idx + $j] -ne $needle[$j]) { $matched = $false; break }
          }
          if ($matched) { return $true }
          if ($idx -ge $limit) { break }
          $idx = [Array]::IndexOf($buffer, $needle[0], $idx + 1, $limit - $idx)
        }
      }
      if ($overlap -gt 0) {
        $keep = [Math]::Min($overlap, $total)
        [Array]::Copy($buffer, $total - $keep, $buffer, 0, $keep)
        $carry = $keep
      }
    }
  } finally {
    $stream.Dispose()
  }
}

function Get-DllSha256($path) {
  $getHash = Get-Command Get-FileHash -ErrorAction SilentlyContinue
  if ($getHash) {
    try {
      return (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
    } catch {
      # Fall back to .NET cryptography below in constrained PowerShell environments.
    }
  }
  $sha = [System.Security.Cryptography.SHA256]::Create()
  $stream = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
  try {
    $digest = $sha.ComputeHash($stream)
    return ([BitConverter]::ToString($digest).Replace('-', '').ToLowerInvariant())
  } finally {
    $stream.Dispose()
    $sha.Dispose()
  }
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
$distCoreHash = Get-DllSha256 $distCore
$distDllHash = Get-DllSha256 $distDll
New-Item -ItemType Directory -Force -Path $runtime | Out-Null
# Publish the payload before the bootstrap so a fresh installation is complete.
function Install-FreightDll($source, $target, $expectedHash, [ref]$replaced) {
  $tmp = $target + '.' + [IO.Path]::GetRandomFileName()
  try {
    [IO.File]::Copy($source, $tmp, $true)
    $tmpHash = Get-DllSha256 $tmp
    if ($tmpHash -ne $expectedHash) {
      throw "Copied file SHA-256 mismatch for '$target': expected $expectedHash, got $tmpHash"
    }
    if (Test-Path -LiteralPath $target -PathType Leaf) {
      [IO.File]::Replace($tmp, $target, [NullString]::Value)
    } else {
      [IO.File]::Move($tmp, $target)
    }
    if ($replaced) { $replaced.Value = $true }
    $installedHash = Get-DllSha256 $target
    if ($installedHash -ne $expectedHash) {
      throw "Installed file SHA-256 mismatch for '$target': expected $expectedHash, got $installedHash"
    }
  } finally {
    if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Force }
  }
}
$coreHadOriginal = Test-Path -LiteralPath $core -PathType Leaf
$coreRollback = $core + '.ironroad-rollback-' + [IO.Path]::GetRandomFileName()
$coreInstalled = $false
$dllInstalled = $false
try {
  if ($coreHadOriginal) {
    $origCoreHash = Get-DllSha256 $core
    [IO.File]::Copy($core, $coreRollback, $true)
    if ((Get-DllSha256 $coreRollback) -ne $origCoreHash) {
      throw "Failed to create verified rollback copy for '$core'."
    }
  }
  Install-FreightDll $distCore $core $distCoreHash ([ref]$coreInstalled)
  Install-FreightDll $distDll $dll $distDllHash ([ref]$dllInstalled)
} catch {
  $installError = $_
  if ($coreInstalled) {
    try {
      if ($coreHadOriginal -and (Test-Path -LiteralPath $coreRollback -PathType Leaf)) {
        [IO.File]::Replace($coreRollback, $core, [NullString]::Value)
        Write-Warning "Rolled back '$core' after bootstrap install failure."
      } elseif (-not $coreHadOriginal -and (Test-Path -LiteralPath $core -PathType Leaf)) {
        Remove-Item -LiteralPath $core -Force
        Write-Warning "Removed newly installed '$core' after bootstrap install failure."
      }
    } catch {
      Write-Warning "Rollback of '$core' failed: $($_.Exception.Message)"
    }
  }
  throw $installError
} finally {
  if (Test-Path -LiteralPath $coreRollback) { Remove-Item -LiteralPath $coreRollback -Force }
}
Write-Host 'Existing mods and playsets were preserved. Disable the legacy ironroad_arrow mod if still active.'
Write-Host "Installed bootstrap -> $dll (sha256=$distDllHash)"
Write-Host "Installed freight core -> $core (sha256=$distCoreHash)"
Write-Host 'No launcher mod, playset entry or external runtime data is required.'
Write-Host "Settings, logs and automatically managed caches: $runtime"
Write-Host 'Launch normally. The optional debug panel is closed by default; Insert toggles it.'
Write-Host 'Rollback: powershell -ExecutionPolicy Bypass -File deploy.ps1 -Uninstall'
