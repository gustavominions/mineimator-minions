param(
  [string]$BuildDir = "build-editor",
  [string]$FixtureRoot = "",
  [int]$Port = 47439
)
$ErrorActionPreference = "Stop"
if ($Port -lt 1024 -or $Port -gt 65535) { throw "invalid fixture port" }
if (Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue) { throw "fixture port already in use" }
$base = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { [System.IO.Path]::GetTempPath() }
$root = if ($FixtureRoot) { [IO.Path]::GetFullPath($FixtureRoot) } else { Join-Path $base ("legacy-pack-" + [guid]::NewGuid().ToString("N")) }
if (Test-Path -LiteralPath $root) { throw "fixture directory already exists" }
$install = Join-Path $root "install"
$profile = Join-Path $root "profile"
$tmp = Join-Path $root "tmp"
New-Item -ItemType Directory -Path $root, $profile, $tmp | Out-Null
cmake --install $BuildDir --config Release --prefix $install
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$app = Join-Path $install "Mine-imator Minions.exe"
$packs = Join-Path $install "Packs"
$fixture = Join-Path $root "fixture"
if (!(Test-Path -LiteralPath $app -PathType Leaf) -or !(Test-Path -LiteralPath $packs -PathType Container)) {
  throw "disposable editor or packs directory missing"
}
$environment = @{
  HOME = $profile
  USERPROFILE = $profile
  APPDATA = Join-Path $profile "AppData\Roaming"
  LOCALAPPDATA = Join-Path $profile "AppData\Local"
  TEMP = $tmp
  TMP = $tmp
  MINEIMATOR_MCP_TOKEN = $null
  MINEIMATOR_WORLD_ATLAS_TEST = $null
  MINEIMATOR_RETAIN_NATIVE_POINT_ATLAS = $null
  MINEIMATOR_NATIVE_LEGACY_PACK_FIXTURE = $null
}
foreach ($name in @("APPDATA", "LOCALAPPDATA")) {
  New-Item -ItemType Directory -Path $environment[$name] -Force | Out-Null
}
$old = @{}
$editor = $null
$native = $null
$test = $null
function Stop-Owned([System.Diagnostics.Process]$p) {
  if ($null -ne $p -and !$p.HasExited) {
    Stop-Process -Id $p.Id -Force
    if (!$p.WaitForExit(10000)) { throw "owned process did not exit" }
  }
}
function Check-NativeLog([string]$path) {
  $text = Get-Content -LiteralPath $path -Raw
  if ($text -notmatch 'Graphics API: D3D11' -or $text -notmatch 'Resources loaded') {
    throw "missing native D3D startup evidence"
  }
  if ($text -match 'Debug mode enabled|No cache found for shader|Could not open shader cache|Compiling .* shader failed|Shader: .*not found|Compiling shader_') {
    throw "release shader resource error"
  }
}
try {
  foreach ($key in $environment.Keys) {
    $old[$key] = [Environment]::GetEnvironmentVariable($key, "Process")
    [Environment]::SetEnvironmentVariable($key, $environment[$key], "Process")
  }
  $editor = Start-Process -FilePath $app -ArgumentList @("--gfx","d3d","--mcp-port","$Port") -WorkingDirectory $install -RedirectStandardOutput "$root\editor-out.log" -RedirectStandardError "$root\editor-error.log" -PassThru
  $deadline = [DateTime]::UtcNow.AddSeconds(240)
  $ready = $false
  while ([DateTime]::UtcNow -lt $deadline) {
    if ($editor.HasExited) { throw "disposable editor exited: $($editor.ExitCode)" }
    try {
      $health = Invoke-RestMethod -Uri "http://127.0.0.1:$Port/health" -TimeoutSec 2 -NoProxy
      if ($health.ok -eq $true -and $health.app -eq "Mine-imator" -and $health.port -eq $Port -and $health.assets_ready -eq $true -and $health.window_state -eq "") {
        $health | ConvertTo-Json | Set-Content "$root\health.json"
        $ready = $true
        break
      }
    } catch {}
    Start-Sleep -Seconds 1
  }
  if (!$ready) { throw "native pack fixture readiness timed out" }
  $python = (Get-Command python).Source
  $fixtureScript = Join-Path $PSScriptRoot "mcp_pack_persistence.py"
  $quoted = '"' + $fixtureScript + '"'
  $args = @($quoted, "--disposable-editor", "$Port", "--packs-directory", ('"' + $packs + '"'), "--legacy-fixture-directory", ('"' + $fixture + '"'))
  $test = Start-Process -FilePath $python -ArgumentList $args -RedirectStandardOutput "$root\fixture-out.log" -RedirectStandardError "$root\fixture-error.log" -PassThru
  if (!$test.WaitForExit(360000)) { throw "native pack fixture generation timed out" }
  if ($test.ExitCode -ne 0) { throw "native pack fixture failed: $($test.ExitCode)" }
  if (!(Select-String -LiteralPath "$root\fixture-out.log" -SimpleMatch "native legacy pack Save As fixtures generated" -Quiet)) {
    throw "missing generated pack fixture evidence"
  }
  if (!(Test-Path -LiteralPath "$fixture\names.txt" -PathType Leaf) -or
      (Get-Item -LiteralPath "$fixture\expected-large.zip").Length -le 50MB) {
    throw "missing large pack fixture"
  }
  Stop-Owned $editor
  Copy-Item -LiteralPath "$install\logs\latest.log" -Destination "$root\editor-native.log"
  Check-NativeLog "$root\editor-native.log"

  $env:MINEIMATOR_NATIVE_LEGACY_PACK_FIXTURE = $fixture
  $native = Start-Process -FilePath $app -ArgumentList @("--gfx","d3d","--no-mcp") -WorkingDirectory $install -RedirectStandardOutput "$root\native-out.log" -RedirectStandardError "$root\native-error.log" -PassThru
  if (!$native.WaitForExit(240000)) { throw "native legacy pack Save As timed out" }
  if ($native.ExitCode -ne 0) { throw "native legacy pack Save As failed: $($native.ExitCode)" }
  $log = Get-Content -LiteralPath "$root\native-error.log" -Raw
  foreach ($marker in @("native legacy pack Save As verified case 0", "native legacy pack Save As verified case 1", "native legacy pack Save As verified case 2", "native legacy pack Save As and large cache isolation passed")) {
    if (!$log.Contains($marker)) { throw "missing native evidence: $marker" }
  }
  Copy-Item -LiteralPath "$install\logs\latest.log" -Destination "$root\legacy-native.log"
  Check-NativeLog "$root\legacy-native.log"
  Write-Output "native Windows D3D Release legacy pack Save As passed"
} finally {
  Stop-Owned $test
  Stop-Owned $editor
  Stop-Owned $native
  foreach ($key in $old.Keys) {
    [Environment]::SetEnvironmentVariable($key, $old[$key], "Process")
  }
  foreach ($file in @("editor-out.log", "editor-error.log", "fixture-out.log", "fixture-error.log", "native-out.log", "native-error.log", "editor-native.log", "legacy-native.log")) {
    Get-Content -LiteralPath "$root\$file" -Tail 80 -ErrorAction SilentlyContinue
  }
  Get-Content -LiteralPath "$install\logs\latest.log" -Tail 120 -ErrorAction SilentlyContinue
}
