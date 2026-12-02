#!/usr/bin/env bash
# The same driver serves Linux, Steam Deck and macOS, for every title.
set -euo pipefail
engine="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
exec "${PYTHON:-python3}" "$engine/tools/build_game.py" "$@"
