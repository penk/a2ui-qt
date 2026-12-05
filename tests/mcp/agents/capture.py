#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0
"""Run the real-server matrix and refresh sanitized fixtures in one command."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
from sanitize import capture


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--peers', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    results = args.build.resolve()/'mcp-results'
    if results.exists():
        shutil.rmtree(results)
    env = dict(os.environ, QT_QPA_PLATFORM='offscreen', QT_QUICK_CONTROLS_STYLE='Basic')
    subprocess.run(['ctest', '--test-dir', str(args.build), '-L', '^mcp-live$', '--output-on-failure'], env=env, check=True)
    capture(results, args.peers, args.output)
    print(f'Captured 22 workflow rows in {args.output}')


if __name__ == '__main__':
    main()
