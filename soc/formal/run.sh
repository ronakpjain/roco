#!/usr/bin/env bash
# Compatibility entry point for the SoC formal verification runner.
#
# Job definitions live in formal/jobs.py; execution lives in formal/runner.py.
# This wrapper keeps the documented `bash formal/run.sh <job> <mode>` command
# working for scripts, docs and CI.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${PYTHON:-python3}" "$here/run.py" "$@"
