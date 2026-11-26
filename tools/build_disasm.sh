#!/usr/bin/env bash
# Reassemble the Mario Paint disassembly (cross-platform port of Assemble_MPAINT.bat)
# and check that the result matches the original ROM byte for byte.
#
# Usage: tools/build_disasm.sh <rom.sfc> [disasm_dir]
set -euo pipefail

ROM=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
DIS=${2:-"$(dirname "$0")/../refs/mp-disasm"}
TOOLS=$(cd "$(dirname "$0")" && pwd)
# The disassembly was built with asar 1.81 (1.71 mis-sizes incbin ranges; 1.9x rejects labels in them).
ASAR=${ASAR:-"$TOOLS/../.tools/asar-1.81/build/asar/asar-standalone"}
asar() { "$ASAR" "$@"; }

python3 -I "$TOOLS/extract_assets.py" "$ROM" "$DIS"

cd "$DIS/MPAINT"
DEF=(--define GameID=MPAINT --define ROMID=MPAINT_JU)
OUT=MP_build.sfc
rm -f "$OUT"

asar --fix-checksum=on "${DEF[@]}" --define FileType=0 ../Global/AssembleFile.asm "$OUT"
for f in Engine TitleScreenSampleBank AudienceSampleBank ChantingSampleBank MainSampleBank MusicToolSampleBank FlySwattingSampleBank; do
  [[ -f SPC700/$f.asm ]] || continue
  asar --no-title-check "${DEF[@]}" --define FileType=4 --define PathToFile="SPC700/$f.asm" \
    ../Global/AssembleFile.asm "SPC700/$f.bin"
done
asar "${DEF[@]}" --define FileType=1 ../Global/AssembleFile.asm "$OUT"
asar "${DEF[@]}" --define FileType=2 ../Global/AssembleFile.asm "$OUT"
asar --fix-checksum=off "${DEF[@]}" --define FileType=3 ../Global/AssembleFile.asm "$OUT"
rm -f SPC700/*.bin

if cmp -s "$OUT" "$ROM"; then
  echo "OK: $DIS/MPAINT/$OUT is byte-identical to the ROM"
else
  echo "MISMATCH: $(cmp -l "$OUT" "$ROM" | wc -l) differing bytes" >&2
  exit 1
fi
