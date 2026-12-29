$ErrorActionPreference = "Stop"
$root = Join-Path $env:RUNNER_TEMP "native-atlas-cold-hit"
if (Test-Path -LiteralPath $root) { throw "atlas diagnostic root already exists" }
New-Item -ItemType Directory -Path $root | Out-Null
$install = Join-Path $root "install"
cmake --install build-editor --config Release --prefix $install
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$app = Join-Path $install "Mine-imator Minions.exe"
if (!(Test-Path -LiteralPath $app -PathType Leaf)) { throw "installed diagnostic editor missing" }
$profile = Join-Path $root "profile"
$env:HOME = $profile
$env:USERPROFILE = $profile
$env:APPDATA = Join-Path $profile "AppData\Roaming"
$env:LOCALAPPDATA = Join-Path $profile "AppData\Local"
foreach ($path in @($env:HOME, $env:APPDATA, $env:LOCALAPPDATA)) {
  New-Item -ItemType Directory -Path $path -Force | Out-Null
}
$env:MINEIMATOR_TEST_DATA_ROOT = $root
$env:MINEIMATOR_WORLD_ATLAS_TEST = "1"
$env:QT_HASH_SEED = "0"
$cacheDir = Join-Path $root "packcache"
if (Test-Path -LiteralPath $cacheDir) { throw "atlas cold diagnostic already has cache" }
function Invoke-AtlasFixture([string]$label) {
  $fixture = Join-Path $root $label
  if (Test-Path -LiteralPath $fixture) { throw "fixture already exists: $label" }
  python tests/world_lifecycle_fixture.py $fixture | Out-Host
  if ($LASTEXITCODE -ne 0) { throw "could not create fixture: $label" }
  $env:MINEIMATOR_WORLD_LIFECYCLE_FIXTURE = $fixture
  $stdout = Join-Path $root "$label-out.log"
  $stderr = Join-Path $root "$label-error.log"
  $proc = Start-Process -FilePath $app -ArgumentList @("--gfx","d3d","--no-mcp") -WorkingDirectory $install -RedirectStandardOutput $stdout -RedirectStandardError $stderr -PassThru
  try {
    if (!$proc.WaitForExit(180000)) {
      Stop-Process -Id $proc.Id -Force
      throw "native atlas fixture timed out: $label"
    }
    if ($proc.ExitCode -ne 0) { throw "native atlas fixture failed: $label" }
    $log = Get-Content -Raw -LiteralPath $stderr
    if ($log -notmatch 'world lifecycle checks passed' -or
        $log -notmatch 'preview packed vertex keys and expanded triangles verified' -or
        $log -notmatch 'uniform stone and neighboring air light verified' -or
        $log -notmatch 'uniform and packed lava preview emission verified') {
      throw "missing lifecycle evidence: $label"
    }
    $matches = [regex]::Matches($log, '(?m)^WORLD_ATLAS_CACHE ([01]) ([0-9]+) ([0-9a-f]{64}) ([0-9a-f]{64})\r?$')
    if ($matches.Count -ne 1) { throw "missing or duplicate atlas digest: $label" }
    $groups = $matches[0].Groups
    $result = [pscustomobject]@{
      label = $label
      hit = [int]$groups[1].Value
      populated = [int]$groups[2].Value
      raw = $groups[3].Value
      semantic = $groups[4].Value
    }
    if ($result.populated -le 0) { throw "empty atlas: $label" }
    Write-Host ($result | ConvertTo-Json -Compress)
    return $result
  }
  finally {
    Get-Content -LiteralPath $stdout -Tail 60 -ErrorAction SilentlyContinue | Out-Host
    Get-Content -LiteralPath $stderr -Tail 100 -ErrorAction SilentlyContinue | Out-Host
  }
}
try {
  $cold = Invoke-AtlasFixture "cold"
  if ($cold.hit -ne 0) { throw "cold fixture loaded prior cache" }
  $files = @(Get-ChildItem -LiteralPath $cacheDir -File -Filter "*.zip.packcache")
  if ($files.Count -ne 1 -or $files[0].Length -le 0) { throw "expected one committed pack cache after cold process" }
  $cache = $files[0].FullName
  $before = (Get-FileHash -Algorithm SHA256 -LiteralPath $cache).Hash
  $hit = Invoke-AtlasFixture "hit"
  if ($hit.hit -ne 1) { throw "second process did not reuse cache" }
  if ($cold.populated -ne $hit.populated -or $cold.raw -cne $hit.raw -or $cold.semantic -cne $hit.semantic) {
    throw "cold/hit atlas differs: $($cold | ConvertTo-Json -Compress) vs $($hit | ConvertTo-Json -Compress)"
  }
  $filesAfter = @(Get-ChildItem -LiteralPath $cacheDir -File -Filter "*.zip.packcache")
  if ($filesAfter.Count -ne 1 -or $filesAfter[0].FullName -ne $cache -or
      (Get-FileHash -Algorithm SHA256 -LiteralPath $cache).Hash -cne $before) {
    throw "cache changed in hit process"
  }
  Write-Host "Windows cold/hit atlas pixels and semantics verified"
  Write-Host "cache SHA256: $before"
}
finally {
  Remove-Item Env:MINEIMATOR_WORLD_LIFECYCLE_FIXTURE -ErrorAction SilentlyContinue
  Remove-Item Env:MINEIMATOR_WORLD_ATLAS_TEST -ErrorAction SilentlyContinue
  Remove-Item Env:MINEIMATOR_TEST_DATA_ROOT -ErrorAction SilentlyContinue
  Remove-Item Env:QT_HASH_SEED -ErrorAction SilentlyContinue
}
