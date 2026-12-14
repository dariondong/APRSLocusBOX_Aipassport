#!/usr/bin/env bash
# CI entry for the English-default firmware (overseas profile). Kept separate
# from the Chinese build: only `BOX_UI_LANG_EN=ON` swaps the string table and the
# output goes to build-en/. No CLI arguments (see ci-build-firmware.sh).
set -euo pipefail
repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${repo_root}"
./tools/validate.sh --firmware-en 2>&1 | tee ./build-failure-en.log
