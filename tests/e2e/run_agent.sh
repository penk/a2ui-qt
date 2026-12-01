#!/bin/sh
# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

set -eu
test_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo_dir=$(CDPATH= cd -- "$test_dir/../.." && pwd)
export UV_PROJECT_ENVIRONMENT="$repo_dir/build/agent/venv"
export UV_CACHE_DIR="$repo_dir/build/agent/cache"
export PYTHONDONTWRITEBYTECODE=1
export PYTHONPATH="$repo_dir/third_party/a2ui/python/a2ui_agent/src:$repo_dir/third_party/a2ui/python/a2ui_core/src:$repo_dir/third_party/a2ui/e2e/agents/python/src"
uv sync --frozen --quiet --project "$repo_dir/samples/agent"
# The QProcess PID must be the peer, so killing it also closes its pipes.
exec "$UV_PROJECT_ENVIRONMENT/bin/python" "$test_dir/agent.py" "$@"
