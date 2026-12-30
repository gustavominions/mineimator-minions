$ErrorActionPreference = "Stop"
$root = Join-Path $env:RUNNER_TEMP "independent-curves"
if (Test-Path -LiteralPath $root) { throw "independent curve fixture root already exists" }
New-Item -ItemType Directory -Path "$root\cache", "$root\tmp" -Force | Out-Null
$install = Join-Path $root "install"
cmake --install build-editor --config Release --prefix $install
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$app = Join-Path $install "Mine-imator Minions.exe"
if (!(Test-Path -LiteralPath $app -PathType Leaf)) { throw "disposable editor missing" }
$oldTemp = $env:TEMP
$oldTmp = $env:TMP
$env:TEMP = "$root\tmp"
$env:TMP = "$root\tmp"
$env:MINEIMATOR_INDEPENDENT_CURVES_QA = "1"
Remove-Item Env:MINEIMATOR_MCP_TOKEN,Env:MINEIMATOR_WORLD_ATLAS_TEST,Env:MINEIMATOR_WORLD_LIFECYCLE_FIXTURE,Env:MINEIMATOR_CURVE_CARDS_QA,Env:MINEIMATOR_NATIVE_KEYFRAME_MOVE_TEST,Env:MINEIMATOR_NATIVE_KEYFRAME_PASTE_TEST,Env:MINEIMATOR_NATIVE_RESET_TEMPLATE_TEST -ErrorAction SilentlyContinue
$port = 47429
$editor = Start-Process -FilePath $app -ArgumentList @("--gfx","d3d","--mcp-port","$port") -WorkingDirectory $install -RedirectStandardOutput "$root\editor-out.log" -RedirectStandardError "$root\editor.log" -PassThru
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
  if (!$ready) { throw "native independent curve fixture readiness timed out" }
  $script = (Resolve-Path "tests/mcp_channel_curves.py").Path
  $args = @("`"$script`"", "--disposable-editor", "$port")
  $test = Start-Process -FilePath (Get-Command python).Source -ArgumentList $args -RedirectStandardOutput "$root\fixture-out.log" -RedirectStandardError "$root\fixture-error.log" -PassThru
  try {
    if (!$test.WaitForExit(180000)) { throw "native independent curve fixture exceeded deadline" }
    if ($test.ExitCode -ne 0) { throw "native independent curve fixture failed: $($test.ExitCode)" }
    $out = Get-Content -Raw "$root\fixture-out.log"
    if ($out -notmatch 'independent channel curves, native interpolation/history, version 38/39/40 persistence and malformed input verified') {
      throw "missing independent curve assertion evidence"
    }
  } finally {
    if (!$test.HasExited) { Stop-Process -Id $test.Id -Force }
    Get-Content "$root\fixture-out.log", "$root\fixture-error.log" -ErrorAction SilentlyContinue
  }
  $log = Get-Content -Raw "$install\logs\latest.log"
  if ($log -notmatch 'Graphics API: D3D11' -or $log -notmatch 'Resources loaded') { throw "missing native D3D startup evidence" }
} finally {
  if (!$editor.HasExited) { Stop-Process -Id $editor.Id -Force }
  $env:TEMP = $oldTemp
  $env:TMP = $oldTmp
  Remove-Item Env:MINEIMATOR_INDEPENDENT_CURVES_QA -ErrorAction SilentlyContinue
  Get-Content "$root\editor.log" -Tail 120 -ErrorAction SilentlyContinue
  Get-Content "$install\logs\latest.log" -Tail 120 -ErrorAction SilentlyContinue
}
