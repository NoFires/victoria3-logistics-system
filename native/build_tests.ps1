# -Offline skips deployment and runtime tests. Exact ABI checks need the selected game binary.
# -CoreOnly builds and runs only the offline C++ core unit tests (no game files or GUI window needed).
param([switch]$Offline,
      [switch]$CoreOnly,
      [ValidateSet('1.15.1','1.15.3')][string]$Profile = '1.15.3',
      [string]$Toolchain = $env:V3_TOOLCHAIN,
      [string]$GameRoot = $env:V3_GAME_ROOT)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
# Capture the host Python before prepending MSYS2 to PATH (MSYS2 may ship its own python.exe).
$pythonCmd = Get-Command python -ErrorAction SilentlyContinue
if (-not $pythonCmd) { $pythonCmd = Get-Command python3 -ErrorAction SilentlyContinue }
if (-not $pythonCmd) { throw 'Python not found in PATH.' }
$gpuPython = $pythonCmd.Source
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
if (-not (Test-Path -LiteralPath (Join-Path $tools 'g++.exe'))) {
  throw "MSYS2 UCRT64 g++.exe not found in '$tools'. Pass -Toolchain, set V3_TOOLCHAIN, or write the path to .local/toolchain.txt."
}
$env:Path = "$tools;$env:Path"
$gppExe = Join-Path $tools 'g++.exe'
$gccExe = Join-Path $tools 'gcc.exe'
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

