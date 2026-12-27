#!/usr/bin/env bash
set -euo pipefail

PROD_KEYS="${1:-./nsp/prod.keys}"
HACBREWPACK="${HACBREWPACK:-hacbrewpack}"
TITLE_ID="0500A70012340000"

if [[ ! -f "./YotoSwitch.nso" ]]; then
    ./build.sh
fi

mkdir -p nsp/stage/exefs nsp/stage/control nsp/out
cp -f YotoSwitch.nso nsp/stage/exefs/main
cp -f YotoSwitch.nacp nsp/stage/control/control.nacp
cp -f icon.jpg nsp/stage/control/icon_AmericanEnglish.dat

if command -v npdmtool >/dev/null 2>&1; then
    npdmtool nsp/main.npdm.json nsp/stage/exefs/main.npdm
else
    docker run --rm --security-opt seccomp=unconfined \
        -v "$(pwd):/workspace" -w /workspace \
        devkitpro/devkita64:latest \
        npdmtool /workspace/nsp/main.npdm.json /workspace/nsp/stage/exefs/main.npdm
fi

if [[ ! -f "$PROD_KEYS" ]]; then
    echo "Staged ExeFS and Control files in nsp/stage/."
    echo "Place your console's prod.keys at '$PROD_KEYS' and ensure '$HACBREWPACK' is installed, then re-run."
    exit 0
fi

"$HACBREWPACK" \
    --keyset "$PROD_KEYS" \
    --titleid "$TITLE_ID" \
    --titlename "YotoSwitch" \
    --titlepublisher "YotoSwitch" \
    --exefsdir nsp/stage/exefs \
    --controldir nsp/stage/control \
    --noromfs \
    --nologo \
    --nspdir nsp/out

cp -f nsp/out/*.nsp ./YotoSwitch.nsp
echo "Built ./YotoSwitch.nsp"
