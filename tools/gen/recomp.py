#!/usr/bin/env python3
"""Generate C from the Mario Paint ROM's 65816 code (build-time tool).

The output (gen/) is derived from the user's ROM and is never committed. It
plugs into the hybrid runtime (src/runtime/gen_rt.h): every routine operates on
the emulated register file, and anything the generator is unsure about bails to
the interpreter at an exact instruction boundary. Correctness therefore never
depends on the generator being complete; coverage only affects speed.

Inputs: the ROM, plus an execution trace (mp --trace=FILE) giving the M/X flag
states each instruction ran with, subroutine entries and indirect jump targets.

Optionally, the Yoshifanatic1 disassembly (--disasm DIR) supplies the set of
code labels, which lets the generator follow jump tables statically (screens
and tools the trace never reached).

Usage: recomp.py <rom.sfc> <trace.txt> <outdir> [--disasm DIR]
"""
import re
import collections
import os
import zlib
import sys

# ---------------------------------------------------------------------------
# Opcode table: (mnemonic, mode)

MODES = """
00 BRK sig   01 ORA dpix  02 COP sig   03 ORA sr    04 TSB dp    05 ORA dp    06 ASL dp    07 ORA dpil
08 PHP imp   09 ORA immm  0A ASL acc   0B PHD imp   0C TSB abs   0D ORA abs   0E ASL abs   0F ORA abl
10 BPL rel   11 ORA dpiy  12 ORA dpi   13 ORA sriy  14 TRB dp    15 ORA dpx   16 ASL dpx   17 ORA dpily
18 CLC imp   19 ORA absy  1A INC acc   1B TCS imp   1C TRB abs   1D ORA absx  1E ASL absx  1F ORA ablx
20 JSR abs   21 AND dpix  22 JSL abl   23 AND sr    24 BIT dp    25 AND dp    26 ROL dp    27 AND dpil
28 PLP imp   29 AND immm  2A ROL acc   2B PLD imp   2C BIT abs   2D AND abs   2E ROL abs   2F AND abl
30 BMI rel   31 AND dpiy  32 AND dpi   33 AND sriy  34 BIT dpx   35 AND dpx   36 ROL dpx   37 AND dpily
38 SEC imp   39 AND absy  3A DEC acc   3B TSC imp   3C BIT absx  3D AND absx  3E ROL absx  3F AND ablx
40 RTI imp   41 EOR dpix  42 WDM sig   43 EOR sr    44 MVP mv    45 EOR dp    46 LSR dp    47 EOR dpil
48 PHA imp   49 EOR immm  4A LSR acc   4B PHK imp   4C JMP abs   4D EOR abs   4E LSR abs   4F EOR abl
50 BVC rel   51 EOR dpiy  52 EOR dpi   53 EOR sriy  54 MVN mv    55 EOR dpx   56 LSR dpx   57 EOR dpily
58 CLI imp   59 EOR absy  5A PHY imp   5B TCD imp   5C JML abl   5D EOR absx  5E LSR absx  5F EOR ablx
60 RTS imp   61 ADC dpix  62 PER rell  63 ADC sr    64 STZ dp    65 ADC dp    66 ROR dp    67 ADC dpil
68 PLA imp   69 ADC immm  6A ROR acc   6B RTL imp   6C JMP absi  6D ADC abs   6E ROR abs   6F ADC abl
70 BVS rel   71 ADC dpiy  72 ADC dpi   73 ADC sriy  74 STZ dpx   75 ADC dpx   76 ROR dpx   77 ADC dpily
78 SEI imp   79 ADC absy  7A PLY imp   7B TDC imp   7C JMP absix 7D ADC absx  7E ROR absx  7F ADC ablx
80 BRA rel   81 STA dpix  82 BRL rell  83 STA sr    84 STY dp    85 STA dp    86 STX dp    87 STA dpil
88 DEY imp   89 BIT immm  8A TXA imp   8B PHB imp   8C STY abs   8D STA abs   8E STX abs   8F STA abl
90 BCC rel   91 STA dpiy  92 STA dpi   93 STA sriy  94 STY dpx   95 STA dpx   96 STX dpy   97 STA dpily
98 TYA imp   99 STA absy  9A TXS imp   9B TXY imp   9C STZ abs   9D STA absx  9E STZ absx  9F STA ablx
A0 LDY immx  A1 LDA dpix  A2 LDX immx  A3 LDA sr    A4 LDY dp    A5 LDA dp    A6 LDX dp    A7 LDA dpil
A8 TAY imp   A9 LDA immm  AA TAX imp   AB PLB imp   AC LDY abs   AD LDA abs   AE LDX abs   AF LDA abl
B0 BCS rel   B1 LDA dpiy  B2 LDA dpi   B3 LDA sriy  B4 LDY dpx   B5 LDA dpx   B6 LDX dpy   B7 LDA dpily
B8 CLV imp   B9 LDA absy  BA TSX imp   BB TYX imp   BC LDY absx  BD LDA absx  BE LDX absy  BF LDA ablx
C0 CPY immx  C1 CMP dpix  C2 REP imm8  C3 CMP sr    C4 CPY dp    C5 CMP dp    C6 DEC dp    C7 CMP dpil
C8 INY imp   C9 CMP immm  CA DEX imp   CB WAI imp   CC CPY abs   CD CMP abs   CE DEC abs   CF CMP abl
D0 BNE rel   D1 CMP dpiy  D2 CMP dpi   D3 CMP sriy  D4 PEI dp    D5 CMP dpx   D6 DEC dpx   D7 CMP dpily
D8 CLD imp   D9 CMP absy  DA PHX imp   DB STP imp   DC JML absil DD CMP absx  DE DEC absx  DF CMP ablx
E0 CPX immx  E1 SBC dpix  E2 SEP imm8  E3 SBC sr    E4 CPX dp    E5 SBC dp    E6 INC dp    E7 SBC dpil
E8 INX imp   E9 SBC immm  EA NOP imp   EB XBA imp   EC CPX abs   ED SBC abs   EE INC abs   EF SBC abl
F0 BEQ rel   F1 SBC dpiy  F2 SBC dpi   F3 SBC sriy  F4 PEA imm16 F5 SBC dpx   F6 INC dpx   F7 SBC dpily
F8 SED imp   F9 SBC absy  FA PLX imp   FB XCE imp   FC JSR absix FD SBC absx  FE INC absx  FF SBC ablx
"""
OPS = {}
_t = MODES.split()
for _i in range(0, len(_t), 3):
    OPS[int(_t[_i], 16)] = (_t[_i + 1], _t[_i + 2])
