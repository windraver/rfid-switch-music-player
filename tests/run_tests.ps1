$ErrorActionPreference = "Stop"
$ProjectDir = (Get-Location).Path

Write-Host "Compiling and running YotoSwitch host unit & HTTP integration tests inside Docker..." -ForegroundColor Cyan
docker run --rm --security-opt seccomp=unconfined `
    -v "${ProjectDir}:/workspace" `
    -w /workspace `
    devkitpro/devkita64:latest `
    bash -c "
        set -euo pipefail
        gcc -O2 -Wall -Wextra -c third_party/qrcodegen.c -o /tmp/qrcodegen.o
        g++ -O2 -Wall -Wextra -std=gnu++17 \
            -Itests/mock_switch -Isource -isystem third_party \
            tests/test_suite.cpp \
            source/library.cpp \
            source/nfc_reader.cpp \
            source/cast_client.cpp \
            source/sync_client.cpp \
            source/weather_client.cpp \
            source/web_server.cpp \
            /tmp/qrcodegen.o \
            -pthread -o /tmp/yotoswitch_tests
        /tmp/yotoswitch_tests
    "

if ($LASTEXITCODE -ne 0) {
    Write-Error "Tests failed!"
    exit $LASTEXITCODE
}
