# Build the Ironroad loader DLL (or V3ModFramework plugin) with the MSYS2 UCRT64 toolchain.
# Usage:  powershell -ExecutionPolicy Bypass -File native\build.ps1 [-Plugin] [-FrameworkDirName V3Performance] [-Clean] [-Toolchain <bin>]
param([switch]$Clean, [switch]$ResourcesOnly, [switch]$Offline, [switch]$Plugin,
      [ValidateSet('1.15.1','1.15.3')][string]$Profile = '1.15.3',
      [string]$PluginVersion = '0.1.1',
      [string]$FrameworkDirName = 'V3Performance',
      [string]$V3mfSdk = '',
      [string]$Toolchain = $env:V3_TOOLCHAIN)

$ErrorActionPreference = 'Stop'
if ($FrameworkDirName -notmatch '^[A-Za-z0-9._-]+$' -or $FrameworkDirName -in @('.', '..')) {
  throw "Invalid -FrameworkDirName: '$FrameworkDirName' (expected ^[A-Za-z0-9._-]+$, excluding '.' and '..')"
}
$here = $PSScriptRoot
$root = Split-Path -Parent $here
# Capture the host Python before prepending MSYS2 to PATH (MSYS2 may ship its own python.exe).
$pythonCmd = Get-Command python -ErrorAction SilentlyContinue
if (-not $pythonCmd) { $pythonCmd = Get-Command python3 -ErrorAction SilentlyContinue }
if (-not $pythonCmd) { throw 'Python not found in PATH.' }
$python = $pythonCmd.Source

$tools = $Toolchain
if (-not $tools) {
  $localHint = Join-Path $root '.local\toolchain.txt'
  if (Test-Path -LiteralPath $localHint) {
    $tools = (Get-Content -LiteralPath $localHint | Where-Object { $_.Trim() } | Select-Object -First 1)
    if ($tools) { $tools = $tools.Trim() }
  }
}
if (-not $tools) {
  $gxx = Get-Command g++.exe -ErrorAction SilentlyContinue
  if ($gxx) { $tools = Split-Path -Parent $gxx.Source }
}
if (-not $tools) { $tools = 'C:\msys64\ucrt64\bin' }
$gpp = Join-Path $tools 'g++.exe'
$gcc = Join-Path $tools 'gcc.exe'
if (-not (Test-Path -LiteralPath $gpp)) {
  throw "MSYS2 UCRT64 g++.exe not found in '$tools'. Pass -Toolchain, set V3_TOOLCHAIN, or write the path to .local/toolchain.txt."
}
$env:Path = "$tools;$env:Path"
$ccache = $null
if ($env:CCACHE_DISABLE -ne '1') {
  $ccCandidate = Join-Path $tools 'ccache.exe'
  if (Test-Path -LiteralPath $ccCandidate -PathType Leaf) {
    $ccache = $ccCandidate
  } else {
    $ccCmd = Get-Command ccache.exe -ErrorAction SilentlyContinue
    if (-not $ccCmd) { $ccCmd = Get-Command ccache -ErrorAction SilentlyContinue }
    if ($ccCmd) { $ccache = $ccCmd.Source }
  }
}
if ($ccache) { Write-Host "Using ccache: $ccache" }

$build = Join-Path $here 'build'
$dist = Join-Path $root 'dist'
if ($Plugin) {
  if ($PluginVersion -notmatch '^[0-9]+\.[0-9]+\.[0-9]+([-.][A-Za-z0-9._-]+)?$') {
    throw "Invalid -PluginVersion: '$PluginVersion'"
  }
  $dist = Join-Path $root 'dist-plugin'
  if ($Offline) {
    $build = Join-Path $build "offline-plugin-$Profile"
    $dist = Join-Path (Join-Path $here "build\offline-$Profile") 'dist-plugin'
  } else {
    $build = Join-Path $build "plugin-$Profile"
  }
} else {
  if ($Profile -eq '1.15.1' -and !$Offline) { $build = Join-Path $build "release-$Profile" }
  if ($Offline) {
    $build = Join-Path $build "offline-$Profile"
    $dist = Join-Path $build 'dist'
  }
}
if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }
New-Item -ItemType Directory -Force $build, $dist | Out-Null

