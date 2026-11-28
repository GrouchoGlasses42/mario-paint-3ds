#!/usr/bin/env bash
# One-step build of the 3DS port from YOUR ROM dump:
#
#   tools/build_cia.sh "Mario Paint (Japan, USA).sfc"
#
# Produces mariopaint.cia (install with FBI) and mariopaint.3dsx (Homebrew
# Launcher). Both contain code and art made from your ROM: keep them for
# yourself, do not share them.
#
# Needs: git, cmake, python3, a C/C++ compiler, make, and devkitPro with the
# 3ds-dev package (https://devkitpro.org/wiki/Getting_Started). On Windows, run
# it in devkitPro's MSYS2 (makerom and bannertool are downloaded). SDL2 is not
# needed. Optional: res/3ds/local/logo.png replaces res/3ds/logo.png for the home-menu banner (see
# README), and ICON=NAME for the icon (undodog, heart, star, mushroom, flower,
# gameboy, dog, cat, plane, car, paintball, glove).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export DEVKITARM=${DEVKITARM:-$DEVKITPRO/devkitARM}
JOBS=$( (sysctl -n hw.ncpu || nproc || echo 4) 2>/dev/null | head -1)
# Windows (devkitPro's MSYS2): makerom and bannertool come as official
# prebuilt .exe files (their source builds need a MinGW cross compiler)
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) WINDOWS=1 ;; *) WINDOWS=0 ;; esac

step() { printf '\n== %s\n' "$*"; }
fail() { printf '\nERROR: %s\n' "$*" >&2; exit 1; }
LOG="$ROOT/scratch/build_cia.log"
mkdir -p "$ROOT/scratch"
: > "$LOG"
# run a build step quietly; on failure show the end of its output
quiet() { "$@" >>"$LOG" 2>&1 || { tail -30 "$LOG" >&2; fail "failed: $* (full log: $LOG)"; }; }

