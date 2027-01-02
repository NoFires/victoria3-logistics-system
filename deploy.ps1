# DLL deployment: standalone (version.dll + freight/freight.dll) or V3MF v2 plugin (-Plugin).
param(
  [string]$GameRoot = 'C:\Program Files (x86)\Steam\steamapps\common\Victoria 3',
  [switch]$Uninstall,
  [switch]$Plugin,
  [string]$FrameworkDirName = 'V3Performance',
  [switch]$InstallMod # Backward-compatible spelling; does not install a playset mod.
)
$ErrorActionPreference = 'Stop'
if ($FrameworkDirName -notmatch '^[A-Za-z0-9._-]+$' -or $FrameworkDirName -in @('.', '..')) {
  throw "Invalid -FrameworkDirName: '$FrameworkDirName' (expected ^[A-Za-z0-9._-]+$, excluding '.' and '..')"
}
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

$rollback = @{}
$installed = @{}
function Install-FreightDll($source, $target, $expectedHash) {
  $tmp = $target + '.' + [IO.Path]::GetRandomFileName()
  try {
    [IO.File]::Copy($source, $tmp, $true)
    $tmpHash = Get-DllSha256 $tmp
    if ($tmpHash -ne $expectedHash) {
      throw "Copied file SHA-256 mismatch for '$target': expected $expectedHash, got $tmpHash"
    }
    if (Test-Path -LiteralPath $target -PathType Leaf) {
      $previous = $target + '.ironroad-rollback-' + [IO.Path]::GetRandomFileName()
      $originalHash = Get-DllSha256 $target
      [IO.File]::Copy($target, $previous)
      $rollback[$target] = $previous
      if ((Get-DllSha256 $previous) -ne $originalHash) {
        throw "Failed to create verified rollback copy for '$target'."
      }
      [IO.File]::Replace($tmp, $target, [NullString]::Value)
    } else {
      [IO.File]::Move($tmp, $target)
    }
    $installed[$target] = $true
    $installedHash = Get-DllSha256 $target
    if ($installedHash -ne $expectedHash) {
      throw "Installed file SHA-256 mismatch for '$target': expected $expectedHash, got $installedHash"
    }
  } finally {
    if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Force }
  }
}