$cxxflags = @(
  '-std=c++20', '-O2', '-g', '-fno-omit-frame-pointer', "-ffile-prefix-map=$root=.",
  '-ffunction-sections', '-fdata-sections',
  '-DUNICODE', '-D_UNICODE', '-DWIN32_LEAN_AND_MEAN', '-DNOMINMAX',
  '-D_CRT_SECURE_NO_WARNINGS', '-D_WIN32_WINNT=0x0A00',
  "-I$here\src", "-I$here\third_party\imgui", "-I$here\third_party\imgui\backends",
  "-I$here\third_party\v3mf", "-I$here\third_party\v3mf\sdk"
)
$pluginVerHeader = $null
if ($Plugin) {
  # Use a generated header via -include so FREIGHT_PLUGIN_VERSION is a valid C string literal
  # identically under both Windows PowerShell 5.1 and PowerShell 7+ (no quote-stripping mismatch).
  # Rewrite only when content changes so -ResourcesOnly does not falsely flag objects as stale.
  $pluginVerHeader = Join-Path $build 'freight_plugin_version.h'
  $verHeaderText = "#pragma once`n#define FREIGHT_PLUGIN_VERSION `"$PluginVersion`"`n"
  if (-not (Test-Path -LiteralPath $pluginVerHeader -PathType Leaf) -or
      [IO.File]::ReadAllText($pluginVerHeader) -ne $verHeaderText) {
    [IO.File]::WriteAllText($pluginVerHeader, $verHeaderText, [Text.UTF8Encoding]::new($false))
  }
  $cxxflags += @('-DFREIGHT_V3MF_PLUGIN', '-include', $pluginVerHeader)
} else {
  $cxxflags += "-I$here\third_party\minhook"
}

if ($Profile -eq '1.15.3') { $cxxflags += '-DFREIGHT_PROFILE_1153' }
$objects = @()
$compileJobs = New-Object System.Collections.ArrayList