function Invoke-ProcessJobs($jobs, [string]$phaseName) {
  if ($jobs.Count -eq 0) { return }
  $maxJobs = [Math]::Max(2, [Math]::Min(8, [Environment]::ProcessorCount))
  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  Write-Host ("{0}: {1} jobs (parallel={2})..." -f $phaseName, $jobs.Count, $maxJobs)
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
        $psi.Arguments = (($job.Args | ForEach-Object { Format-WindowsArg ([string]$_) }) -join ' ')
        $psi.UseShellExecute = $false
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
        $psi.CreateNoWindow = $true
        $proc = New-Object System.Diagnostics.Process
        $proc.StartInfo = $psi
        if (-not $proc.Start()) {
          $proc.Dispose()
          throw "Failed to start $phaseName for $($job.Label)"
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
          if ($stdoutText) { Write-Host $stdoutText.TrimEnd("`r", "`n") }
          if ($stderrText) { Write-Host $stderrText.TrimEnd("`r", "`n") }
          if ($exitCode -ne 0) {
            Write-Host ("FAIL [{0}]: {1} (exit {2})" -f $phaseName, $item.Job.Label, $exitCode)
            [void]$failures.Add("$($item.Job.Label) (exit $exitCode)")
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
  $sw.Stop()
  if ($failures.Count -gt 0) {
    throw ("{0} failed: {1}" -f $phaseName, ($failures -join '; '))
  }
  Write-Host ("{0}: done in {1:F2}s" -f $phaseName, $sw.Elapsed.TotalSeconds)
}

$testBuild = Join-Path $here 'build\tests'
if ($Offline) { $testBuild = Join-Path $testBuild "offline-$Profile" }
$profileFlags = @()
if ($Profile -eq '1.15.3') { $profileFlags += '-DFREIGHT_PROFILE_1153' }
$prefixMap = "-ffile-prefix-map=$root=."
New-Item -ItemType Directory -Force $testBuild | Out-Null

if (-not $CoreOnly) {
  & $gpuPython -B (Join-Path $root 'tools/test_recovery_core.py')
  if ($LASTEXITCODE -ne 0) { throw 'native discovery regression tests failed' }
}

# Isolated object directories per flag bucket so no TU overwrites another bucket's .o.
$objDirs = @{}
foreach ($bucket in @('c0', 'a', 'b', 'c', 'c-uni', 'd', 'd-imgui', 'e', 'f', 'harness')) {
  $dir = Join-Path $testBuild "obj-$bucket"
  New-Item -ItemType Directory -Force $dir | Out-Null
  $objDirs[$bucket] = $dir
}

$compileJobs = New-Object System.Collections.ArrayList
$linkJobs = New-Object System.Collections.ArrayList
$compiledMap = @{}

function Add-CompileJob([string]$bucket, [string]$compiler, [string[]]$flags, [string]$srcRel, [string]$objName = '') {
  $srcPath = Join-Path $here $srcRel
  if (-not $objName) { $objName = [IO.Path]::GetFileNameWithoutExtension($srcRel) + '.o' }
  $objPath = Join-Path $objDirs[$bucket] $objName
  $key = "$bucket|$objName"
  if ($compiledMap.ContainsKey($key)) { return $compiledMap[$key] }
  $compiledMap[$key] = $objPath
  $argsList = @()
  if ($ccache) {
    $exe = $ccache
    $argsList += $compiler
  } else {
    $exe = $compiler
  }
  $argsList += $flags
  $argsList += @($prefixMap, '-c', $srcPath, '-o', $objPath)
  [void]$compileJobs.Add([pscustomobject]@{
    Label = "[$bucket] $srcRel"
    Exe   = $exe
    Args  = $argsList
  })
  return $objPath
}

function Add-LinkJob([string]$exeName, [string[]]$objs, [string[]]$linkFlags) {
  $outExe = Join-Path $testBuild $exeName
  $argsList = @()
  $argsList += $profileFlags
  $argsList += @('-std=c++20', '-O2', '-static', '-o', $outExe)
  $argsList += $objs
  $argsList += $linkFlags
  [void]$linkJobs.Add([pscustomobject]@{
    Label = $exeName
    Exe   = $gppExe
    Args  = $argsList
  })
}

# Exact per-bucket compile flag sets.
$flagsC0     = @('-O2', '-D_WIN32_WINNT=0x0A00', "-I$here\third_party\minhook")
$flagsA      = $profileFlags + @('-std=c++20', '-O2', "-I$here\src")
$flagsB      = $flagsA + @('-DNOMINMAX')
$flagsC      = $flagsB + @("-I$here\third_party\minhook\include")
$flagsCUni   = $flagsC + @('-municode')
$flagsD      = $flagsA + @('-DUNICODE', '-D_UNICODE', '-DNOMINMAX')
$flagsDImgui = $flagsD + @("-I$here\third_party\imgui")
$flagsE      = $flagsD + @("-I$here\third_party\v3mf", "-I$here\third_party\v3mf\sdk")
$flagsF      = $flagsE + @('-DFREIGHT_ENABLE_V3MF_BRIDGE_CORE')
$flagsHarness = $profileFlags + @('-std=c++20', '-O2', '-municode')
$libsD       = @('-ladvapi32', '-lshell32', '-lole32', '-luuid')
$libsDImgui  = $libsD + @('-ldwmapi')

# Phase 1a: Bucket C0 (MinHook C sources, compiled once and reused).
$desktopHooks = @()
foreach ($source in @('buffer.c', 'hook.c', 'trampoline.c', 'hde/hde64.c')) {
  $objName = 'desktop_' + [IO.Path]::GetFileNameWithoutExtension($source) + '.o'
  $desktopHooks += (Add-CompileJob 'c0' $gccExe $flagsC0 "third_party/minhook/src/$source" $objName)
}

# Non-CoreOnly executables (built in the same parallel compile/link waves).
if (-not $CoreOnly) {
  $harnessObj = Add-CompileJob 'harness' $gppExe $flagsHarness 'test\harness.cpp'
  Add-LinkJob 'harness.exe' @($harnessObj) @('-municode', '-ld3d11', '-ldxgi', '-luser32', '-lgdi32')

  $deskObj = Add-CompileJob 'c-uni' $gppExe $flagsCUni 'test\desktop_test_input_tests.cpp'
  Add-LinkJob 'desktop_test_input_tests.exe' (@($deskObj) + $desktopHooks) @('-municode', '-luser32')
}

# Phase 1b: Bucket A (26 single-TU tests).
$bucketATests = @(
  'readback_format_tests', 'frame_timing_tests', 'native_access_tests',
  'native_port_approach_tests', 'native_snapshot_tests', 'native_vfs_tests',
  'native_rail_tests', 'native_shipping_tests', 'native_domestic_tests',
  'native_world_trade_tests', 'native_trade_routes_tests', 'native_trade_geometry_tests',
  'native_splines_tests', 'native_sea_geography_tests', 'native_ports_tests',
  'native_economy_tests', 'publish_key_tests', 'state_panel_tests',
  'state_market_tests', 'goods_catalog_tests', 'market_panel_tests',
  'arrow_geometry_tests', 'arrow_scope_tests', 'arrow_lease_tests',
  'freight_quote_tests', 'test_economy_v2_model'
)
foreach ($name in $bucketATests) {
  $obj = Add-CompileJob 'a' $gppExe $flagsA "test\$name.cpp"
  Add-LinkJob "$name.exe" @($obj) @()
}

# Phase 1c: Bucket B (2 single-TU tests with -DNOMINMAX).
foreach ($name in @('gui_variable_keys_tests', 'ribbon_cache_tests')) {
  $obj = Add-CompileJob 'b' $gppExe $flagsB "test\$name.cpp"
  Add-LinkJob "$name.exe" @($obj) @()
}

# Phase 1d: Bucket C (MinHook header + @desktopHooks -luser32).
$sortObj = Add-CompileJob 'c' $gppExe $flagsC 'test\native_logistics_sort_tests.cpp'
Add-LinkJob 'native_logistics_sort_tests.exe' (@($sortObj) + $desktopHooks) @('-luser32')

# Phase 1e: Bucket D shared src/*.cpp (compiled ONCE each, reused across all multi-TU tests).
$dSrcObjs = @{}
foreach ($srcName in @('util', 'log', 'route_data', 'freight', 'freight_engine',
                       'native_trade_view', 'freight_worker', 'logistics_ui',
                       'logistics_session', 'dev_snapshot', 'preview_worker')) {
  $dSrcObjs[$srcName] = Add-CompileJob 'd' $gppExe $flagsD "src\$srcName.cpp"
}

# Bucket D single-TU tests (6).
foreach ($name in @('domestic_shadow_economy_tests', 'shadow_state_store_tests',
                    'shadow_session_tests', 'native_economy_write_tests',
                    'economy_controls_tests', 'test_warehouse_model')) {
  $obj = Add-CompileJob 'd' $gppExe $flagsD "test\$name.cpp"
  Add-LinkJob "$name.exe" @($obj) @()
}

# Bucket D multi-TU tests (9).
$dMultiSpecs = @(
  @{ Name = 'spline_tests';             Srcs = @('route_data', 'util', 'log') },
  @{ Name = 'freight_tests';            Srcs = @('freight', 'route_data', 'util', 'log') },
  @{ Name = 'logistics_capacity_tests'; Srcs = @('dev_snapshot', 'freight', 'route_data', 'util', 'log') },
  @{ Name = 'freight_engine_tests';     Srcs = @('freight_engine', 'native_trade_view', 'freight_worker', 'freight', 'route_data', 'util', 'log') },
  @{ Name = 'logistics_session_tests';  Srcs = @('logistics_session', 'freight_worker', 'freight_engine', 'native_trade_view', 'freight', 'logistics_ui', 'route_data', 'util', 'log') },
  @{ Name = 'native_trade_view_tests';  Srcs = @('native_trade_view', 'logistics_session', 'freight_worker', 'freight_engine', 'freight', 'logistics_ui', 'route_data', 'util', 'log') },
  @{ Name = 'dev_snapshot_tests';       Srcs = @('dev_snapshot', 'logistics_session', 'freight_worker', 'freight_engine', 'native_trade_view', 'freight', 'logistics_ui', 'route_data', 'util', 'log') },
  @{ Name = 'freight_scale_tests';      Srcs = @('dev_snapshot', 'freight_engine', 'native_trade_view', 'freight', 'route_data', 'util', 'log') },
  @{ Name = 'preview_worker_tests';     Srcs = @('preview_worker', 'route_data', 'util', 'log') }
)
foreach ($spec in $dMultiSpecs) {
  $obj = Add-CompileJob 'd' $gppExe $flagsD "test\$($spec.Name).cpp"
  $objs = @($obj) + ($spec.Srcs | ForEach-Object { $dSrcObjs[$_] })
  Add-LinkJob "$($spec.Name).exe" $objs $libsD
}

# Phase 1f: Bucket D+ImGui (logistics_ui_tests reuses Bucket D objects).
$uiObjs = @(
  (Add-CompileJob 'd-imgui' $gppExe $flagsDImgui 'test\logistics_ui_tests.cpp'),
  $dSrcObjs['logistics_ui'],
  (Add-CompileJob 'd-imgui' $gppExe $flagsDImgui 'src\logistics_panel.cpp'),
  $dSrcObjs['freight'],
  $dSrcObjs['route_data'],
  $dSrcObjs['util'],
  $dSrcObjs['log'],
  (Add-CompileJob 'd-imgui' $gppExe $flagsDImgui 'third_party\imgui\imgui.cpp'),
  (Add-CompileJob 'd-imgui' $gppExe $flagsDImgui 'third_party\imgui\imgui_draw.cpp'),
  (Add-CompileJob 'd-imgui' $gppExe $flagsDImgui 'third_party\imgui\imgui_tables.cpp'),
  (Add-CompileJob 'd-imgui' $gppExe $flagsDImgui 'third_party\imgui\imgui_widgets.cpp')
)
Add-LinkJob 'logistics_ui_tests.exe' $uiObjs $libsDImgui

# Phase 1g: Bucket E (V3MF SDK headers).
$cfgTestObj = Add-CompileJob 'e' $gppExe $flagsE 'test\v3mf_config_bridge_tests.cpp'
$cfgSrcObj  = Add-CompileJob 'e' $gppExe $flagsE 'src\v3mf_config_bridge.cpp'
Add-LinkJob 'v3mf_config_bridge_tests.exe' @($cfgTestObj, $cfgSrcObj) @()

$gfxTestObj = Add-CompileJob 'e' $gppExe $flagsE 'test\gfx_host_adapter_tests.cpp'
$gfxSrcObj  = Add-CompileJob 'e' $gppExe $flagsE 'src\gfx_host_adapter.cpp'
Add-LinkJob 'gfx_host_adapter_tests.exe' @($gfxTestObj, $gfxSrcObj) @()

$mapTestObj = Add-CompileJob 'e' $gppExe $flagsE 'test\map_overlay_adapter_tests.cpp'
$mapSrcObj  = Add-CompileJob 'e' $gppExe $flagsE 'src\map_overlay_adapter.cpp'
Add-LinkJob 'map_overlay_adapter_tests.exe' @($mapTestObj, $mapSrcObj) @()

$panelTestObj = Add-CompileJob 'e' $gppExe $flagsE 'test\v3mf_panel_adapter_tests.cpp'
$panelSrcObj  = Add-CompileJob 'e' $gppExe $flagsE 'src\v3mf_panel_adapter.cpp'
Add-LinkJob 'v3mf_panel_adapter_tests.exe' @($panelTestObj, $panelSrcObj) @()

$migTestObj = Add-CompileJob 'e' $gppExe $flagsE 'test\editable_resources_migration_tests.cpp'
Add-LinkJob 'editable_resources_migration_tests.exe' @($migTestObj, $dSrcObjs['util']) $libsD

# Phase 1h: Bucket F (V3MF plugin bridge core; must compile separately with FREIGHT_ENABLE_V3MF_BRIDGE_CORE).
$plugTestObj = Add-CompileJob 'f' $gppExe $flagsF 'test\v3mf_plugin_tests.cpp'
$plugSrcObj  = Add-CompileJob 'f' $gppExe $flagsF 'src\v3mf_plugin.cpp'
Add-LinkJob 'v3mf_plugin_tests.exe' @($plugTestObj, $plugSrcObj) @()

# Execute Phase 1 (parallel compile with ccache) and Phase 2 (parallel link without ccache).
Invoke-ProcessJobs $compileJobs 'Phase 1 compile'
Invoke-ProcessJobs $linkJobs 'Phase 2 link'
if (-not $CoreOnly) {
  Write-Host "Built $testBuild\harness.exe"
}

# Phase 3: strictly sequential execution in the original order (zero temp-file/log/env races).
function Run-TestExe([string]$name) {
  & (Join-Path $testBuild "$name.exe")
  if ($LASTEXITCODE -ne 0) { throw "$name failed" }
}

$runSw = [System.Diagnostics.Stopwatch]::StartNew()
if (-not $CoreOnly) { Run-TestExe 'desktop_test_input_tests' }
Run-TestExe 'readback_format_tests'
Run-TestExe 'native_logistics_sort_tests'
Run-TestExe 'frame_timing_tests'
& $gpuPython (Join-Path $root 'tools/test_frame_timing.py')
if ($LASTEXITCODE -ne 0) { throw 'frame timing parser tests failed' }
Run-TestExe 'gui_variable_keys_tests'
Run-TestExe 'native_access_tests'
Run-TestExe 'native_port_approach_tests'
Run-TestExe 'native_snapshot_tests'
Run-TestExe 'native_vfs_tests'
Run-TestExe 'native_rail_tests'
Run-TestExe 'native_shipping_tests'
Run-TestExe 'native_domestic_tests'
Run-TestExe 'native_world_trade_tests'
Run-TestExe 'native_trade_routes_tests'
Run-TestExe 'native_trade_geometry_tests'
Run-TestExe 'native_splines_tests'
Run-TestExe 'native_sea_geography_tests'
Run-TestExe 'native_ports_tests'
if (-not $CoreOnly -and (!$Offline -or $Profile -eq '1.15.3')) {
  $exeArgs = @()
  if ($GameRoot) { $exeArgs = @('--exe', (Join-Path $GameRoot 'binaries\victoria3.exe')) }
  foreach ($test in @('verify_native_profile', 'test_native_trade_selector', 'test_native_sort_abi', 'test_native_world_hub')) {
    & $gpuPython -B (Join-Path $root "tools\$test.py") --profile $Profile @exeArgs
    if ($LASTEXITCODE -ne 0) { throw "Exact-build $Profile test failed: $test" }
  }
} elseif (-not $CoreOnly) {
  Write-Host "SKIP exact-build ABI for legacy $Profile offline fixtures"
}
Run-TestExe 'native_economy_tests'
Run-TestExe 'publish_key_tests'
Run-TestExe 'state_panel_tests'
Run-TestExe 'state_market_tests'
Run-TestExe 'goods_catalog_tests'
Run-TestExe 'market_panel_tests'
Run-TestExe 'arrow_geometry_tests'
Run-TestExe 'spline_tests'
if (-not $CoreOnly) {
  & $gpuPython -B (Join-Path $root 'tools\test_splines.py')
  if ($LASTEXITCODE -ne 0) { throw 'spline source/link decoder tests failed' }
}
Run-TestExe 'arrow_scope_tests'
Run-TestExe 'arrow_lease_tests'
Run-TestExe 'freight_tests'
Run-TestExe 'logistics_capacity_tests'
Run-TestExe 'freight_quote_tests'
Run-TestExe 'domestic_shadow_economy_tests'
Run-TestExe 'shadow_state_store_tests'
Run-TestExe 'test_warehouse_model'
Run-TestExe 'shadow_session_tests'
Run-TestExe 'native_economy_write_tests'
Run-TestExe 'economy_controls_tests'
Run-TestExe 'test_economy_v2_model'
Run-TestExe 'freight_engine_tests'
Run-TestExe 'logistics_session_tests'
Run-TestExe 'native_trade_view_tests'
Run-TestExe 'dev_snapshot_tests'
Run-TestExe 'freight_scale_tests'
Run-TestExe 'ribbon_cache_tests'
Run-TestExe 'preview_worker_tests'
Run-TestExe 'logistics_ui_tests'
Run-TestExe 'v3mf_plugin_tests'
Run-TestExe 'v3mf_config_bridge_tests'
Run-TestExe 'gfx_host_adapter_tests'
Run-TestExe 'map_overlay_adapter_tests'
Run-TestExe 'v3mf_panel_adapter_tests'
Run-TestExe 'editable_resources_migration_tests'
$runSw.Stop()
Write-Host ("Phase 3 run: done in {0:F2}s" -f $runSw.Elapsed.TotalSeconds)

if ($CoreOnly) {
  Write-Host "PASS core C++ unit tests ($Profile)"
  return
}

$flowArgs = @('--toolchain', $tools, '--out-dir', $testBuild)
if ($GameRoot) { $flowArgs += @('--game-root', $GameRoot) }
& $gpuPython -B (Join-Path $root "tools\test_flow_gpu.py") @flowArgs
if ($LASTEXITCODE -ne 0) { throw 'flow shader GPU tests failed' }

foreach ($test in @('test_flow_shader.py', 'test_helpers.py', 'test_native_gui.py', 'test_release_packaging.py')) {
  & $gpuPython -B (Join-Path $root "tools\$test")
  if ($LASTEXITCODE -ne 0) { throw "Offline Python test failed: $test" }
}

$savedToolchain = $env:V3_TOOLCHAIN
try {
  $env:V3_TOOLCHAIN = $tools
  & $gpuPython -B (Join-Path $root "tools\test_freight_loader.py")
  if ($LASTEXITCODE -ne 0) { throw "freight loader tests failed" }
} finally {
  $env:V3_TOOLCHAIN = $savedToolchain
}

if ($Offline) {
  Write-Host 'PASS offline tests (deployment and DLL runtime suites are separate)'
  return
}

& $gpuPython -B (Join-Path $root "tools\test_freight_deploy.py")
if ($LASTEXITCODE -ne 0) { throw "freight deployment tests failed" }

if ((Test-Path -LiteralPath (Join-Path $root "dist\freight\freight.dll")) -and
    (Test-Path -LiteralPath (Join-Path $root "dist\version.dll"))) {
  & (Join-Path $testBuild 'desktop_test_input_tests.exe') --runtime (Join-Path $root 'dist/version.dll')
  if ($LASTEXITCODE -ne 0) { throw 'isolated desktop GPU capture tests failed' }
  & (Join-Path $testBuild 'desktop_test_input_tests.exe') --runtime-bgra (Join-Path $root 'dist/version.dll')
  if ($LASTEXITCODE -ne 0) { throw 'isolated desktop BGRA capture tests failed' }
  & $gpuPython -B (Join-Path $root "tools\test_freight_loader.py") --runtime
  if ($LASTEXITCODE -ne 0) { throw "freight runtime directory tests failed" }
  $guiRuntimeArgs = @('-Toolchain', $tools, '-Profile', $Profile)
  if ($GameRoot) { $guiRuntimeArgs += @('-GameRoot', $GameRoot) }
  & powershell -ExecutionPolicy Bypass -File (Join-Path $root 'tools/test_native_gui_runtime.ps1') @guiRuntimeArgs
  if ($LASTEXITCODE -ne 0) { throw 'native GUI runtime/archive tests failed' }
  & powershell -ExecutionPolicy Bypass -File (Join-Path $root 'tools/test_frame_timing_runtime.ps1')
  if ($LASTEXITCODE -ne 0) { throw 'frame timing runtime tests failed' }
}
