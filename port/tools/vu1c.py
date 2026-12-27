"""Compile the game's VU1 effect programs (dust, spray, rain, trails, heat haze; overlay A) and what of the
scene's (overlay B) mesh items do not replace to C, one function each.

    python port/tools/vu1c.py build/wasm/vu1c/vu1c.inc

The Vita version (finding 299) ran them through the translated blocks (vu1_aot.py), which keep the VU's pipeline at
run time: a rain drop cost thousands of cycles. As vu0_aot.py does for VU0, this runs the interpreter's timing model
(vu0_interp.c run()) here, at build time, and writes C with only the arithmetic. These programs have loops, so the
walk is over states, not paths: a state is the pc and everything of the pipeline that is still pending (when each VF
field is ready, Q, P, the flags in flight, which FMAC or CLIP the flag reads see now), all relative to the cycle. A state
met before is a goto to its label. Q's division flags are made for the programs that read them; the sticky status bits
have no reader (Reject otherwise) and are not made; MAC and status are not left for the next program, which reads only its own.

The output holds game-derived code and stays under build/. DHD_VU1C_CHECK=1 (port/vita/vu1c.h) runs the interpreter
beside it in the game and compares registers, memory and kicks."""
from pathlib import Path
import os
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from vu1_aot import program  # noqa: E402
from vu0_aot import Reject, decode_upper, sext, KIND_NAME, MADD, MSUB, MAX, MINI, ADD, SUB, MUL  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
# (package, name, entry, VI13): VI13 is given where the entry jumps to it, the batch loop the setup chose
# 0x011 is left out: in one race a few of its batches differed from the interpreter's (one word of memory), not explained yet.
LOOPS = (0x2C9, 0x100, 0x0E0, 0x2FE, 0x20C, 0x260, 0x288, 0x616, 0x154, 0x186, 0x5BD, 0x51C, 0x586, 0x564, 0x4E9)
ENTRIES = [(0x265C00, 'A', e, None) for e in (0, 0x50, 0x2D0, 0x850, 0xE10, 0x1010, 0x1240, 0x1460, 0x17C8, 0x1F50, 0x22C8, 0x26D8, 0x29C0, 0x2CE8, 0x2E48, 0x30F8)]
ENTRIES += [(0x269C50, 'B', e, None) for e in (0x0, 0x8, 0x10, 0x20, 0x30, 0x40, 0x50, 0x78, 0x6F0, 0x7F0, 0x12F0, 0x17E0, 0x28D0,
                                                0xA90, 0xC20, 0x1050, 0x1430, 0x1638, 0x2738, 0x2B10, 0x2C20)]
ENTRIES += [(0x269C50, 'B', e, v) for e in (0x1040, 0x1CB0) for v in LOOPS]
STATES = 6000   # more: rejected


def decode(hi):
    op, sub = hi & 63, ((hi >> 6 & 31) << 2) | (hi & 3)
    d, ft, fs, fd = hi >> 21 & 15, hi >> 16 & 31, hi >> 11 & 31, hi >> 6 & 31
    if op >= 0x3C and sub == 0x1F:
        return dict(kind='CLIP', fs=fs, ft=ft, d=0, flags=False)
    if op >= 0x3C and sub == 0x2E:
        return dict(kind='OPMULA', fs=fs, ft=ft, d=d & 14, reg='acc', flags=True)
    if op == 0x2E:
        return dict(kind='OPMSUB', fs=fs, ft=ft, d=d & 14, reg=fd, flags=True)
    return decode_upper(hi)


class State:
    """What of the pipeline depends on how the pc was reached. Times are cycles from now."""
    def __init__(self, pc):
        self.pc, self.branch, self.ending = pc, -1, False
        self.ready = {}        # (register, field) -> cycles left
        self.q = self.p = 0    # cycles left of a division, an EFU operation; 0: none
        self.divided = False   # a division of this program has landed: its flags can be read
        self.flags = ()        # (cycles left, 'mac' or 'clip', writer's pc)
        self.mac = self.clip = None   # the writer a flag read sees
        self.link = {}         # VI registers that hold a known address (Compiler.jumpers)
        self.kept = {}         # (address, field) of data memory -> the known address a subroutine has put there
        self.last_vi = 0       # the VI register the pair before wrote (a branch still sees its old value)
        self.clean = frozenset()      # VF registers with no exponent 255 in them: no clamp (an FMAC's result can overflow)

    def key(self):
        return (self.pc, self.branch, self.ending, tuple(sorted(self.ready.items())), self.q, self.p, self.divided, self.flags, self.mac, self.clip,
                tuple(sorted(self.link.items())), tuple(sorted(self.kept.items())), self.last_vi, self.clean)

    def copy(self):
        s = State(self.pc)
        s.__dict__.update(self.__dict__)
        s.ready, s.link, s.kept = dict(self.ready), dict(self.link), dict(self.kept)
        return s


