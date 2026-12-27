param(
    [switch]$Clean
)

$ErrorActionPreference = "Stop"
$ProjectDir = (Get-Location).Path
$TargetCmd = if ($Clean) { "make clean && make -j`$(nproc)" } else { "make -j`$(nproc)" }

Write-Host "Building YotoSwitch (.nro + .nso + .nacp) using devkitpro/devkita64..." -ForegroundColor Cyan
docker run --rm --security-opt seccomp=unconfined `
    -v "${ProjectDir}:/workspace" `
    -w /workspace `
    devkitpro/devkita64:latest `
    bash -c "$TargetCmd"

if ($LASTEXITCODE -ne 0) {
    Write-Error "Build failed with exit code $LASTEXITCODE"
    exit $LASTEXITCODE
}

Write-Host "`nBuild succeeded! Output files:" -ForegroundColor Green
Get-ChildItem -Path (Join-Path $ProjectDir "YotoSwitch.*") -File |
    Where-Object { $_.Extension -in ".nro",".nso",".nacp" } |
    Format-Table Name, Length, LastWriteTime -AutoSize