assert len(OPS) == 256

MODE_LEN = {
    'imp': 1, 'acc': 1, 'sig': 2, 'imm8': 2, 'imm16': 3, 'dp': 2, 'dpx': 2, 'dpy': 2, 'dpi': 2, 'dpil': 2,
    'dpix': 2, 'dpiy': 2, 'dpily': 2, 'sr': 2, 'sriy': 2, 'abs': 3, 'absx': 3, 'absy': 3, 'abl': 4,
    'ablx': 4, 'rel': 2, 'rell': 3, 'absi': 3, 'absix': 3, 'absil': 3, 'mv': 3,
}

A_OPS = {'ORA', 'AND', 'EOR', 'ADC', 'SBC', 'CMP', 'LDA', 'STA', 'BIT', 'STZ', 'TSB', 'TRB',
         'ASL', 'LSR', 'ROL', 'ROR', 'INC', 'DEC'}
X_OPS = {'LDX', 'LDY', 'STX', 'STY', 'CPX', 'CPY'}
BRANCH = {'BPL': '!c->n', 'BMI': 'c->n', 'BVC': '!c->v', 'BVS': 'c->v', 'BCC': '!c->c', 'BCS': 'c->c',
          'BNE': '!c->z', 'BEQ': 'c->z', 'BRA': None, 'BRL': None}

# Rough master-cycle cost per instruction (SlowROM: 8 per bus cycle, 6 internal).
MODE_CYC = {'imp': 14, 'acc': 14, 'sig': 56, 'imm8': 22, 'imm16': 40, 'dp': 24, 'dpx': 30, 'dpy': 30,
            'dpi': 40, 'dpil': 48, 'dpix': 46, 'dpiy': 46, 'dpily': 48, 'sr': 30, 'sriy': 54, 'abs': 32,
            'absx': 38, 'absy': 38, 'abl': 40, 'ablx': 40, 'rel': 20, 'rell': 30, 'absi': 40,
            'absix': 46, 'absil': 48, 'mv': 56}

T_M0, T_M1, T_X0, T_X1, T_E, T_CALL, T_IND, T_EXEC = 1, 2, 4, 8, 16, 32, 64, 128


def lorom(addr):
    return ((addr & 0x7F0000) >> 1) | (addr & 0x7FFF)


def is_code_addr(addr):
    bank, a = addr >> 16, addr & 0xFFFF
    return (bank & 0x7F) < 0x20 and a >= 0x8000


class Rom:
    def __init__(self, data):
        if len(data) % 0x8000 == 0x200:
            data = data[0x200:]
        self.d = data

    def b(self, addr):
        return self.d[lorom(addr) % len(self.d)]

    def w(self, addr):
        return self.b(addr) | (self.b((addr & 0xFF0000) | ((addr + 1) & 0xFFFF)) << 8)


class Trace:
    def __init__(self, path):
        self.flags = collections.defaultdict(int)
        self.cycles = {}
        self.edges = collections.defaultdict(set)
        if path and os.path.exists(path):
            for line in open(path):
                if line.startswith('#'):
                    continue
                p = line.split()
                if p[0] == 'E':
                    self.edges[int(p[1], 16)].add(int(p[2], 16))
                elif len(p) >= 2:
                    a = int(p[0], 16)
                    self.flags[a] |= int(p[1], 16)
                    if len(p) >= 3 and int(p[2]) > 0:
                        self.cycles[a] = int(p[2])

    def states(self, addr):
        """(m, x) combinations observed at addr in native mode."""
        f = self.flags.get(addr, 0)
        if not f or f & T_E:
            return []
        ms = [m for m, bit in ((0, T_M0), (1, T_M1)) if f & bit]
        xs = [x for x, bit in ((0, T_X0), (1, T_X1)) if f & bit]
        return [(m, x) for m in ms for x in xs]


# ---------------------------------------------------------------------------
# Decoding

class Insn:
    __slots__ = ('addr', 'op', 'mn', 'mode', 'len', 'operand', 'm', 'x')