[[ $# -eq 1 ]] || fail "usage: tools/build_cia.sh <your Mario Paint ROM (.sfc/.smc)>"
ROM_IN=$1
[[ -f "$ROM_IN" ]] || fail "ROM not found: $ROM_IN"

step "Checking tools"
for t in git cmake python3 make; do command -v $t >/dev/null || fail "$t is not installed"; done
command -v cc >/dev/null || command -v gcc >/dev/null || command -v clang >/dev/null || fail "no C compiler (install Xcode command line tools / build-essential)"
if [[ $WINDOWS == 0 ]]; then
  command -v c++ >/dev/null || command -v g++ >/dev/null || command -v clang++ >/dev/null || fail "no C++ compiler (needed for makerom/bannertool)"
fi
[[ -x "$DEVKITARM/bin/arm-none-eabi-gcc" ]] || fail "devkitARM not found in $DEVKITARM (install devkitPro with the 3ds-dev package)"
[[ -f "$DEVKITPRO/libctru/include/3ds.h" ]] || fail "libctru not found (install the 3ds-dev package: dkp-pacman -S 3ds-dev)"
[[ -x "$DEVKITPRO/tools/bin/smdhtool" ]] || fail "devkitPro tools not found (install the 3ds-dev package)"
echo "ok"

step "Checking the ROM"
ROM="$ROOT/scratch/rom.sfc"
python3 -I - "$ROM_IN" "$ROM" <<'EOF'
import sys, zlib
data = open(sys.argv[1], 'rb').read()
if len(data) % 0x8000 == 512:
    data = data[512:]  # copier header
crc = zlib.crc32(data) & 0xffffffff
if crc != 0x38C9626C:
    sys.exit(f"this is not the expected dump: Mario Paint (Japan, USA), headerless CRC32 38C9626C (yours: {crc:08X})")
open(sys.argv[2], 'wb').write(data)
print("Mario Paint (Japan, USA), CRC32 38C9626C")
EOF

step "Building the desktop tool (used to generate the native code)"
quiet cmake -S "$ROOT" -B "$ROOT/build" -DCMAKE_BUILD_TYPE=Release
quiet cmake --build "$ROOT/build" -j "$JOBS"
echo "ok"

step "Reference disassembly (better native coverage; optional)"
if [[ ! -d "$ROOT/refs/mp-disasm" ]]; then
  git clone --depth 1 -q https://github.com/Yoshifanatic1/Mario-Paint-Disassembly "$ROOT/refs/mp-disasm" \
    && echo "ok" || echo "not available, continuing without it"
else
  echo "already present"
fi

step "Generating native code from your ROM (about a minute)"
"$ROOT/tools/gen/gen.sh" "$ROM" | tail -2

step "Home-menu art from your ROM"
python3 -I "$ROOT/tools/make_rom_assets.py" --icon "${ICON:-undodog}" "$ROM"

step "makerom and bannertool"
# fetch_exe URL SHA256 MEMBER DEST: download a release zip, check it, extract one file
fetch_exe() {
  [[ -x "$4" ]] && return 0
  mkdir -p "$(dirname "$4")"
  python3 -I - "$@" <<'EOF' >>"$LOG" 2>&1 || { tail -5 "$LOG" >&2; fail "could not download $(basename "$4") from $1"; }
import hashlib, io, os, sys, urllib.request, zipfile
url, sha, member, dest = sys.argv[1:5]
data = urllib.request.urlopen(url, timeout=60).read()
if hashlib.sha256(data).hexdigest() != sha:
    sys.exit(f"checksum mismatch for {url}")
with zipfile.ZipFile(io.BytesIO(data)) as z, open(dest, "wb") as f:
    f.write(z.read(member))
os.chmod(dest, 0o755)
print("downloaded", dest)
EOF
}
MAKEROM=$(command -v makerom || true)
BANNERTOOL=$(command -v bannertool || true)
if [[ $WINDOWS == 1 ]]; then
  [[ -n "$MAKEROM" ]] || { MAKEROM="$ROOT/.tools/win/makerom.exe"
    fetch_exe https://github.com/3DSGuy/Project_CTR/releases/download/makerom-v0.19.0/makerom-v0.19.0-win_x86_64.zip \
      88df4455e60556374e202d507f54ee03fac7493ec9554ab853157524b6d69db0 makerom.exe "$MAKEROM"; }
  [[ -n "$BANNERTOOL" ]] || { BANNERTOOL="$ROOT/.tools/win/bannertool.exe"
    fetch_exe https://github.com/carstene1ns/3ds-bannertool/releases/download/1.2.3/bannertool-1.2.3-windows.zip \
      d0f277bd875e2ad411844378155d27afe124780fcccbd81d9a594e886e2dd3c4 bannertool-1.2.3-windows/bannertool.exe "$BANNERTOOL"; }
fi
if [[ -z "$MAKEROM" ]]; then
  MAKEROM="$ROOT/.tools/Project_CTR/makerom/bin/makerom"
  if [[ ! -x "$MAKEROM" ]]; then
    [[ -d "$ROOT/.tools/Project_CTR" ]] || git clone --depth 1 -q https://github.com/3DSGuy/Project_CTR "$ROOT/.tools/Project_CTR"
    quiet make -C "$ROOT/.tools/Project_CTR/makerom" deps -j "$JOBS"
    quiet make -C "$ROOT/.tools/Project_CTR/makerom" -j "$JOBS"
  fi
fi
if [[ -z "$BANNERTOOL" ]]; then
  BANNERTOOL="$ROOT/.tools/3ds-bannertool/build/bannertool"
  if [[ ! -x "$BANNERTOOL" ]]; then
    [[ -d "$ROOT/.tools/3ds-bannertool" ]] || git clone --depth 1 -q https://github.com/carstene1ns/3ds-bannertool "$ROOT/.tools/3ds-bannertool"
    # clang rejects one line of it (an initialised variable-length array)
    sed -i.orig 's/u8 pad\[padLength\] = {0};/u8 pad[4] = {0};/' "$ROOT/.tools/3ds-bannertool/source/3ds/lz11.cpp"
    quiet cmake -S "$ROOT/.tools/3ds-bannertool" -B "$ROOT/.tools/3ds-bannertool/build" -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    quiet cmake --build "$ROOT/.tools/3ds-bannertool/build" -j "$JOBS"
  fi
fi
[[ -x "$MAKEROM" && -x "$BANNERTOOL" ]] || fail "could not get makerom/bannertool"
echo "ok"

step "Building the 3DS port"
rm -rf "$ROOT"/build3ds/*.smdh "$ROOT"/build3ds/*.bnr "$ROOT"/build3ds/*.icn "$ROOT"/build3ds/romfs \
  "$ROOT/mariopaint.3dsx" "$ROOT/mariopaint.cia"
# the ROM is packed into the app (RomFS)
make -C "$ROOT" -f Makefile.3ds -j "$JOBS" ROM="$ROM" | tail -1
make -C "$ROOT" -f Makefile.3ds cia ROM="$ROM" MAKEROM="$MAKEROM" BANNERTOOL="$BANNERTOOL" | tail -1

cat <<EOF

Done:
  $ROOT/mariopaint.cia    install with FBI
  $ROOT/mariopaint.3dsx   or run from the Homebrew Launcher

Your ROM is inside both files. For sound, the SD card needs
sdmc:/3ds/dspfirm.cdc: dump it once with Luma3DS (hold L + Down + SELECT,
Miscellaneous options, Dump DSP firmware).
These files contain your ROM and code made from it: do not share them.
EOF
