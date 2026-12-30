$ErrorActionPreference = "Stop"
$root = Join-Path $env:RUNNER_TEMP "animation-clip-panel-editor"
if (Test-Path $root) { throw "animation clip fixture directory already exists" }
New-Item -ItemType Directory -Path "$root\cache", "$root\tmp" -Force | Out-Null
cmake --install build-editor --config Release --prefix "$root\install"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$app = "$root\install\Mine-imator Minions.exe"
if (!(Test-Path $app)) { throw "disposable editor missing" }
$env:MINEIMATOR_ANIMATION_LAYERS_QA = "1"
$env:QT_SCALE_FACTOR = "1"
$env:QT_AUTO_SCREEN_SCALE_FACTOR = "0"
$oldTemp = $env:TEMP
$oldTmp = $env:TMP
$env:TEMP = "$root\tmp"
$env:TMP = "$root\tmp"
Remove-Item Env:MINEIMATOR_MCP_TOKEN,Env:MINEIMATOR_WORLD_ATLAS_TEST,Env:MINEIMATOR_RETAIN_NATIVE_POINT_ATLAS -ErrorAction SilentlyContinue
$port = 47431
$editor = Start-Process -FilePath $app -ArgumentList @("--gfx","d3d","--mcp-port","$port") -WorkingDirectory (Split-Path -Parent $app) -RedirectStandardOutput "$root\editor-out.log" -RedirectStandardError "$root\editor.log" -PassThru
try {
  $ready = $false
  $deadline = [DateTime]::UtcNow.AddSeconds(240)
  while ([DateTime]::UtcNow -lt $deadline) {
    if ($editor.HasExited) { throw "disposable editor exited: $($editor.ExitCode)" }
    try {
      $health = Invoke-RestMethod -Uri "http://127.0.0.1:$port/health" -TimeoutSec 2
      if ($health.ok -eq $true -and $health.app -eq "Mine-imator" -and $health.port -eq $port -and $health.assets_ready -eq $true -and $health.window_state -eq "") {
        $health | ConvertTo-Json | Set-Content "$root\health.json"
        $ready = $true
        break
      }
    } catch {}
    Start-Sleep -Seconds 1
  }
  if (!$ready) { throw "native animation clip fixture readiness timed out" }
  $script = (Resolve-Path "tests/mcp_animation_layer_panel.py").Path
  $arguments = @("`"$script`"", "--disposable-editor", "$port", "--editor-pid", "$($editor.Id)", "--trace", "`"$root\editor.log`"", "--screenshot", "`"$root\animation-layer-panel.png`"")
  $test = Start-Process -FilePath (Get-Command python).Source -ArgumentList $arguments -RedirectStandardOutput "$root\fixture-out.log" -RedirectStandardError "$root\fixture-error.log" -PassThru
  try {
    if (!$test.WaitForExit(120000)) { throw "native animation clip fixture exceeded deadline" }
    if ($test.ExitCode -ne 0) { throw "native animation clip fixture failed: $($test.ExitCode)" }
    $evidence = Get-Content -Raw "$root\fixture-out.log"
    if ($evidence -notmatch 'native animation layer panel physical stack controls passed' -or $evidence -notmatch 'native animation layer panel file save/load, source clip and undo passed' -or $evidence -notmatch 'native animation layer fade panel, exact neutral undo and authored envelope persistence passed' -or $evidence -notmatch 'native animation layer panel physical controls, history, persistence and reset passed') { throw "missing native clip file panel evidence" }
  } finally {
    if (!$test.HasExited) { Stop-Process -Id $test.Id -Force }
    Get-Content "$root\fixture-out.log", "$root\fixture-error.log" -ErrorAction SilentlyContinue
  }
  $log = Get-Content -Raw "$root\install\logs\latest.log"
  if ($log -notmatch 'Graphics API: D3D11' -or $log -notmatch 'Resources loaded') { throw "missing native D3D startup evidence" }
  foreach ($name in @("animation-layer-panel.png")) {
    if (!(Test-Path "$root\$name") -or (Get-Item "$root\$name").Length -le 0) { throw "missing native screenshot: $name" }
  }
} finally {
  if (!$editor.HasExited) { Stop-Process -Id $editor.Id -Force }
  $env:TEMP = $oldTemp
  $env:TMP = $oldTmp
  Remove-Item Env:MINEIMATOR_ANIMATION_LAYERS_QA -ErrorAction SilentlyContinue
  Get-Content "$root\editor.log" -Tail 120 -ErrorAction SilentlyContinue
}
