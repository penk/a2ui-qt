#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail
repo_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
build_dir=${1:-"$repo_root/build"}
build_dir=$(cd -- "$build_dir" && pwd)
export A2UI_CONFORMANCE_MANIFEST_DIR=${A2UI_CONFORMANCE_MANIFEST_DIR:-"$build_dir/manifest"}
export UV_PROJECT_ENVIRONMENT="$build_dir/uv/checker-venv"
export UV_CACHE_DIR="$build_dir/uv/cache"
export PYTHONDONTWRITEBYTECODE=1
export QT_QPA_PLATFORM=${QT_QPA_PLATFORM:-offscreen}
export QT_QUICK_CONTROLS_STYLE=Basic
mkdir -p -- "$A2UI_CONFORMANCE_MANIFEST_DIR"
A2UI_CONFORMANCE_MANIFEST_DIR=$(cd -- "$A2UI_CONFORMANCE_MANIFEST_DIR" && pwd)
export A2UI_CONFORMANCE_MANIFEST_DIR
# Remove receipts first: even an executable that never starts cannot reuse success.
rm -f -- "$A2UI_CONFORMANCE_MANIFEST_DIR/qt-core.complete" "$A2UI_CONFORMANCE_MANIFEST_DIR/qt-quick.complete"
result=0
ctest --test-dir "$build_dir" -L conformance --output-on-failure || result=1
# A standalone build-tree venv keeps all installation writes out of the submodule.
if [[ ! -x "$UV_PROJECT_ENVIRONMENT/bin/python" ]]; then
    uv venv "$UV_PROJECT_ENVIRONMENT"
fi
uv pip install --python "$UV_PROJECT_ENVIRONMENT/bin/python" 'PyYAML==6.0.3' 'jsonschema==4.26.0'
for harness in qt-core qt-quick; do
    corpus=core
    [[ $harness != qt-quick ]] || corpus=adapter
    if [[ ! -s "$A2UI_CONFORMANCE_MANIFEST_DIR/$harness.complete" ]]; then
        echo "Missing completion receipt for $harness" >&2
        result=1
    fi
    "$UV_PROJECT_ENVIRONMENT/bin/python" "$repo_root/third_party/a2ui/conformance/scripts/check_executed_cases.py" \
        --manifest-dir "$A2UI_CONFORMANCE_MANIFEST_DIR" --harness "$harness" --corpus "$corpus" \
        --matrix-out "$build_dir/$harness-matrix.md" || result=1
done
exit "$result"
