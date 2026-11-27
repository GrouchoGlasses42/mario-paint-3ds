#!/usr/bin/env bash
# Build the generated code (gen/) from your ROM:
#   1. trace the ROM running the title-screen demos and the test scripts
#   2. generate C from the ROM using that trace
# The output is derived from your ROM: it is gitignored and must not be
# distributed. Rebuild the desktop/3DS targets afterwards.
#
# Usage: tools/gen/gen.sh <rom.sfc>
set -euo pipefail
ROM=$1
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
MP="$ROOT/build/mp"
TRACE="$ROOT/scratch/trace.txt"
mkdir -p "$ROOT/scratch"

if [[ ! -x "$MP" ]]; then
  cmake -S "$ROOT" -B "$ROOT/build" >/dev/null
  cmake --build "$ROOT/build" -j8 >/dev/null
fi

# Trace with the ROM only (no native code), so the trace reflects the original.
rm -f "$TRACE"
"$MP" --headless --reference --frames=40000 --trace="$TRACE" "$ROM" | tail -1        # title + demos
for s in "$ROOT"/tests/scripts/*.txt; do
  "$MP" --headless --reference --script="$s" --trace="$TRACE" "$ROM" | tail -1
done

DISASM=()
[[ -d "$ROOT/refs/mp-disasm" ]] && DISASM=(--disasm "$ROOT/refs/mp-disasm")   # optional: static jump tables
python3 -I "$ROOT/tools/gen/recomp.py" "$ROM" "$TRACE" "$ROOT/gen" "${DISASM[@]}"
echo "Now rebuild: cmake --build build && make -f Makefile.3ds"
