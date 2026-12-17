# Install the LazyCoder CLI on Windows (10/11).
#
#   irm https://lazycoder.lazyconverter.space/install-cli.ps1 | iex
#
# Downloads the latest LazyCoder installer and runs it silently: it ships
# both the desktop app and lazycoder-cli with their Qt runtime.
# Running this command accepts the LazyCoder Terms & Privacy policy
# (https://lazycoder.lazyconverter.space/terms).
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

  Write-Host "Downloading LazyCoder $($manifest.version) installer"
  Invoke-WebRequest -UseBasicParsing -Uri $entry.parts[0] -OutFile "$tmp\setup.exe"

  Write-Host "Installing (desktop app + lazycoder-cli)…"
  $process = Start-Process -FilePath "$tmp\setup.exe" -ArgumentList "/S" -Wait -PassThru
  if ($process.ExitCode -ne 0) { throw "installer exited with code $($process.ExitCode)" }

  $cli = Join-Path $env:LOCALAPPDATA "Programs\LazyCoder\lazycoder-cli.exe"
  if (Test-Path $cli) {
    Write-Host "Installed: $cli"
    & $cli --version
  } else {
    Write-Host "Installed LazyCoder $($manifest.version). Open a new terminal and run: lazycoder-cli --version"
  }
} finally {
  Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}
