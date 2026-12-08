#!/bin/sh
# Level the programs: build, render (writes build/levels.json), regenerate src/presets_gen.h, rebuild.
set -e
cd "$(dirname "$0")/.."
SDK=${SDK:-../mpc-plugin-builder-sdk}
for pass in 1 2; do
    (cd "$SDK" && python3 tools/build.py "$OLDPWD" >/dev/null)
    ./tests/run.sh >/dev/null || true
    python3 tools/make_presets.py
done
(cd "$SDK" && python3 tools/build.py "$OLDPWD" | tail -1)
