#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
exec "$HOME/workspace/.venv-esphome/bin/python" run_thresholds.py
