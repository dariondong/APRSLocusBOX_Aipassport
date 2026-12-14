#!/usr/bin/env bash
# CI entry for the Chinese-default firmware. No CLI arguments on purpose: the
# esp-idf-ci-action embeds `command` inside single quotes, which drops/mangles
# extra arguments; a bare script path keeps the invocation intact. Runs the full
# gate (static checks + Chinese firmware) and tees output for the failure artifact.
set -euo pipefail
repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${repo_root}"
./tools/validate.sh --all 2>&1 | tee ./build-failure.log