if ($Plugin) {
  $targetPluginDir = Join-Path $bin "$FrameworkDirName\plugins\v3_freight"
  $managedNames = @('LICENSE', 'THIRD_PARTY_NOTICES.txt', 'v3_freight.dll', 'plugin.json')
  $targetPluginDll = Join-Path $targetPluginDir 'v3_freight.dll'

  if ($Uninstall) {
    if ((Test-Path -LiteralPath $targetPluginDll -PathType Leaf) -and -not (Test-FreightDll $targetPluginDll $coreMarker)) {
      throw "A foreign v3_freight.dll exists at '$targetPluginDll'; uninstall refused and existing files were left untouched."
    }
    $removedAny = $false
    foreach ($name in @('plugin.json', 'v3_freight.dll', 'THIRD_PARTY_NOTICES.txt', 'LICENSE')) {
      $p = Join-Path $targetPluginDir $name
      if (Test-Path -LiteralPath $p -PathType Leaf) {
        Remove-Item -LiteralPath $p -Force
        $removedAny = $true
      }
    }
    if ($removedAny) {
      Write-Host "Removed Freight V3MF plugin managed files from $targetPluginDir."
    } else {
      Write-Host "No Freight V3MF plugin managed files found in $targetPluginDir."
    }
    Write-Host 'Host version.dll, other plugins, freight.ini, editable resources, state checkpoints, markers and logs were preserved.'
    exit 0
  }

  $srcPluginDir = Join-Path $repo "dist-plugin\$FrameworkDirName\plugins\v3_freight"
  if (-not (Test-Path -LiteralPath $srcPluginDir -PathType Container) -and $FrameworkDirName -ne 'V3Performance') {
    $fallbackSrc = Join-Path $repo 'dist-plugin\V3Performance\plugins\v3_freight'
    if (Test-Path -LiteralPath $fallbackSrc -PathType Container) {
      $srcPluginDir = $fallbackSrc
    }
  }
  foreach ($name in $managedNames) {
    $srcPath = Join-Path $srcPluginDir $name
    if (-not (Test-Path -LiteralPath $srcPath -PathType Leaf)) {
      throw "Missing Freight V3MF plugin build file '$srcPath'. Run native\build.ps1 -Plugin -FrameworkDirName $FrameworkDirName first."
    }
  }
  $srcPluginDll = Join-Path $srcPluginDir 'v3_freight.dll'
  $srcManifestPath = Join-Path $srcPluginDir 'plugin.json'
  if (-not (Test-FreightDll $srcPluginDll $coreMarker)) {
    throw "Unrecognized Freight plugin binary: '$srcPluginDll'."
  }
  $manifestObj = $null
  try {
    $manifestObj = (Get-Content -LiteralPath $srcManifestPath -Raw -Encoding UTF8) | ConvertFrom-Json
  } catch {
    throw "Invalid plugin.json at '$srcManifestPath': $($_.Exception.Message)"
  }
  if ($manifestObj.id -ne 'v3_freight' -or $manifestObj.dll -ne 'v3_freight.dll') {
    throw "plugin.json id/dll mismatch in '$srcManifestPath'."
  }
  $actualSrcDllHash = Get-DllSha256 $srcPluginDll
  $declaredHash = if ($manifestObj.dll_sha256) { [string]$manifestObj.dll_sha256 } else { '' }
  if ($declaredHash.Trim().ToLowerInvariant() -ne $actualSrcDllHash) {
    throw "plugin.json dll_sha256 mismatch for '$srcPluginDll': declared '$declaredHash', actual '$actualSrcDllHash'."
  }
  if ((Test-Path -LiteralPath $targetPluginDll -PathType Leaf) -and -not (Test-FreightDll $targetPluginDll $coreMarker)) {
    throw "A foreign v3_freight.dll already exists at '$targetPluginDll'; it was not overwritten."
  }
  if (Test-FreightDll $dll $proxyMarker) {
    throw "Legacy standalone Ironroad version.dll detected at '$dll'. Run deploy.ps1 -Uninstall first to avoid double-loading conflicts."
  }
  $legacyVersionOrig = Join-Path $bin 'version_orig.dll'
  if (Test-FreightDll $legacyVersionOrig $proxyMarker) {
    Write-Warning "Legacy standalone Ironroad proxy backup detected at '$legacyVersionOrig'. Verify it is not chained to avoid double-loading."
  }
  if (Test-FreightDll $core $coreMarker) {
    Write-Warning "Legacy standalone Ironroad core detected at '$core'. Run deploy.ps1 -Uninstall (or remove it after migration) to avoid double-loading."
  }

  $plan = @()
  foreach ($name in $managedNames) {
    $srcPath = Join-Path $srcPluginDir $name
    $dstPath = Join-Path $targetPluginDir $name
    $plan += [pscustomobject]@{
      Name   = $name
      Source = $srcPath
      Target = $dstPath
      Hash   = (Get-DllSha256 $srcPath)
    }
  }

  New-Item -ItemType Directory -Force -Path $targetPluginDir | Out-Null
  try {
    foreach ($item in $plan) {
      Install-FreightDll $item.Source $item.Target $item.Hash
    }
  } catch {
    $installError = $_
    $reverseTargets = @($plan | ForEach-Object { $_.Target })
    [Array]::Reverse($reverseTargets)
    foreach ($target in $reverseTargets) {
      if (-not $installed[$target]) { continue }
      $previous = $rollback[$target]
      try {
        if ($previous) {
          [IO.File]::Replace($previous, $target, [NullString]::Value)
          Write-Warning "Rolled back '$target' after plugin install failure."
        } elseif (Test-Path -LiteralPath $target -PathType Leaf) {
          Remove-Item -LiteralPath $target -Force
          Write-Warning "Removed newly installed '$target' after plugin install failure."
        }
      } catch {
        $rollback.Remove($target)
        Write-Warning "Rollback of '$target' failed: $($_.Exception.Message)"
        if ($previous) { Write-Warning "Recovery copy: '$previous'" }
      }
    }
    throw $installError
  } finally {
    foreach ($previous in $rollback.Values) {
      if (Test-Path -LiteralPath $previous) { Remove-Item -LiteralPath $previous -Force }
    }
  }

  Write-Host "Installed Freight V3MF v2 plugin -> $targetPluginDir (dll_sha256=$actualSrcDllHash)"
  Write-Host 'Capabilities declared: hook,gfx,config,content,gui (optional gui powers v3mf.panel.v1 via v3mf-overlay; denying gui still loads safely).'
  Write-Host 'Host version.dll, other plugins, freight.ini, editable resources, state checkpoints and markers were preserved.'
  Write-Host "Uninstall: powershell -ExecutionPolicy Bypass -File deploy.ps1 -Plugin -FrameworkDirName $FrameworkDirName -Uninstall"
  exit 0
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
try {
  Install-FreightDll $distCore $core $distCoreHash
  Install-FreightDll $distDll $dll $distDllHash
} catch {
  $installError = $_
  foreach ($target in $dll, $core) {
    if (-not $installed[$target]) { continue }
    $previous = $rollback[$target]
    try {
      if ($previous) {
        [IO.File]::Replace($previous, $target, [NullString]::Value)
        Write-Warning "Rolled back '$target' after install failure."
      } elseif (Test-Path -LiteralPath $target -PathType Leaf) {
        Remove-Item -LiteralPath $target -Force
        Write-Warning "Removed newly installed '$target' after install failure."
      }
    } catch {
      $rollback.Remove($target)
      Write-Warning "Rollback of '$target' failed: $($_.Exception.Message)"
      if ($previous) { Write-Warning "Recovery copy: '$previous'" }
    }
  }
  throw $installError
} finally {
  foreach ($previous in $rollback.Values) {
    if (Test-Path -LiteralPath $previous) { Remove-Item -LiteralPath $previous -Force }
  }
}
Write-Host 'Existing mods and playsets were preserved. Disable the legacy ironroad_arrow mod if still active.'
Write-Host "Installed bootstrap -> $dll (sha256=$distDllHash)"
Write-Host "Installed freight core -> $core (sha256=$distCoreHash)"
Write-Host 'No launcher mod, playset entry or external runtime data is required.'
Write-Host "Settings, logs and automatically managed caches: $runtime"
Write-Host 'Launch normally. The optional debug panel is closed by default; Insert toggles it.'
Write-Host 'Rollback: powershell -ExecutionPolicy Bypass -File deploy.ps1 -Uninstall'