function Format-WindowsArg([string]$arg) {
  if ($arg.Length -eq 0) { return '""' }
  if ($arg -notmatch '[\s"]') { return $arg }
  $sb = New-Object System.Text.StringBuilder
  [void]$sb.Append('"')
  $bsCount = 0
  foreach ($ch in $arg.ToCharArray()) {
    if ($ch -eq '\') {
      $bsCount++
    } elseif ($ch -eq '"') {
      if ($bsCount -gt 0) { [void]$sb.Append('\', $bsCount * 2); $bsCount = 0 }
      [void]$sb.Append('\"')
    } else {
      if ($bsCount -gt 0) { [void]$sb.Append('\', $bsCount); $bsCount = 0 }
      [void]$sb.Append($ch)
    }
  }
  if ($bsCount -gt 0) { [void]$sb.Append('\', $bsCount * 2) }
  [void]$sb.Append('"')
  return $sb.ToString()
}

function Invoke-CompileJobs($jobs) {
  if ($jobs.Count -eq 0) { return }
  $maxJobs = [Math]::Max(2, [Math]::Min(8, [Environment]::ProcessorCount))
  Write-Host ("Compiling {0} translation units (parallel jobs={1})..." -f $jobs.Count, $maxJobs)
  $active = New-Object System.Collections.ArrayList
  $failures = New-Object System.Collections.ArrayList
  $nextIdx = 0
  try {
    while ($nextIdx -lt $jobs.Count -or $active.Count -gt 0) {
      while ($nextIdx -lt $jobs.Count -and $active.Count -lt $maxJobs) {
        $job = $jobs[$nextIdx]
        $nextIdx++
        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = $job.Exe
        $psi.Arguments = (($job.Args | ForEach-Object { Format-WindowsArg $_ }) -join ' ')
        $psi.UseShellExecute = $false
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
        $psi.CreateNoWindow = $true
        $proc = New-Object System.Diagnostics.Process
        $proc.StartInfo = $psi
        if (-not $proc.Start()) {
          $proc.Dispose()
          throw "Failed to start compiler for $($job.Src)"
        }
        $outTask = $proc.StandardOutput.ReadToEndAsync()
        $errTask = $proc.StandardError.ReadToEndAsync()
        [void]$active.Add([pscustomobject]@{
          Job     = $job
          Proc    = $proc
          OutTask = $outTask
          ErrTask = $errTask
        })
      }
      $completed = New-Object System.Collections.ArrayList
      foreach ($item in $active) {
        if ($item.Proc.HasExited) { [void]$completed.Add($item) }
      }
      if ($completed.Count -eq 0) {
        Start-Sleep -Milliseconds 15
        continue
      }
      foreach ($item in $completed) {
        [void]$active.Remove($item)
        try {
          $item.Proc.WaitForExit()
          $stdoutText = $item.OutTask.GetAwaiter().GetResult()
          $stderrText = $item.ErrTask.GetAwaiter().GetResult()
          $exitCode = $item.Proc.ExitCode
          Write-Host $item.Job.Label
          if ($stdoutText) { Write-Host $stdoutText.TrimEnd("`r", "`n") }
          if ($stderrText) { Write-Host $stderrText.TrimEnd("`r", "`n") }
          if ($exitCode -ne 0) {
            [void]$failures.Add("$($item.Job.Src) (exit $exitCode)")
          }
        } finally {
          $item.Proc.Dispose()
        }
      }
    }
  } finally {
    foreach ($item in $active) {
      try {
        if (-not $item.Proc.HasExited) { $item.Proc.Kill() }
      } catch {}
      $item.Proc.Dispose()
    }
  }
  if ($failures.Count -gt 0) {
    throw ("compile failed: " + ($failures -join '; '))
  }
}

function Compile-Cxx($src, $obj) {
  if ($ResourcesOnly) {
    $headerFiles = @(Get-ChildItem (Join-Path $here 'src') -File | Where-Object { $_.Extension -in @('.h', '.hpp') })
    $v3mfHeaderDir = Join-Path $here 'third_party\v3mf'
    if (Test-Path -LiteralPath $v3mfHeaderDir) {
      $headerFiles += @(Get-ChildItem $v3mfHeaderDir -Recurse -File | Where-Object { $_.Extension -in @('.h', '.hpp') })
    }
    if ($pluginVerHeader -and (Test-Path -LiteralPath $pluginVerHeader -PathType Leaf)) {
      $headerFiles += @(Get-Item -LiteralPath $pluginVerHeader)
    }
    $newestHeader = $headerFiles | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    if (-not (Test-Path -LiteralPath $obj) -or
        (Get-Item -LiteralPath $obj).LastWriteTimeUtc -lt (Get-Item -LiteralPath $src).LastWriteTimeUtc -or
        ($newestHeader -and (Get-Item -LiteralPath $obj).LastWriteTimeUtc -lt $newestHeader.LastWriteTimeUtc)) {
      throw "Stale object; run a full build first: $obj"
    }
    $script:objects += $obj
    return
  }
  $exe = if ($ccache) { $ccache } else { $gpp }
  $cmdArgs = if ($ccache) { @($gpp) + $cxxflags + @('-c', $src, '-o', $obj) } else { $cxxflags + @('-c', $src, '-o', $obj) }
  [void]$script:compileJobs.Add([pscustomobject]@{
    Label = "CXX $src"
    Exe   = $exe
    Args  = $cmdArgs
    Src   = $src
    Obj   = $obj
  })
  $script:objects += $obj
}
function Compile-C($src, $obj) {
  if ($ResourcesOnly) {
    if (-not (Test-Path -LiteralPath $obj) -or (Get-Item -LiteralPath $obj).LastWriteTimeUtc -lt (Get-Item -LiteralPath $src).LastWriteTimeUtc) {
      throw "Stale object; run a full build first: $obj"
    }
    $script:objects += $obj
    return
  }
  $cflags = @('-O2', "-ffile-prefix-map=$root=.", '-D_WIN32_WINNT=0x0A00', "-I$here\third_party\minhook", '-c', $src, '-o', $obj)
  $exe = if ($ccache) { $ccache } else { $gcc }
  $cmdArgs = if ($ccache) { @($gcc) + $cflags } else { $cflags }
  [void]$script:compileJobs.Add([pscustomobject]@{
    Label = "CC  $src"
    Exe   = $exe
    Args  = $cmdArgs
    Src   = $src
    Obj   = $obj
  })
  $script:objects += $obj
}

Compile-Cxx "$here\src\dllmain.cpp"               "$build\dllmain.o"
Compile-Cxx "$here\src\log.cpp"                   "$build\log.o"
Compile-Cxx "$here\src\util.cpp"                  "$build\util.o"
Compile-Cxx "$here\src\game.cpp"                  "$build\game.o"
Compile-Cxx "$here\src\embedded_assets.cpp"       "$build\embedded_assets.o"
Compile-Cxx "$here\src\native_gui.cpp"            "$build\native_gui.o"
Compile-Cxx "$here\src\route_data.cpp"            "$build\route_data.o"
Compile-Cxx "$here\src\dev_snapshot.cpp"          "$build\dev_snapshot.o"
Compile-Cxx "$here\src\variable_probe.cpp"        "$build\variable_probe.o"
Compile-Cxx "$here\src\freight.cpp"               "$build\freight.o"
Compile-Cxx "$here\src\freight_engine.cpp"        "$build\freight_engine.o"
Compile-Cxx "$here\src\native_trade_view.cpp"     "$build\native_trade_view.o"
Compile-Cxx "$here\src\freight_worker.cpp"        "$build\freight_worker.o"
Compile-Cxx "$here\src\preview_worker.cpp"        "$build\preview_worker.o"
Compile-Cxx "$here\src\logistics_ui.cpp"          "$build\logistics_ui.o"
Compile-Cxx "$here\src\native_logistics_sort.cpp" "$build\native_logistics_sort.o"
Compile-Cxx "$here\src\logistics_session.cpp"     "$build\logistics_session.o"
Compile-Cxx "$here\src\logistics_panel.cpp"       "$build\logistics_panel.o"
Compile-Cxx "$here\src\gfx_host_adapter.cpp"      "$build\gfx_host_adapter.o"
Compile-Cxx "$here\src\map_overlay_adapter.cpp"   "$build\map_overlay_adapter.o"
Compile-Cxx "$here\src\v3mf_config_bridge.cpp"    "$build\v3mf_config_bridge.o"
Compile-Cxx "$here\src\v3mf_panel_adapter.cpp"    "$build\v3mf_panel_adapter.o"
Compile-Cxx "$here\src\overlay.cpp"               "$build\overlay.o"
Compile-Cxx "$here\third_party\imgui\imgui.cpp"         "$build\imgui.o"
Compile-Cxx "$here\third_party\imgui\imgui_draw.cpp"    "$build\imgui_draw.o"
Compile-Cxx "$here\third_party\imgui\imgui_tables.cpp"  "$build\imgui_tables.o"
Compile-Cxx "$here\third_party\imgui\imgui_widgets.cpp" "$build\imgui_widgets.o"
Compile-Cxx "$here\third_party\imgui\backends\imgui_impl_dx11.cpp"  "$build\imgui_impl_dx11.o"
Compile-Cxx "$here\third_party\imgui\backends\imgui_impl_win32.cpp" "$build\imgui_impl_win32.o"
if ($Plugin) {
  Compile-Cxx "$here\src\v3mf_plugin.cpp" "$build\v3mf_plugin.o"
} else {
  Compile-C "$here\third_party\minhook\src\buffer.c"      "$build\mh_buffer.o"
  Compile-C "$here\third_party\minhook\src\hook.c"        "$build\mh_hook.o"
  Compile-C "$here\third_party\minhook\src\trampoline.c"  "$build\mh_trampoline.o"
  Compile-C "$here\third_party\minhook\src\hde\hde64.c"   "$build\hde64.o"
}
Invoke-CompileJobs $compileJobs

& $python (Join-Path $root 'tools\package_runtime.py') --output $build
if ($LASTEXITCODE -ne 0) { throw 'embedded runtime packaging failed' }
& (Join-Path $tools 'windres.exe') (Join-Path $build 'embedded.rc') -O coff -o (Join-Path $build 'embedded_resources.o')
if ($LASTEXITCODE -ne 0) { throw 'embedded resource compilation failed' }
$objects += (Join-Path $build 'embedded_resources.o')

if ($Plugin) {
  $pluginDir = Join-Path $dist "$FrameworkDirName\plugins\v3_freight"
  New-Item -ItemType Directory -Force $pluginDir | Out-Null
  $out = Join-Path $pluginDir 'v3_freight.dll'
  Write-Host "LINK $out"
  & $gpp -shared -static '-Wl,--exclude-all-symbols' '-Wl,--no-insert-timestamp' '-Wl,--strip-debug' '-Wl,--gc-sections' -o $out @objects `
    '-ldxguid' '-luuid' '-luser32' '-lgdi32' '-lshell32' '-lole32' '-ladvapi32' '-lversion'
  if ($LASTEXITCODE -ne 0) { throw "plugin link failed" }

  Copy-Item -LiteralPath (Join-Path $root 'LICENSE') -Destination (Join-Path $pluginDir 'LICENSE') -Force
  Copy-Item -LiteralPath (Join-Path $root 'THIRD_PARTY_NOTICES.txt') -Destination (Join-Path $pluginDir 'THIRD_PARTY_NOTICES.txt') -Force

  $shaAlg = [System.Security.Cryptography.SHA256]::Create()
  $shaStream = [IO.File]::Open($out, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
  try {
    $sha = [BitConverter]::ToString($shaAlg.ComputeHash($shaStream)).Replace('-', '').ToLowerInvariant()
  } finally {
    $shaStream.Dispose()
    $shaAlg.Dispose()
  }
  $gameBuilds = if ($Profile -eq '1.15.3') { 'release/1.15.3;6b0d428d-612f000' } else { 'release/1.15.1' }
  $manifest = [ordered]@{
    schema_version        = 1
    id                    = 'v3_freight'
    name                  = 'V3 Freight Logistics'
    version               = $PluginVersion
    author                = 'NoFires'
    description           = 'Victoria 3 Freight Logistics & Ironroad Native Plugin'
    dll                   = 'v3_freight.dll'
    dll_sha256            = $sha
    min_api_version       = 2
    early_init            = $true
    require_build         = $true
    capabilities          = @('hook', 'gfx', 'config', 'content', 'gui')
    dependencies          = @()
    optional_dependencies = @('v3_memory', 'v3_simulation', 'v3_rendering', 'v3mf-overlay')
    game_builds           = $gameBuilds
    load_order            = 200
  }
  $manifestJson = ($manifest | ConvertTo-Json -Depth 4).Replace("`r`n", "`n") + "`n"
  $utf8NoBom = [Text.UTF8Encoding]::new($false)
  $manifestPath = Join-Path $pluginDir 'plugin.json'
  [IO.File]::WriteAllText($manifestPath, $manifestJson, $utf8NoBom)

  if ($V3mfSdk) {
    & $python -B (Join-Path $root 'tools\package_release.py') --check-sdk-headers --v3mf-sdk $V3mfSdk
    if ($LASTEXITCODE -ne 0) { throw "V3MF SDK header verification failed against '$V3mfSdk'" }
    $v3mfBuildScript = Join-Path $V3mfSdk 'tools\v3mf_build.py'
    if (-not (Test-Path -LiteralPath $v3mfBuildScript -PathType Leaf)) {
      throw "v3mf_build.py not found under -V3mfSdk '$V3mfSdk'"
    }
    & $python -B -X utf8 $v3mfBuildScript --check-plugin $pluginDir
    if ($LASTEXITCODE -ne 0) { throw "v3mf_build.py --check-plugin failed for '$pluginDir'" }
  }

  foreach ($path in @($out, $manifestPath)) {
    $item = Get-Item -LiteralPath $path
    Write-Host ("Built {0} ({1} bytes)" -f $item.FullName, $item.Length)
  }
} else {
  $runtime = Join-Path $dist 'freight'
  New-Item -ItemType Directory -Force $runtime | Out-Null
  $out = Join-Path $runtime 'freight.dll'
  Write-Host "LINK $out"
  & $gpp -shared -static '-Wl,--exclude-all-symbols' '-Wl,--no-insert-timestamp' '-Wl,--strip-debug' '-Wl,--gc-sections' -o $out @objects `
    '-ldxguid' '-luser32' '-lgdi32' '-lshell32' '-lole32' '-luuid' '-ladvapi32' '-lversion'
  if ($LASTEXITCODE -ne 0) { throw "link failed" }

  # Build the independent proxy; the core retains all embedded resources.
  $proxy = Join-Path $dist 'version.dll'
  & $gpp @cxxflags -shared -static '-Wl,--no-insert-timestamp' '-Wl,--strip-debug' '-Wl,--gc-sections' (Join-Path $here 'src\proxy.cpp') -o $proxy
  if ($LASTEXITCODE -ne 0) { throw 'proxy build failed' }
  foreach ($path in @($proxy, $out)) {
    $item = Get-Item -LiteralPath $path
    Write-Host ("Built {0} ({1} bytes)" -f $item.FullName, $item.Length)
  }
}