def decode(rom, addr, m, x):
    i = Insn()
    i.addr, i.m, i.x = addr, m, x
    i.op = rom.b(addr)
    i.mn, i.mode = OPS[i.op]
    mode = i.mode
    if mode == 'immm':
        i.len = 2 if m else 3
    elif mode == 'immx':
        i.len = 2 if x else 3
    else:
        i.len = MODE_LEN[mode]
    bank = addr & 0xFF0000

    def byte(k):
        return rom.b(bank | ((addr + k) & 0xFFFF))
    if i.len == 2:
        i.operand = byte(1)
    elif i.len == 3:
        i.operand = byte(1) | (byte(2) << 8)
    elif i.len == 4:
        i.operand = byte(1) | (byte(2) << 8) | (byte(3) << 16)
    else:
        i.operand = None
    return i


def next_addr(i, k=None):
    return (i.addr & 0xFF0000) | ((i.addr + (i.len if k is None else k)) & 0xFFFF)


def branch_target(i):
    if i.mode == 'rel':
        off = i.operand - 256 if i.operand >= 128 else i.operand
    else:
        off = i.operand - 65536 if i.operand >= 32768 else i.operand
    return (i.addr & 0xFF0000) | ((i.addr + i.len + off) & 0xFFFF)


# ---------------------------------------------------------------------------
# Function discovery

class Func:
    def __init__(self, entry, m, x):
        self.entry, self.m, self.x = entry, m, x
        self.nodes = {}        # (addr, m, x) -> Insn
        self.labels = set()    # (addr, m, x) that need labels
        self.order = []
        self.conts = {}        # (addr, m, x) of a PLP/call -> candidate states after it

    @property
    def name(self):
        return f"g_{self.entry:06X}_{self.m}{self.x}"


def load_code_labels(disasm_dir):
    """CODE_xxxxxx labels from the disassembly (addresses known to be code)."""
    labels = set()
    if not disasm_dir:
        return labels
    path = os.path.join(disasm_dir, 'MPAINT', 'Routine_Macros_MPAINT.asm')
    if not os.path.exists(path):
        return labels
    for line in open(path, errors='replace'):
        m = re.match(r'^CODE_([0-9A-F]{6}):', line)
        if m:
            labels.add(int(m.group(1), 16))
    return labels


class Program:
    def __init__(self, rom, trace, code_labels=None):
        self.rom, self.trace = rom, trace
        self.code_labels = code_labels or set()
        self.entries = set()       # function entry addresses
        self.variants = {}         # (addr, m, x) -> Func
        self.pending = []

    def add_entry(self, addr, m, x):
        if not is_code_addr(addr):
            return
        self.entries.add(addr)
        key = (addr, m, x)
        if key not in self.variants:
            self.variants[key] = None
            self.pending.append(key)

    def seed(self):
        nmi = self.rom.w(0x00FFEA)
        irq = self.rom.w(0x00FFEE)
        for v in (nmi, irq):
            for st in self.trace.states(v) or [(1, 1)]:
                self.add_entry(v, *st)
        for addr, f in self.trace.flags.items():
            if f & (T_CALL | T_IND):
                for st in self.trace.states(addr):
                    self.add_entry(addr, *st)
        # Pass 1 only registers addresses; bodies are decoded in build().

    def jump_table(self, i):
        """Targets of a JMP/JSR (abs,X) table, read statically: consecutive
        words in the code bank that point at known code labels."""
        if i.mode != 'absix' or not self.code_labels:
            return []
        bank = i.addr & 0xFF0000
        out = []
        for k in range(128):
            w = self.rom.w(bank | ((i.operand + 2 * k) & 0xFFFF))
            t = bank | w
            if t not in self.code_labels:
                break
            out.append(t)
        return out

    def post_call_state(self, after, m, x):
        """State assumed after a call returns (guarded at runtime)."""
        st = self.trace.states(after)
        if len(st) == 1:
            return st[0]
        if (m, x) in st or not st:
            return (m, x)
        return st[0]

    def continuation_states(self, after, m, x, guess=None):
        """Candidate M/X states after a PLP or a call: the static guess first,
        then every state the trace saw at the next instruction."""
        cands = []
        for st in ([guess] if guess else []) + [(m, x)] + self.trace.states(after):
            if st not in cands:
                cands.append(st)
        return cands

    def decode_func(self, f):
        # Work items carry a static stack of P values saved by PHP, so a PLP
        # usually restores a known state (PHP at entry / PLP before return).
        work = [(f.entry, f.m, f.x, ())]
        f.labels.add((f.entry, f.m, f.x))
        while work:
            addr, m, x, pstack = work.pop()
            key = (addr, m, x)
            if key in f.nodes:
                continue
            if not is_code_addr(addr):
                f.nodes[key] = None  # bail node
                continue
            i = decode(self.rom, addr, m, x)
            f.nodes[key] = i
            mn = i.mn
            nxt = next_addr(i)

            def go(a, mm=m, xx=x, label=True, ps=pstack):
                k2 = (a, mm, xx)
                if label:
                    f.labels.add(k2)
                work.append((a, mm, xx, ps))
            if mn in BRANCH:
                t = branch_target(i)
                if t in self.entries and t != f.entry:
                    self.add_entry(t, m, x)  # tail call
                else:
                    go(t)
                if BRANCH[mn] is not None:
                    go(nxt, label=False)
            elif mn in ('JMP', 'JML') and i.mode in ('abs', 'abl'):
                t = (i.addr & 0xFF0000) | i.operand if i.mode == 'abs' else i.operand
                # A jump into another bank changes the program bank register:
                # always a tail call, so the callee runs with the right K.
                if (t in self.entries and t != f.entry) or (t >> 16) != (addr >> 16):
                    self.add_entry(t, m, x)
                else:
                    go(t)
            elif mn in ('JMP', 'JML'):
                for t in sorted(self.trace.edges.get(addr, ())):
                    if t in self.entries:
                        self.add_entry(t, m, x)
                    elif is_code_addr(t):
                        go(t)
                for t in self.jump_table(i):
                    self.add_entry(t, m, x)
            elif mn in ('JSR', 'JSL'):
                if i.mode == 'abs':
                    self.add_entry((i.addr & 0xFF0000) | i.operand, m, x)
                elif i.mode == 'abl':
                    self.add_entry(i.operand, m, x)
                else:
                    for t in self.trace.edges.get(addr, ()):
                        self.add_entry(t, m, x)
                    for t in self.jump_table(i):
                        self.add_entry(t, m, x)
                # The callee may return with other M/X: continue in each
                # candidate state (resume entries, label=True).
                cands = self.continuation_states(nxt, m, x)
                f.conts[key] = cands
                for st in cands:
                    go(nxt, *st, label=True)
            elif mn in ('RTS', 'RTL', 'RTI', 'BRK', 'COP', 'STP', 'WDM', 'XCE'):
                pass
            elif mn == 'REP':
                go(nxt, 0 if i.operand & 0x20 else m, 0 if i.operand & 0x10 else x, label=False)
            elif mn == 'SEP':
                go(nxt, 1 if i.operand & 0x20 else m, 1 if i.operand & 0x10 else x, label=False)
            elif mn == 'PHP':
                go(nxt, label=False, ps=pstack + ((m, x),))
            elif mn == 'PLP':
                guess = pstack[-1] if pstack else None
                rest = pstack[:-1] if pstack else ()
                cands = self.continuation_states(nxt, m, x, guess)
                f.conts[key] = cands
                for st in cands:
                    go(nxt, *st, label=True, ps=rest)
            else:
                go(nxt, label=False)

    def build(self):
        self.seed()
        while True:
            # Decode every pending variant; decoding discovers further entries.
            while self.pending:
                key = self.pending.pop()
                if self.variants.get(key) is None:
                    f = Func(*key)
                    self.variants[key] = f
                    self.decode_func(f)
            # Entries found later may sit inside bodies decoded earlier; redo
            # all bodies against the current entry set so such jumps become
            # tail calls consistently. Stop when nothing new appears.
            before = (len(self.entries), len(self.variants))
            for key in list(self.variants):
                f = Func(*key)
                self.variants[key] = f
                self.decode_func(f)
            if not self.pending and (len(self.entries), len(self.variants)) == before:
                break


