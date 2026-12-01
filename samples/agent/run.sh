#!/bin/sh
# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

set -eu
agent_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo_dir=$(CDPATH= cd -- "$agent_dir/../.." && pwd)
# Never create a virtualenv, cache or bytecode in the read-only submodule.
export UV_PROJECT_ENVIRONMENT="$repo_dir/build/agent/venv"
export UV_CACHE_DIR="$repo_dir/build/agent/cache"
export PYTHONDONTWRITEBYTECODE=1
# Load SDK sources from the pinned submodule, including its schema resources.
export PYTHONPATH="$repo_dir/third_party/a2ui/python/a2ui_agent/src:$repo_dir/third_party/a2ui/python/a2ui_core/src${PYTHONPATH:+:$PYTHONPATH}"
exec uv run --frozen --project "$agent_dir" python "$agent_dir/agent.py" "$@"
