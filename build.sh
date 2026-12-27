#!/usr/bin/env bash
set -euo pipefail

if [[ "${1:-}" == "clean" ]]; then
    CMD="make clean && make -j\$(nproc)"
else
    CMD="make -j\$(nproc)"
fi

if [[ -n "${DEVKITPRO:-}" && -d "${DEVKITPRO}/libnx" ]]; then
    eval "$CMD"
else
    docker run --rm --security-opt seccomp=unconfined \
        -v "$(pwd):/workspace" \
        -w /workspace \
        devkitpro/devkita64:latest \
        bash -c "$CMD"
fi

ls -lh YotoSwitch.nro YotoSwitch.nso YotoSwitch.nacp 2>/dev/null || true