# ---------------------------------------------------------------------------
# Emission

def hx(v, n=4):
    return f"0x{v:0{n}X}"


class Emitter:
    def __init__(self, prog):
        self.prog = prog

    def func_ref(self, addr, m, x):
        return self.prog.variants.get((addr, m, x))

    def lbl(self, addr, m, x):
        return f"L_{addr:06X}_{m}{x}"

    def ea(self, i):
        """C expression for the effective address and the 16-bit access kind."""
        o, md = i.operand, i.mode
        if md == 'dp':
            return f"EA_DP(c, {hx(o, 2)})", 'D'
        if md == 'dpx':
            return f"EA_DPX(c, {hx(o, 2)})", 'D'
        if md == 'dpy':
            return f"EA_DPY(c, {hx(o, 2)})", 'D'
        if md == 'dpi':
            return f"EA_IDP(c, {hx(o, 2)})", 'L'
        if md == 'dpix':
            return f"EA_IDPX(c, {hx(o, 2)})", 'L'
        if md == 'dpiy':
            return f"EA_IDPY(c, {hx(o, 2)})", 'L'
        if md == 'dpil':
            return f"EA_IDPL(c, {hx(o, 2)})", 'L'
        if md == 'dpily':
            return f"EA_IDPLY(c, {hx(o, 2)})", 'L'
        if md == 'sr':
            return f"EA_SR(c, {hx(o, 2)})", 'D'
        if md == 'sriy':
            return f"EA_ISRY(c, {hx(o, 2)})", 'L'
        if md == 'abs':
            return f"EA_ABS(c, {hx(o)})", 'L'
        if md == 'absx':
            return f"EA_ABSX(c, {hx(o)})", 'L'
        if md == 'absy':
            return f"EA_ABSY(c, {hx(o)})", 'L'
        if md == 'abl':
            return hx(o, 6), 'L'
        if md == 'ablx':
            return f"EA_LONGX(c, {hx(o, 6)})", 'L'
        raise ValueError(md)

    def is_io(self, i):
        """True if the access is known to hit I/O (needs ordered hardware time)."""
        if i.mode in ('abs', 'absx', 'absy', 'abl', 'ablx'):
            a = i.operand & 0xFFFF
            return 0x2100 <= a < 0x2200 or 0x4000 <= a < 0x4400
        return False

    def emit_func(self, f, out):
        nodes = f.nodes
        # Labels: targets of jumps/branches plus nodes not reached by fallthrough.
        order = sorted(k for k in nodes)
        out.append(f"int {f.name}(int resume) {{")
        out.append("  Cpu* const c = g_cpu;")
        # Resume entries: re-enter native code at a label after a bail.
        res = self.resume_labels(f)
        if res:
            out.append("  if(resume) switch(c->pc) {")
            by_pc = collections.defaultdict(list)
            for (a, m, x) in res:
                by_pc[a & 0xFFFF].append((a, m, x))
            for pc, ks in sorted(by_pc.items()):
                conds = " ".join(f"if(c->mf == {m} && c->xf == {x}) goto {self.lbl(a, m, x)};" for (a, m, x) in ks)
                out.append(f"    case {hx(pc)}: {conds} return GEN_NORESUME;")
            out.append("    default: return GEN_NORESUME;")
            out.append("  }")
        else:
            out.append("  if(resume) return GEN_NORESUME;")
        out.append(f"  goto {self.lbl(f.entry, f.m, f.x)};")
        # Emit nodes grouped by state, in address order, with explicit gotos when
        # the fallthrough successor is not the next emitted node.
        seq = sorted(order, key=lambda k: (k[1], k[2], k[0]))
        for idx, key in enumerate(seq):
            i = nodes[key]
            addr, m, x = key
            nxt_key = seq[idx + 1] if idx + 1 < len(seq) else None
            out.append(f" {self.lbl(addr, m, x)}:;")
            if i is None:
                out.append(f"  BAIL(c, {hx(addr >> 16, 2)}, {hx(addr & 0xFFFF)});")
                continue
            body, falls_to = self.emit_insn(f, i)
            out.extend("  " + s for s in body)
            if falls_to is not None and falls_to != nxt_key:
                out.append(f"  goto {self.lbl(*falls_to)};")
        out.append("}")
        out.append("")

    def resume_labels(self, f):
        """Labels usable as resume entries: labelled nodes other than the entry,
        in the function's own bank."""
        out = []
        for k in sorted(f.labels):
            if k == (f.entry, f.m, f.x) or k not in f.nodes or f.nodes[k] is None:
                continue
            if (k[0] >> 16) != (f.entry >> 16):
                continue
            out.append(k)
        return out

    def call(self, f, target, m, x, ret_check_pc, ret_check_k):
        """Code for calling `target` after the return address was pushed."""
        g = self.func_ref(target, m, x)
        lines = []
        if g is not None:
            idx = self.index[(target, m, x)]
            lines.append(f"if((g_genDirect[{idx}]) ? {g.name}(0) : rt_call({hx(target, 6)})) return GEN_BAIL;")
        else:
            lines.append(f"if(rt_call({hx(target, 6)})) return GEN_BAIL;")
        lines.append(f"if(c->pc != {hx(ret_check_pc)} || c->k != {hx(ret_check_k, 2)}) return GEN_BAIL;")
        return lines

    def tail(self, f, target, m, x):
        g = self.func_ref(target, m, x)
        if g is not None:
            idx = self.index[(target, m, x)]
            return [f"c->k = {hx(target >> 16, 2)}; c->pc = {hx(target & 0xFFFF)};",
                    f"return (g_genDirect[{idx}]) ? {g.name}(0) : rt_jump();"]
        return [f"c->k = {hx(target >> 16, 2)}; c->pc = {hx(target & 0xFFFF)};", "return rt_jump();"]

    def dispatch_state(self, f, i, nxt):
        """After a PLP or a call: jump to the continuation for the actual M/X
        state, or bail if no candidate was generated for it."""
        cands = f.conts.get((i.addr, i.m, i.x), [(i.m, i.x)])
        lines = [f"if(c->mf == {m} && c->xf == {x}) goto {self.lbl(nxt, m, x)};" for (m, x) in cands]
        lines.append(f"BAIL(c, {hx(nxt >> 16, 2)}, {hx(nxt & 0xFFFF)});")
        return lines

    def guard(self, addr, m, x):
        bank, pc = addr >> 16, addr & 0xFFFF
        return [f"if(c->mf != {m} || c->xf != {x}) BAIL(c, {hx(bank, 2)}, {hx(pc)});"]

    def emit_insn(self, f, i):
        """Returns (lines, fallthrough_key or None)."""
        c = []
        mn, md, m, x = i.mn, i.mode, i.m, i.x
        nxt = next_addr(i)
        bank, pc = i.addr >> 16, i.addr & 0xFFFF
        fall = (nxt, m, x)
        # Measured average cost when available, else an estimate.
        cyc = self.prog.trace.cycles.get(i.addr)
        if cyc is None:
            cyc = MODE_CYC.get(md, 24) + (8 if (mn in A_OPS and not m) or (mn in X_OPS and not x) else 0)
        c.append(f"/* {i.addr:06X} {mn} {md} */ CYC({cyc});")
        w8 = (mn in X_OPS and x) or (mn not in X_OPS and m)

        def bail_here():
            return [f"BAIL(c, {hx(bank, 2)}, {hx(pc)});"]

        if mn in BRANCH:
            t = branch_target(i)
            cond = BRANCH[mn]
            backward = t <= i.addr
            if t in self.prog.entries and t != f.entry:
                act = self.tail(f, t, m, x)
            else:
                act = []
                if backward:
                    act.append(f"c->pc = {hx(t & 0xFFFF)}; if(rt_sync()) return GEN_BAIL;")
                act.append(f"goto {self.lbl(t, m, x)};")
            if cond is None:
                return c + act, None
            c.append(f"if({cond}) {{ " + " ".join(act) + " }")
            return c, fall

        if md in ('immm', 'immx'):
            src = hx(i.operand, 2 if (w8) else 4)
            rd8, rd16 = src, src
            ea = None
        elif md in ('acc', 'imp', 'sig', 'imm8', 'imm16', 'rell', 'mv', 'rel', 'absi', 'absix', 'absil'):
            ea = None
        else:
            ea, kind = self.ea(i)
            rd8 = "R8(ea)"
            rd16 = f"R16{kind}(ea)"

        def mem_prologue():
            pre = []
            if self.is_io(i):
                pre.append(f"c->pc = {hx(pc)};")
                # Open bus: the last byte the CPU fetched is the operand's top
                # byte; I/O reads return it in their undriven bits.
                last = (i.operand >> 16) & 0xFF if md in ('abl', 'ablx') else (i.operand >> 8) & 0xFF
                pre.append(f"g_snes->openBus = {hx(last, 2)};")
            return pre + [f"uint32_t ea = {ea};"]

        def wr(val, wide):
            return f"W16{kind}(ea, {val});" if wide else f"W8(ea, {val});"

        # ---- loads / stores / ALU
        if mn in ('LDA', 'LDX', 'LDY'):
            reg = {'LDA': 'a', 'LDX': 'x', 'LDY': 'y'}[mn]
            body = [] if ea is None else mem_prologue()
            if w8:
                body.append(f"uint8_t v = {rd8 if ea else src};")
                body.append("SETA8(c, v);" if reg == 'a' else f"c->{reg} = v;")
                body.append("NZ8(c, v);")
            else:
                body.append(f"uint16_t v = {rd16 if ea else src};")
                body.append(f"c->{reg} = v; NZ16(c, v);")
            return c + ["{ " + " ".join(body) + " }"], fall
        if mn in ('STA', 'STX', 'STY', 'STZ'):
            val = {'STA': 'c->a', 'STX': 'c->x', 'STY': 'c->y', 'STZ': '0'}[mn]
            body = mem_prologue()
            body.append(wr(val, False) if w8 else wr(val, True))
            return c + ["{ " + " ".join(body) + " }"], fall
        if mn in ('ADC', 'SBC', 'AND', 'ORA', 'EOR', 'CMP', 'BIT', 'CPX', 'CPY'):
            body = [] if ea is None else mem_prologue()
            v = (rd8 if ea else src) if w8 else (rd16 if ea else src)
            body.append(f"{'uint8_t' if w8 else 'uint16_t'} v = {v};")
            if mn in ('ADC', 'SBC'):
                body.append(f"{mn}{'8' if w8 else '16'}(c, v);")
            elif mn in ('AND', 'ORA', 'EOR'):
                opch = {'AND': '&', 'ORA': '|', 'EOR': '^'}[mn]
                if w8:
                    body.append(f"uint8_t r = (c->a & 0xff) {opch} v; SETA8(c, r); NZ8(c, r);")
                else:
                    body.append(f"c->a = c->a {opch} v; NZ16(c, c->a);")
            elif mn == 'CMP':
                body.append(f"CMP8(c, c->a & 0xff, v);" if w8 else "CMP16(c, c->a, v);")
            elif mn in ('CPX', 'CPY'):
                r = 'x' if mn == 'CPX' else 'y'
                body.append(f"CMP8(c, c->{r} & 0xff, v);" if w8 else f"CMP16(c, c->{r}, v);")
            elif mn == 'BIT':
                if md == 'immm':
                    body.append("c->z = ((c->a & v) & " + ("0xff" if w8 else "0xffff") + ") == 0;")
                else:
                    body.append(f"BIT{'8' if w8 else '16'}(c, v);")
            return c + ["{ " + " ".join(body) + " }"], fall
        if mn in ('ASL', 'LSR', 'ROL', 'ROR', 'INC', 'DEC', 'TSB', 'TRB'):
            sfx = '8' if w8 else '16'
            if md == 'acc':
                if w8:
                    return c + [f"SETA8(c, {mn}8(c, c->a & 0xff));"], fall
                return c + [f"c->a = {mn}16(c, c->a);"], fall
            body = mem_prologue()
            body.append(f"{'uint8_t' if w8 else 'uint16_t'} v = {rd8 if w8 else rd16};")
            body.append(f"v = {mn}{sfx}(c, v);")
            body.append(wr('v', not w8))
            return c + ["{ " + " ".join(body) + " }"], fall

        # ---- index increments / transfers
        if mn in ('INX', 'INY', 'DEX', 'DEY'):
            r = 'x' if mn[2] == 'X' else 'y'
            op = '+' if mn[0] == 'I' else '-'
            if x:
                return c + [f"c->{r} = (c->{r} {op} 1) & 0xff; NZ8(c, c->{r});"], fall
            return c + [f"c->{r} = (c->{r} {op} 1) & 0xffff; NZ16(c, c->{r});"], fall
        if mn in ('TAX', 'TAY', 'TXY', 'TYX', 'TSX'):
            src_r = {'TAX': 'a', 'TAY': 'a', 'TXY': 'x', 'TYX': 'y', 'TSX': 'sp'}[mn]
            dst = {'TAX': 'x', 'TAY': 'y', 'TXY': 'y', 'TYX': 'x', 'TSX': 'x'}[mn]
            if x:
                return c + [f"c->{dst} = c->{src_r} & 0xff; NZ8(c, c->{dst});"], fall
            return c + [f"c->{dst} = c->{src_r}; NZ16(c, c->{dst});"], fall
        if mn in ('TXA', 'TYA'):
            s = 'x' if mn == 'TXA' else 'y'
            if m:
                return c + [f"SETA8(c, c->{s} & 0xff); NZ8(c, c->{s} & 0xff);"], fall
            return c + [f"c->a = c->{s}; NZ16(c, c->a);"], fall
        if mn == 'TXS':
            return c + ["c->sp = c->x;"], fall
        if mn == 'TCS':
            return c + ["c->sp = c->a;"], fall
        if mn == 'TSC':
            return c + ["c->a = c->sp; NZ16(c, c->a);"], fall
        if mn == 'TCD':
            return c + ["c->dp = c->a; NZ16(c, c->dp);"], fall
        if mn == 'TDC':
            return c + ["c->a = c->dp; NZ16(c, c->a);"], fall
        if mn == 'XBA':
            return c + ["c->a = (c->a >> 8) | (c->a << 8); NZ8(c, c->a & 0xff);"], fall

        # ---- flags
        simple = {'CLC': 'c->c = 0;', 'SEC': 'c->c = 1;', 'CLI': 'c->i = 0;', 'SEI': 'c->i = 1;',
                  'CLD': 'c->d = 0;', 'SED': 'c->d = 1;', 'CLV': 'c->v = 0;', 'NOP': ''}
        if mn in simple:
            return c + [simple[mn]] if simple[mn] else c, fall
        if mn == 'REP':
            nm = 0 if i.operand & 0x20 else m
            nx = 0 if i.operand & 0x10 else x
            return c + [f"SETP(c, GETP(c) & ~{hx(i.operand, 2)});"], (nxt, nm, nx)
        if mn == 'SEP':
            nm = 1 if i.operand & 0x20 else m
            nx = 1 if i.operand & 0x10 else x
            return c + [f"SETP(c, GETP(c) | {hx(i.operand, 2)});"], (nxt, nm, nx)

        # ---- stack
        if mn == 'PHA':
            return c + ["PUSH8(c, c->a & 0xff);" if m else "PUSH16(c, c->a);"], fall
        if mn in ('PHX', 'PHY'):
            r = mn[2].lower()
            return c + [f"PUSH8(c, c->{r} & 0xff);" if x else f"PUSH16(c, c->{r});"], fall
        if mn == 'PLA':
            return c + ["{ uint8_t v = PULL8(c); SETA8(c, v); NZ8(c, v); }" if m
                        else "c->a = PULL16(c); NZ16(c, c->a);"], fall
        if mn in ('PLX', 'PLY'):
            r = mn[2].lower()
            return c + [f"c->{r} = PULL8(c); NZ8(c, c->{r});" if x
                        else f"c->{r} = PULL16(c); NZ16(c, c->{r});"], fall
        if mn == 'PHB':
            return c + ["PUSH8(c, c->db);"], fall
        if mn == 'PHK':
            return c + ["PUSH8(c, c->k);"], fall
        if mn == 'PHD':
            return c + ["PUSH16(c, c->dp);"], fall
        if mn == 'PHP':
            return c + ["PUSH8(c, GETP(c));"], fall
        if mn == 'PLB':
            return c + ["c->db = PULL8(c); NZ8(c, c->db);"], fall
        if mn == 'PLD':
            return c + ["c->dp = PULL16(c); NZ16(c, c->dp);"], fall
        if mn == 'PLP':
            return c + ["SETP(c, PULL8(c));"] + self.dispatch_state(f, i, nxt), None
        if mn == 'PEA':
            return c + [f"PUSH16(c, {hx(i.operand)});"], fall
        if mn == 'PEI':
            return c + [f"PUSH16(c, R16D(EA_DP(c, {hx(i.operand, 2)})));"], fall
        if mn == 'PER':
            off = i.operand - 65536 if i.operand >= 32768 else i.operand
            return c + [f"PUSH16(c, {hx((i.addr + i.len + off) & 0xFFFF)});"], fall

        # ---- control flow
        if mn in ('JMP', 'JML') and md in ('abs', 'abl'):
            t = (i.addr & 0xFF0000) | i.operand if md == 'abs' else i.operand
            if (t in self.prog.entries and t != f.entry) or (t >> 16) != (i.addr >> 16):
                return c + self.tail(f, t, m, x), None
            back = t <= i.addr
            pre = [f"c->pc = {hx(t & 0xFFFF)}; if(rt_sync()) return GEN_BAIL;"] if back else []
            return c + pre + [f"goto {self.lbl(t, m, x)};"], None
        if mn in ('JMP', 'JML'):
            if md == 'absi':
                tgt = f"c->pc = R16D({hx(i.operand)});"
            elif md == 'absix':
                tgt = (f"c->pc = R8(((uint32_t) c->k << 16) | ((uint16_t) ({hx(i.operand)} + c->x))) | "
                       f"(R8(((uint32_t) c->k << 16) | ((uint16_t) ({hx(i.operand)} + c->x + 1))) << 8);")
            else:  # absil
                tgt = (f"{{ uint16_t p = R16D({hx(i.operand)}); c->k = R8(({hx(i.operand)} + 2) & 0xffff); "
                       f"c->pc = p; }}")
            lines = c + [tgt]
            # Known intra-function targets become direct gotos.
            cases = []
            for t in sorted(self.prog.trace.edges.get(i.addr, ())):
                if (t, m, x) in f.nodes and not (t in self.prog.entries and t != f.entry):
                    cases.append(f"if(c->k == {hx(t >> 16, 2)} && c->pc == {hx(t & 0xFFFF)}) "
                                 f"{{ if(rt_sync()) return GEN_BAIL; goto {self.lbl(t, m, x)}; }}")
            lines += cases + ["return rt_jump();"]
            return lines, None
        if mn in ('JSR', 'JSL'):
            ret_pc = nxt & 0xFFFF
            lines = c + [f"c->pc = {hx(pc)}; if(rt_sync()) return GEN_BAIL;"]
            if mn == 'JSL':
                t = i.operand
                lines.append(f"PUSH8(c, c->k); PUSH16(c, {hx((pc + 3) & 0xFFFF)}); c->k = {hx(t >> 16, 2)};")
                lines += self.call(f, t, m, x, ret_pc, bank)
            elif md == 'abs':
                t = (i.addr & 0xFF0000) | i.operand
                lines.append(f"PUSH16(c, {hx((pc + 2) & 0xFFFF)});")
                lines += self.call(f, t, m, x, ret_pc, bank)
            else:  # JSR (abs,X)
                lines.append(f"PUSH16(c, {hx((pc + 2) & 0xFFFF)});")
                lines.append(f"{{ uint16_t t = R8(((uint32_t) c->k << 16) | ((uint16_t) ({hx(i.operand)} + c->x))) | "
                             f"(R8(((uint32_t) c->k << 16) | ((uint16_t) ({hx(i.operand)} + c->x + 1))) << 8);")
                lines.append(f"  if(rt_call(((uint32_t) c->k << 16) | t)) return GEN_BAIL; }}")
                lines.append(f"if(c->pc != {hx(ret_pc)} || c->k != {hx(bank, 2)}) return GEN_BAIL;")
            return lines + self.dispatch_state(f, i, nxt), None
        if mn == 'RTS':
            return c + ["return DO_RTS(c);"], None
        if mn == 'RTL':
            return c + ["return DO_RTL(c);"], None
        if mn == 'RTI':
            return c + ["return DO_RTI(c);"], None
        if mn in ('MVN', 'MVP'):
            dst, srcb = i.operand & 0xFF, i.operand >> 8
            step = '+' if mn == 'MVN' else '-'
            mask = "if(c->xf) { c->x &= 0xff; c->y &= 0xff; }"
            return c + [
                f"c->db = {hx(dst, 2)};",
                f"for(;;) {{ W8(({hx(dst, 2)} << 16) | c->y, R8(({hx(srcb, 2)} << 16) | c->x)); "
                f"c->a--; c->x {step}= 1; c->y {step}= 1; {mask} CYC(56); "
                f"if(c->a == 0xffff) break; c->pc = {hx(pc)}; if(rt_sync()) return GEN_BAIL; }}",
            ], fall
        if mn == 'WAI':
            return c + [f"c->pc = {hx(nxt & 0xFFFF)}; if(rt_wai()) return GEN_BAIL;"], fall
        # BRK, COP, STP, WDM, XCE: leave to the interpreter.
        return bail_here(), None


