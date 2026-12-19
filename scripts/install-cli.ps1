# Install the LazyCode CLI on Windows (10/11).
#
#   irm https://lazycode.lazyconverter.space/install-cli.ps1 | iex
#
# Downloads the latest LazyCode installer and runs it silently: it ships
# both the desktop app and lazycode with their Qt runtime.
# Running this command accepts the LazyCode Terms & Privacy policy
# (https://lazycode.lazyconverter.space/terms).
$ErrorActionPreference = "Stop"

$manifestUrl = if ($env:LAZYCODER_MANIFEST_URL) { $env:LAZYCODER_MANIFEST_URL }
               else { "https://lazychatapp.lazyconverter.space/updates/manifest.json" }
$tmp = Join-Path $env:TEMP ("lazycoder-install-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

try {
  Write-Host "Fetching $manifestUrl"
  Invoke-WebRequest -UseBasicParsing -Uri $manifestUrl -OutFile "$tmp\manifest.json"
  $manifest = Get-Content "$tmp\manifest.json" -Raw | ConvertFrom-Json
  $entry = $manifest.platforms.windows | Where-Object { $_.format -eq "exe" } | Select-Object -First 1
  if (-not $entry) { throw "no Windows installer found in the update manifest" }

  Write-Host "Downloading LazyCode $($manifest.version) installer"
  Invoke-WebRequest -UseBasicParsing -Uri $entry.parts[0] -OutFile "$tmp\setup.exe"

  Write-Host "Installing (desktop app + lazycode)…"
  $process = Start-Process -FilePath "$tmp\setup.exe" -ArgumentList "/S" -Wait -PassThru
  if ($process.ExitCode -ne 0) { throw "installer exited with code $($process.ExitCode)" }

  $cli = Join-Path $env:LOCALAPPDATA "Programs\LazyCode\lazycode.exe"
  if (Test-Path $cli) {
    Write-Host "Installed: $cli"
    & $cli --version
  } else {
    Write-Host "Installed LazyCode $($manifest.version). Open a new terminal and run: lazycode --version"
  }
} finally {
  Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}
