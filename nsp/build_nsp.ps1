param(
    [string]$ProdKeys = ".\nsp\prod.keys"
)

$ErrorActionPreference = "Stop"
$Root = (Get-Location).Path
$Stage = Join-Path $Root "nsp\stage"
$ExeFs = Join-Path $Stage "exefs"
$Control = Join-Path $Stage "control"
$OutDir = Join-Path $Root "nsp\out"

if (-not (Test-Path (Join-Path $Root "YotoSwitch.nso"))) {
    Write-Host "YotoSwitch.nso not found. Running build.ps1 first..." -ForegroundColor Yellow
    & (Join-Path $Root "build.ps1")
}

New-Item -ItemType Directory -Force -Path $ExeFs, $Control, $OutDir | Out-Null

# 1. Stage ExeFS (main + main.npdm) and Control (control.nacp + icon)
Copy-Item -Force (Join-Path $Root "YotoSwitch.nso") (Join-Path $ExeFs "main")
Copy-Item -Force (Join-Path $Root "YotoSwitch.nacp") (Join-Path $Control "control.nacp")
Copy-Item -Force (Join-Path $Root "icon.jpg") (Join-Path $Control "icon_AmericanEnglish.dat")

Write-Host "Generating main.npdm via devkitpro/devkita64 npdmtool..." -ForegroundColor Cyan
docker run --rm --security-opt seccomp=unconfined `
    -v "${Root}:/workspace" `
    -w /workspace `
    devkitpro/devkita64:latest `
    npdmtool /workspace/nsp/main.npdm.json /workspace/nsp/stage/exefs/main.npdm

if ($LASTEXITCODE -ne 0) {
    Write-Error "npdmtool failed!"
    exit $LASTEXITCODE
}

if (-not (Test-Path $ProdKeys)) {
    Write-Host "`nStaging complete in nsp\stage\!" -ForegroundColor Green
    Write-Host "Pass your Switch prod.keys path to build YotoSwitch.nsp:" -ForegroundColor Yellow
    Write-Host "  .\nsp\build_nsp.ps1 -ProdKeys 'C:\path\to\prod.keys'"
    exit 0
}

$TmpKeys = Join-Path $Stage ".tmp_prod.keys"
Copy-Item -Force $ProdKeys $TmpKeys
try {
    Write-Host "Packing standalone YotoSwitch.nsp via hacBrewPack in Docker..." -ForegroundColor Cyan
    docker run --rm --security-opt seccomp=unconfined `
        -v "${Root}:/workspace" `
        -w /workspace `
        devkitpro/devkita64:latest `
        bash -c '
            set -euo pipefail
            git clone --depth 1 -q https://github.com/pplatoon/hacBrewPack.git /tmp/hbp_src
            cp /tmp/hbp_src/config.mk.template /tmp/hbp_src/config.mk
            make -s -C /tmp/hbp_src -j4 >/dev/null 2>&1
            mkdir -p /workspace/nsp/out /tmp/hbp_work
            rm -rf /workspace/nsp/out/*
            cd /tmp/hbp_work
            /tmp/hbp_src/hacbrewpack \
                --keyset /workspace/nsp/stage/.tmp_prod.keys \
                --exefsdir /workspace/nsp/stage/exefs \
                --controldir /workspace/nsp/stage/control \
                --noromfs \
                --nologo \
                --nspdir /workspace/nsp/out >/dev/null 2>&1
            cp -f /workspace/nsp/out/*.nsp /workspace/YotoSwitch.nsp
        '
} finally {
    if (Test-Path $TmpKeys) { Remove-Item -Force $TmpKeys }
}

if (Test-Path (Join-Path $Root "YotoSwitch.nsp")) {
    Write-Host "`nCreated standalone installable NSP:" -ForegroundColor Green
    Get-Item (Join-Path $Root "YotoSwitch.nsp") | Format-Table Name, Length, LastWriteTime -AutoSize
}