def main():
    args = sys.argv[1:]
    disasm = None
    if '--disasm' in args:
        k = args.index('--disasm')
        disasm = args[k + 1]
        del args[k:k + 2]
    if len(args) != 3:
        print(__doc__)
        return 2
    rom_bytes = open(args[0], 'rb').read()
    rom = Rom(rom_bytes)
    trace = Trace(args[1])
    outdir = args[2]
    os.makedirs(outdir, exist_ok=True)
    labels = load_code_labels(disasm)
    prog = Program(rom, trace, labels)
    prog.build()
    funcs = [f for f in prog.variants.values() if f is not None and f.nodes]
    funcs.sort(key=lambda f: (f.entry, f.m, f.x))
    em = Emitter(prog)
    em.index = {(f.entry, f.m, f.x): n for n, f in enumerate(funcs)}
    # Drop variants that are referenced but empty (keep table consistent).
    prog.variants = {(f.entry, f.m, f.x): f for f in funcs}

    by_bank = collections.defaultdict(list)
    for f in funcs:
        by_bank[f.entry >> 16].append(f)
    header = ['// Generated from the user\'s ROM by tools/gen/recomp.py. Do not edit or commit.',
              '#include "gen_rt.h"', '#pragma GCC diagnostic ignored "-Wunused-label"',
              '#pragma GCC diagnostic ignored "-Wunused-variable"', '']
    protos = [f"int {f.name}(int resume);" for f in funcs]
    total_insns = 0
    for bank, fs in sorted(by_bank.items()):
        out = header + protos + ['']
        for f in fs:
            em.emit_func(f, out)
            total_insns += sum(1 for v in f.nodes.values() if v is not None)
        with open(os.path.join(outdir, f"gen_bank{bank:02X}.c"), 'w') as fh:
            fh.write('\n'.join(out) + '\n')
    tab = header + protos + ['', 'const GenFunc g_genFuncs[] = {']
    for f in funcs:
        tab.append(f"  {{ {hx(f.entry, 6)}, {f.m}, {f.x}, {f.name} }},")
    tab += ['};', f'const int g_numGenFuncs = {len(funcs)};', '']
    tab += ['const GenFunc g_genResume[] = {']
    nres = 0
    for f in funcs:
        for (a, m, x) in em.resume_labels(f):
            tab.append(f"  {{ {hx(a, 6)}, {m}, {x}, {f.name} }},")
            nres += 1
    if nres == 0:
        tab.append("  { 0, 0, 0, 0 },")
    tab += ['};', f'const int g_numGenResume = {nres};', '']
    # the ROM this code was generated from: the frontends refuse another one
    tab += [f'const uint32_t g_genRomCrc = 0x{zlib.crc32(rom_bytes) & 0xffffffff:08X};', '']
    with open(os.path.join(outdir, "gen_table.c"), 'w') as fh:
        fh.write('\n'.join(tab) + '\n')
    uniq = len({k[0] for f in funcs for k in f.nodes})
    print(f"recomp: {len(funcs)} function variants, {total_insns} instruction copies, "
          f"{uniq} distinct addresses -> {outdir}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
