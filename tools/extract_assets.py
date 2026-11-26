#!/usr/bin/env python3
"""Extract ROM assets into the Mario Paint disassembly tree.

Cross-platform replacement for MPAINT/AsarScripts/ExtractAssets.bat. It reads
the asset table in AssetPointersAndFiles.asm, which lists each asset as
(rom_start, rom_end, filename), and copies those byte ranges out of a headerless
Japan/USA ROM.

Usage: extract_assets.py <rom.sfc> <path/to/mp-disasm>
"""
import re
import sys
from pathlib import Path

# Pointer-table section -> destination directory (relative to MPAINT/).
SECTIONS = {
    "GFXPointersStart": "Graphics",
    "MusicToolDataPointersStart": "UnsortedData",
    "UnknownDataPointersStart": "GarbageData",
    "MusicPointersStart": "SPC700/Music",
    "AudienceBRRPointersStart": "SPC700/Samples/Audience",
    "ChantingBRRPointersStart": "SPC700/Samples/Chanting",
    "FlySwattingBRRPointersStart": "SPC700/Samples/FlySwatting",
    "MainBRRPointersStart": "SPC700/Samples/Main",
    "MusicToolBRRPointersStart": "SPC700/Samples/MusicTool",
    "TitleScreenBRRPointersStart": "SPC700/Samples/TitleScreen",
}

ENTRY = re.compile(r"^\s*dl\s+\$([0-9A-Fa-f]{6}),\s*\$([0-9A-Fa-f]{6}),\s*(\w+),")
LABEL = re.compile(r"^(\w+):")
NAME = re.compile(r'^\s*db\s+"([^"]+)"')


def lorom_to_pc(addr: int) -> int:
    return ((addr & 0x7F0000) >> 1) | (addr & 0x7FFF)


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    rom = Path(sys.argv[1]).read_bytes()
    if len(rom) % 0x8000 == 0x200:
        rom = rom[0x200:]  # strip copier header
    mpaint = Path(sys.argv[2]) / "MPAINT"
    lines = (mpaint / "AsarScripts" / "AssetPointersAndFiles.asm").read_text().splitlines()

    # Pass 1: label -> filename from `Label:\n db "file"` pairs.
    names = {}
    for prev, cur in zip(lines, lines[1:]):
        lm, nm = LABEL.match(prev), NAME.match(cur)
        if lm and nm:
            names[lm.group(1)] = nm.group(1)

    # Pass 2: walk the pointer tables.
    section, count = None, 0
    for line in lines:
        lm = LABEL.match(line)
        if lm:
            section = lm.group(1) if lm.group(1) in SECTIONS else None
            continue
        em = ENTRY.match(line)
        if not (section and em):
            continue
        start, end, label = int(em.group(1), 16), int(em.group(2), 16), em.group(3)
        # End is exclusive; LoROM banks are contiguous in file order, so a
        # PC-offset delta handles bank crossings.
        pc_start = lorom_to_pc(start)
        size = lorom_to_pc(end) - pc_start
        data = rom[pc_start:pc_start + size]
        if len(data) != size:
            print(f"error: {label} out of range", file=sys.stderr)
            return 1
        out = mpaint / SECTIONS[section] / names[label]
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(data)
        count += 1
    print(f"extracted {count} files")
    return 0


if __name__ == "__main__":
    sys.exit(main())
