# Attiva Node 26.14.0 e pnpm 11.29.0 nella shell corrente per brave-core
# senza modificare il Node 24 globale usato dal progetto Electron desktop.
$n26 = Join-Path $env:LOCALAPPDATA "nvm\v26.14.0"
if (-not (Test-Path $n26)) {
  Write-Error "Node v26.14.0 non trovato in $n26. Esegui: nvm install 26.14.0"
  exit 1
}
$env:PATH = "$n26;$env:PATH"
$braveDir = Split-Path -Parent $PSScriptRoot
Set-Location $braveDir
Write-Host "Node: $(node -v) | pnpm: $(pnpm -v) | branch: $(git branch --show-current)"
