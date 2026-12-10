param(
    [string]$Build = 'build/demo-release',
    [int]$Port = 8765
)

$ErrorActionPreference = 'Stop'
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    python -B demo/server.py --build $Build --port $Port
    exit $LASTEXITCODE
} finally {
    Pop-Location
}