class Compiler:
    def __init__(self, pairs, needed=()):
        self.pairs, self.needed = pairs, needed   # the flag writers some read sees (the first walk finds them)
        self.found = set()
        self.vf, self.reached = set(), set()
        self.jumpers = {lo >> 11 & 15 for lo, hi in pairs.values() if not hi >> 31 and lo >> 25 in (0x24, 0x25)}

    def reg(self, r):
        if r == 0:
            return 'VU1C_VF0'
        self.vf.add(r)
        return 'f%d' % r

    def arg(self, s, r, name=None):
        """An FMAC operand."""
        if r == 0 or r in s.clean:
            return name or self.reg(r)
        return 'VU1C_ARG(%s)' % (name or self.reg(r))

    def pass_time(self, s, n, out):
        """n cycles go by: what lands is seen."""
        if n <= 0:
            return
        s.ready = {k: v - n for k, v in s.ready.items() if v > n}
        left = []
        for at, kind, pc in s.flags:
            if at > n:
                left.append((at - n, kind, pc))
            elif kind == 'mac':
                s.mac = pc
            else:
                s.clip = pc
        s.flags = tuple(left)
        # a finished division or EFU operation becomes readable at the start of a pair (below), not here
        s.q = 0 if not s.q else max(s.q - n, -1) or -1
        s.p = 0 if not s.p else max(s.p - n, -1) or -1

    def wait(self, s, reg, fields, out):
        if reg:
            self.pass_time(s, max([s.ready.get((reg, c), 0) for c in range(4) if fields >> (3 - c) & 1] or [0]), out)

    def stalls(self, s, hi, lo, out):   # pair_stalls
        op, sub, d = hi & 63, (hi >> 6 & 31) * 4 + (hi & 3), hi >> 21 & 15
        fs, ft = hi >> 11 & 31, hi >> 16 & 31
        if not (op >= 60 and sub == 0x2F):
            if op >= 60 and sub == 0x1F:
                self.wait(s, fs, 14, out); self.wait(s, ft, 1, out)
            else:
                self.wait(s, fs, d, out)
                if op < 28 or (op >= 60 and (sub < 16 or 24 <= sub < 28)):
                    self.wait(s, ft, 8 >> (op & 3), out)
                elif 40 <= op < 48 or (op >= 60 and 40 <= sub <= 46):
                    self.wait(s, ft, d, out)
        if hi >> 31:
            return
        op, d, fs, ft = lo >> 25, lo >> 21 & 15, lo >> 11 & 31, lo >> 16 & 31
        if op == 1:
            self.wait(s, fs, d, out)
        if op != 0x40 or (lo & 63) < 60:
            return
        sub = (lo >> 6 & 31) * 4 + (lo & 3)
        fsf, ftf = 8 >> (lo >> 21 & 3), 8 >> (lo >> 23 & 3)
        if sub in (0x30, 0x35, 0x37):
            self.wait(s, fs, d, out)
        elif sub == 0x31:
            self.wait(s, fs, (d >> 1) | ((d & 1) << 3), out)
        elif sub in (0x38, 0x39, 0x3A, 0x3B):
            if sub in (0x38, 0x3A):
                self.wait(s, fs, fsf, out)
            if sub != 0x3B:
                self.wait(s, ft, ftf, out)
            self.pass_time(s, max(s.q, 0), out)
        elif sub in (0x3C, 0x42, 0x43):
            self.wait(s, fs, fsf, out)
        elif sub in (0x70, 0x71, 0x72, 0x73, 0x76, 0x78, 0x79, 0x7A, 0x7B):
            if sub != 0x7B:
                self.wait(s, fs, 15 if sub == 0x76 else 14 if sub < 0x78 else fsf, out)
            if s.p:
                self.pass_time(s, max(s.p - 1, 0), out)
                out.append('p = p_next;')
                s.p = 0

    def upper(self, s, hi, out):
        """The result in 'u' (its state changes come after the lower instruction)."""
        u = decode(hi)
        kind = u['kind']
        if kind == 'NOP':
            return u
        a = self.reg(u['fs'])
        if kind == 'CLIP':
            out.append('const unsigned judged = vu1c_clip(%s, %s);' % (a, self.reg(u['ft'])))
        elif kind == 'ITOF':
            out.append('const __m128 u = vu1c_itof(%s, %d);' % (a, u['bc']))
        elif kind == 'FTOI':
            out.append('const __m128 u = vu1_ftoi4(%s, (float)%d);' % (a, 1 << (0, 4, 12, 15)[u['bc']]))
        elif kind == 'ABS':
            out.append('const __m128 u = _mm_and_ps(%s, _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff)));' % a)
        elif kind in ('OPMULA', 'OPMSUB'):
            x, y = self.arg(s, u['fs']), self.arg(s, u['ft'])
            product = 'vu1c_cross(%s, %s)' % (x, y)
            out.append('const __m128 u = %s;' % (product if kind == 'OPMULA' else '_mm_sub_ps(%s, %s)' % (self.arg(s, 'acc', 'acc'), product)))
        else:
            source, raw = u['source'], kind in (MAX, MINI)
            if source == 0:
                b = 'lane4(%s, %d)' % (self.reg(u['ft']), u['bc'])
                b = b if raw or u['ft'] == 0 or u['ft'] in s.clean else 'VU1C_ARG(%s)' % b
            elif source == 3:
                b = self.reg(u['ft']) if raw else self.arg(s, u['ft'])
            else:
                b = '_mm_set1_ps(%s)' % 'qi'[source - 1]
                b = b if raw else 'VU1C_ARG(%s)' % b if source == 2 else b
            if raw:
                out.append('const __m128 u = minmax4(%s, %s, %d);' % (a, b, kind == MAX))
            else:
                a, acc = self.arg(s, u['fs']), self.arg(s, 'acc', 'acc')
                out.append('const __m128 u = %s;' % {
                    ADD: '_mm_add_ps(%s, %s)' % (a, b), SUB: '_mm_sub_ps(%s, %s)' % (a, b), MUL: '_mm_mul_ps(%s, %s)' % (a, b),
                    MADD: '_mm_add_ps(%s, _mm_mul_ps(%s, %s))' % (acc, a, b), MSUB: '_mm_sub_ps(%s, _mm_mul_ps(%s, %s))' % (acc, a, b)}[kind])
        return u

    def write(self, s, r, d, value, clean, out, latency=4):
        if r == 0:
            return
        name = 'acc' if r == 'acc' else self.reg(r)
        out.append('%s = %s;' % (name, value if d == 15 else 'vu1c_blend(%s, %s, %d)' % (name, value, d)))
        was = r in s.clean
        s.clean = s.clean | {r} if clean and (d == 15 or was) else s.clean - {r}
        if r != 'acc':
            for c in range(4):
                if d >> (3 - c) & 1:
                    s.ready[r, c] = latency

    def lower(self, s, lo, pc, out, after):
        """Returns -1, a target, or (condition, target). after: the statements that must follow the pair's own."""
        op, it, is_, d = lo >> 25, lo >> 16 & 31, lo >> 11 & 31, lo >> 21 & 15
        imm, target, vt, vs = sext(lo, 11), pc + 1 + sext(lo, 11), it & 15, is_ & 15
        first = [c for c in range(4) if d >> (3 - c) & 1]

        def vi(r):
            return 'v%d' % r if r else '0'

        def set_vi(r, expr, alu=True):
            r &= 15
            if not r:
                return
            if alu:
                if r != s.last_vi:   # written twice running: a branch sees the value before both
                    out.append('old = v%d;' % r)
                self.wrote_vi = r
            out.append('v%d = (uint16_t)(%s);' % (r, expr))
            s.link.pop(r, None)

        def flag(kind):
            pc_ = s.mac if kind == 'mac' else s.clip
            self.found.add((kind, pc_))
            return ('m_%04X' if kind == 'mac' else 'c_%04X') % (pc_ * 8) if pc_ is not None else kind + '_in'
        if op == 0x40:
            sub = lo & 63
            if sub < 0x3C:
                id_ = lo >> 6 & 31
                if sub in (0x30, 0x31, 0x34, 0x35):
                    set_vi(id_, '%s %s %s' % (vi(vs), {0x30: '+', 0x31: '-', 0x34: '&', 0x35: '|'}[sub], vi(vt)))
                elif sub == 0x32:
                    set_vi(it, '%s + %d' % (vi(vs), sext(id_, 5)))
                else:
                    raise Reject('lower %08X' % lo)
                return -1
            sub = ((lo >> 6 & 31) << 2) | (sub & 3)
            fsf, ftf = lo >> 21 & 3, lo >> 23 & 3
            if sub == 0x30 and is_ == it == 0:
                return -1
            if sub in (0x30, 0x31):
                v = self.reg(is_)
                self.write(s, it, d, v if sub == 0x30 else '_mm_shuffle_ps(%s, %s, 0x39)' % (v, v), is_ == 0 or is_ in s.clean, out)
            elif sub in (0x34, 0x36):
                if sub == 0x36:
                    set_vi(is_, '%s - 1' % vi(vs))
                self.write(s, it, d, 'VU1C_LOAD(%s)' % vi(vs), False, out)
                if sub == 0x34:
                    set_vi(is_, '%s + 1' % vi(vs))
            elif sub in (0x35, 0x37):
                if sub == 0x37:
                    set_vi(it, '%s - 1' % vi(vt))
                out.append('VU1C_STORE(%s, %s, %d);' % (vi(vt), self.reg(is_), d))
                if sub == 0x35:
                    set_vi(it, '%s + 1' % vi(vt))
            elif sub in (0x38, 0x39, 0x3A):
                x, y = 'vu1c_lane(%s, %d)' % (self.reg(is_), fsf), 'vu1c_lane(%s, %d)' % (self.reg(it), ftf)
                if s.q:
                    raise Reject('two divisions')   # (the stall above ended the first)
                out.append('q_next = %s;' % {0x38: 'vu1c_div(%s, %s)' % (x, y), 0x39: 'vu1c_sqrt(%s)' % y, 0x3A: 'vu1c_rsqrt(%s, %s)' % (x, y)}[sub])
                if ('div', None) in self.needed:
                    if sub != 0x38:
                        raise Reject('the flags of a root')
                    out.append('divided_next = vu1c_divided(%s, %s);' % (x, y))
                s.q = 13 if sub == 0x3A else 7
            elif sub == 0x3B:
                pass
            elif sub == 0x3C:
                set_vi(it, 'vu1c_bits(%s, %d)' % (self.reg(is_), fsf))
            elif sub == 0x3D:
                self.write(s, it, d, '_mm_castsi128_ps(_mm_set1_epi32((int16_t)%s))' % vi(vs), False, out)
            elif sub == 0x3E:
                for c in first:
                    set_vi(it, 'm[%s & 1023].w[%d]' % (vi(vs), c), alu=False)
            elif sub == 0x3F:
                for c in first:
                    out.append('m[%s & 1023].w[%d] = %s;' % (vi(vs), c, vi(vt)))
            elif sub in (0x40, 0x41):
                if sub == 0x40:
                    out.append('r = (((r << 1) ^ (r >> 4 & 1) ^ (r >> 22 & 1)) & 0x7FFFFFu) | 0x3F800000u;')
                self.write(s, it, d, '_mm_castsi128_ps(_mm_set1_epi32((int)r))', True, out)
            elif sub == 0x42:
                out.append('r = 0x3F800000u | (vu1c_bits(%s, %d) & 0x7FFFFFu);' % (self.reg(is_), fsf))
            elif sub == 0x64:
                self.write(s, it, d, '_mm_set1_ps(p)', False, out)
            elif sub in (0x68, 0x69):
                set_vi(it, 'itop' if sub == 0x69 else 'top', alu=False)
            elif sub == 0x6C:
                out.append('if (kick(opaque, %s & 1023)) return -1;' % vi(vs))
            elif sub == 0x7B:
                pass
            elif sub in (0x73, 0x76, 0x79, 0x7A):
                name = {0x73: 'erleng', 0x76: 'esum', 0x79: 'ersqrt', 0x7A: 'ercpr'}[sub]
                v = self.reg(is_)
                out.append('p_next = vu1c_%s(%s);' % (name, v if sub < 0x78 else 'vu1c_lane(%s, %d)' % (v, fsf)))
                s.p = {0x73: 24, 0x76: 12, 0x79: 18, 0x7A: 12}[sub]
            else:
                raise Reject('lower %08X' % lo)
            return -1
        if op == 0x00:
            self.write(s, it, d, 'VU1C_LOAD(%s + %d)' % (vi(vs), imm), False, out)
        elif op == 0x01:
            out.append('VU1C_STORE(%s + %d, %s, %d);' % (vi(vt), imm, self.reg(is_), d))
        elif op == 0x04:
            for c in first:
                set_vi(it, 'm[(%s + %d) & 1023].w[%d]' % (vi(vs), imm, c), alu=False)
                if not vs and vt and (imm, c) in s.kept:   # what the subroutine put away comes back
                    s.link[vt] = s.kept[imm, c]
                    out.append('if (v%d != 0x%X) return -1;' % (vt, s.link[vt]))
        elif op == 0x05:
            for c in first:
                out.append('m[(%s + %d) & 1023].w[%d] = %s;' % (vi(vs), imm, c, vi(vt)))
                if not vs:
                    s.kept.pop((imm, c), None)
                    if vt in s.link:
                        s.kept[imm, c] = s.link[vt]
        elif op in (0x08, 0x09):
            value = (lo >> 10 & 0x7800) | (lo & 0x7FF)
            set_vi(it, '%s %s %d' % (vi(vs), '+' if op == 8 else '-', value))
            if op == 8 and not vs and vt in self.jumpers:
                s.link[vt] = value
        elif op == 0x11:
            after.append(('clip', '0x%Xu' % (lo & 0xFFFFFF)))
        elif op in (0x12, 0x13):
            set_vi(1, ('(%s & 0x%X) != 0' if op == 0x12 else '((%s | 0x%X) & 0xFFFFFF) == 0xFFFFFF') % (flag('clip'), lo & 0xFFFFFF), alu=False)
        elif op == 0x16:
            mask = (lo >> 10 & 0x800) | (lo & 0x7FF)
            if mask & 0x30 and s.divided:
                self.found.add(('div', None))
                part = 'vu1c_status(%s) | ' % flag('mac') if mask & 15 else ''
                set_vi(it, '(%sdivided) & 0x%X' % (part, mask), alu=False)
                return -1
            if mask & ~15:
                raise Reject('a status bit that is not kept')
            set_vi(it, 'vu1c_status(%s) & 0x%X' % (flag('mac'), mask), alu=False)
        elif op == 0x1C:
            set_vi(it, '%s & 0xFFF' % flag('clip'), alu=False)
        elif op == 0x1A:
            set_vi(it, '%s & %s' % (flag('mac'), vi(vs)), alu=False)
        elif op == 0x20:
            return target
        elif op in (0x21, 0x25):
            dest = target if op == 0x21 else s.link.get(vs)
            if dest is None:
                raise Reject('JALR to a run-time address at %04X, vi%d' % (pc * 8, vs))
            set_vi(it, str(pc + 2), alu=False)
            s.link[vt] = pc + 2
            return dest
        elif op == 0x24:
            if vs not in s.link:
                raise Reject('JR to a run-time address at %04X, vi%d' % (pc * 8, vs))
            return s.link[vs]
        elif op in (0x28, 0x29, 0x2C, 0x2D, 0x2E, 0x2F):
            def seen(r):
                return 'old' if r and r == s.last_vi else vi(r)
            if op in (0x28, 0x29):
                return '%s %s %s' % (seen(vt), '==' if op == 0x28 else '!=', seen(vs)), target
            return '(int16_t)%s %s 0' % (seen(vs), {0x2C: '<', 0x2D: '>', 0x2E: '<=', 0x2F: '>='}[op]), target
        else:
            raise Reject('lower %08X' % lo)
        return -1

    def compile(self, entry, vi13):
        first = State(entry // 8)
        if vi13 is not None:
            first.link[13] = vi13
        labels, used, lines, work = {}, set(), [], [first]
        while work:
            s = work.pop()
            jumped = True
            while True:
                key = s.key()
                if key in labels:
                    if not jumped:
                        used.add(labels[key]); lines.append('    goto s%d;' % labels[key])
                    break
                labels[key] = len(labels)
                if len(labels) > STATES:
                    raise Reject('over %d states' % STATES)
                lines.append('s%d:;' % labels[key])
                jumped = False
                pc = s.pc
                if pc not in self.pairs:
                    raise Reject('pair %04X outside the package' % (pc * 8))
                self.reached.add(pc)
                lo, hi = self.pairs[pc]
                out, after, self.wrote_vi = [], [], 0
                before = s.copy()
                self.stalls(s, hi, lo, out)
                if out or s.key() != before.key():
                    # a stall: the pair before is no longer the cycle before
                    if s.ready != before.ready or s.flags != before.flags or s.q != before.q or s.p != before.p:
                        s.last_vi = 0
                if s.q < 0:
                    out.append('q = q_next;' + (' divided = divided_next;' if ('div', None) in self.needed else '')); s.q = 0; s.divided = True
                if s.p < 0:
                    out.append('p = p_next;'); s.p = 0
                u = self.upper(s, hi, out)
                nxt = -1
                if hi >> 31:
                    out.append('i = code[0x%X / 4];' % (pc * 8))   # as it is in micro memory: the port changes some for a wide picture
                elif not (u['kind'] == 'CLIP' and lo >> 25 == 0x11):
                    nxt = self.lower(s, lo, pc, out, after)
                s.last_vi = self.wrote_vi
                clean_now = s.clean
                if u['kind'] == 'CLIP':
                    out.append('clip = (clip << 6 | judged) & 0xFFFFFF;')
                    after.append(('clip', None))
                elif u['kind'] != 'NOP':
                    if u.get('flags'):
                        s.flags += ((4, 'mac', pc),)
                        if ('mac', pc) in self.needed:
                            out.append('m_%04X = fmac_mac4(u, %d);' % (pc * 8, u['d']))
                    made = u['kind'] == 'ITOF' or (u['kind'] in (MAX, MINI) and u['fs'] in clean_now and u['source'] in (0, 3) and u['ft'] in clean_now)
                    self.write(s, u['reg'], u['d'], 'u', bool(made), out)
                for kind, value in after:
                    if value:
                        out.append('clip = %s;' % value)
                    s.flags += ((4, 'clip', pc),)
                    if ('clip', pc) in self.needed:
                        out.append('c_%04X = clip;' % (pc * 8))
                self.pass_time(s, 1, out)
                lines.append('    { /* %04X */ %s }' % (pc * 8, ' '.join(out)))
                if s.ending:
                    end = s.branch if s.branch >= 0 else pc + 1
                    lines.append('    %s%sc->vu0_ctrl[10] = 0x%X; goto end;' % (
                        'q = q_next; ' if s.q else '', 'p = p_next; ' if s.p else '', (end & 2047) * 8))
                    break
                if hi >> 30 & 1:
                    s.ending = True
                if s.branch >= 0:
                    s.pc, s.branch = s.branch & 2047, -1
                else:
                    s.pc = (pc + 1) & 2047
                if isinstance(nxt, tuple):
                    taken = s.copy()
                    taken.branch = nxt[1]
                    k = taken.key()
                    work.append(taken)
                    lines.append(('    if (%s) goto ' % nxt[0], k))
                elif nxt >= 0:
                    s.branch = nxt
        text = []
        for line in lines:
            if isinstance(line, tuple):
                used.add(labels[line[1]])
                line = '%ss%d;' % (line[0], labels[line[1]])
            text.append(line)
        return [t for t in text if not (t[0] == 's' and int(t[1:-2]) not in used)], len(labels)


def compile_entry(pairs, name, entry, vi13):
    first = Compiler(pairs)
    first.compile(entry, vi13)
    g = Compiler(pairs, first.found)
    body, states = g.compile(entry, vi13)
    regs = sorted(g.vf)
    macs = sorted(pc for kind, pc in first.found if kind == 'mac' and pc is not None)
    clips = sorted(pc for kind, pc in first.found if kind == 'clip' and pc is not None)
    head = ['static int vu1c_%s(ps2_cpu *c, unsigned top, unsigned itop, ps2_vu_kick_fn kick, void *opaque)' % name, '{',
            '    ps2_q128 *const m = (ps2_q128 *)c->vu0_mem;',
            '    const float *const code = (const float *)c->vu0_code;',
            '    __m128 acc = _mm_loadu_ps(c->vacc)%s;' % ''.join(', f%d = _mm_loadu_ps(c->vf[%d].f)' % (r, r) for r in regs),
            '    float q = c->q, p = c->p, i = c->i, q_next = 0, p_next = 0;',
            '    uint32_t r = c->r, clip = c->vu0_ctrl[2] & 0xFFFFFF;',
            '    unsigned old = 0%s;' % ''.join(', v%d = c->vi[%d]' % (r, r) for r in range(1, 16)),
            '    const unsigned mac_in = c->vu0_ctrl[1] & 0xFFFF, clip_in = clip;',
            '    unsigned unused = 0, divided = 0, divided_next = 0%s%s;' % (''.join(', m_%04X = 0' % (pc * 8) for pc in macs), ''.join(', c_%04X = 0' % (pc * 8) for pc in clips)),
            '    (void)top, (void)itop, (void)code, (void)old, (void)unused, (void)divided, (void)divided_next, (void)mac_in, (void)clip_in, (void)q_next, (void)p_next;']
    tail = ['end:'] + ['    _mm_storeu_ps(c->vf[%d].f, f%d);' % (r, r) for r in regs] + [
        '    _mm_storeu_ps(c->vacc, acc); c->q = q; c->p = p; c->i = i; c->r = r; c->vu0_ctrl[2] = clip;',
        '    ' + ' '.join('c->vi[%d] = (uint16_t)v%d;' % (r, r) for r in range(1, 16)), '    return 1;', '}']
    return head + body + tail, states, len(g.reached)


def generate(destination, verbose=False):
    destination = Path(destination).resolve()
    if (ROOT / 'build').resolve() not in destination.parents:
        raise ValueError('game-derived VU1 code must stay under build/')
    data = Path(os.environ.get('DHD_VUTEXT', ROOT / 'assets/vutext.bin')).read_bytes()
    packages = {p: program(data, p)[0] for p in {e[0] for e in ENTRIES}}
    lines, done, same = ['/* Generated by port/tools/vu1c.py from local microcode. Do not commit. */'], [], {}
    for package, overlay, entry, vi13 in ENTRIES:
        name = '%s_%04X' % (overlay, entry) + ('_%03X' % vi13 if vi13 is not None else '')
        at = entry // 8
        start = (package, vi13, packages[package][at], packages[package][at + 1]) if vi13 is not None else name
        if start in same:   # the same jump from another place
            done.append((overlay, entry, vi13, same[start]))
            continue
        try:
            code, states, reached = compile_entry(packages[package], name, entry, vi13)
        except Reject as e:
            if verbose:
                print('vu1 %s: translated blocks (%s)' % (name, e))
            continue
        lines += code
        same[start] = name
        done.append((overlay, entry, vi13, name))
        if verbose:
            print('vu1 %s: compiled, %d pairs, %d states' % (name, reached, states))
    lines.append('static int vu1c_dispatch(int b, unsigned entry, ps2_cpu *c, unsigned top, unsigned itop, ps2_vu_kick_fn kick, void *opaque)\n{\n    switch ((unsigned)b << 16 | entry) {')
    for overlay, entry in sorted({d[:2] for d in done}):
        lines.append('    case 0x%X:' % ((overlay == 'B') << 16 | entry))
        for o, e, vi13, name in done:
            if (o, e) == (overlay, entry):
                lines.append('        %sreturn vu1c_%s(c, top, itop, kick, opaque);' % ('if (c->vi[13] == 0x%X) ' % vi13 if vi13 is not None else '', name))
        lines.append('        break;')
    lines += ['    }', '    return 0;', '}']
    text = '\n'.join(lines) + '\n'
    destination.parent.mkdir(parents=True, exist_ok=True)
    if not destination.exists() or destination.read_text() != text:
        destination.write_text(text)
    return done


if __name__ == '__main__':
    generate(sys.argv[1] if len(sys.argv) > 1 else ROOT / 'build/wasm/vu1c/vu1c.inc', verbose=True)
