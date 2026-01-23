#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../firmware"
PORT="${1:-/dev/cu.usbmodemXXXX}"
idf.py -p "$PORT" monitor
