#!/usr/bin/python3

import sys
from enum import IntEnum, auto

class IType(IntEnum):
    ipar = 0
    npar = 1
    move = 2

class FType(IntEnum):
    fixed = 0
    vars = 1
    keyed_vars = 1
    keyed = 2
    none = 3

class SourceType:
    interp_pre = 0
    interp_post = 1
    drc_pre = 2
    drc_post = 3

class SlotMode:
    read = 0
    write = 1
    memory = 2

class SlotChange:
    none = 0
    sel1 = 1
    bus24 = 2
    bus8 = 3
    bus48 = 4

functions = {}

class Function:
    def __init__(self, name, pcount, values):
        global functions
        functions[name] = self
        self.name = name
        self.has_ex = name[:2] == 'ex' or name == 'eam1a' or name == 'eam1i'
        self.pcount = pcount
        self.values = values
        self.ivals, self.icount = self.preexpand()
        self.svals = self.preexpand_slotted()
        self.bcount = None
        if self.icount:
            for bcount in range(16):
                if (1 << bcount) >= self.icount:
                    self.bcount = bcount
                    break

    def get_ftype(self):
        if self.pcount < 0:
            return FType.keyed
        if self.values[0] == 'val':
            return FType.fixed
        if self.values[0] == 'single' or self.values[0] == 'split':
            return FType.vars
        if self.values[0] == 'single-alt' or self.values[0] == 'split-alt':
            return FType.keyed_vars
        return FType.none

    def gen_vals(self, values):
        r = []
        ii = 0
        for va in values:
            if va == None:
                ii += 1
            elif 'rh' in va or 'rl' in va:
                for j in range(4):
                    r.append(ii)
                    ii += 1
            elif va == 'r' or va == 'n' or va == 'm' or va[:2] == '(r' or va == '-(r)':
                for j in range(8):
                    r.append(ii)
                    ii += 1
            else:
                r.append(ii)
                ii += 1
        return r, ii

    def gen_vals_slotted(self, values):
        r = []
        ii = 0
        for va in values:
            if va == None:
                ii += 1
            elif 'rh' in va or 'rl' in va:
                rr = []
                for j in range(4):
                    rr.append(ii)
                    ii += 1
                r.append([va, rr])
            elif va == 'r' or va == 'n' or va == 'm' or va[:2] == '(r' or va == '-(r)':
                rr = []
                for j in range(8):
                    rr.append(ii)
                    ii += 1
                r.append([va, rr])
            else:
                r.append([va, [ii]])
                ii += 1
        return r

    def preexpand(self):
        if self.values[0] == 'range':
            return list(range(self.values[1])), self.values[1]

        elif self.values[0] == 'split-range':
            return list(range(self.values[2])), self.values[2]

        elif self.values[0] == 'single':
            return self.gen_vals(self.values[1])

        elif self.values[0] == 'single-alt':
            return self.gen_vals(self.values[1][:len(self.values[1])//2])

        elif self.values[0] == 'split':
            return self.gen_vals(self.values[2])

        elif self.values[0] == 'split-alt':
            return self.gen_vals(self.values[2][:len(self.values[2])//2])

        elif self.values[0] == 'val':
            return [self.values[1]], 0

        elif self.values[0] == 'pass':
            return None, None

    def preexpand_slotted(self):
        if self.values[0] == 'range' or self.values[0] == 'split-range':
            return None

        elif self.values[0] == 'single':
            return [self.gen_vals_slotted(self.values[1])]

        elif self.values[0] == 'single-alt':
            return [self.gen_vals_slotted(self.values[1][:len(self.values[1])//2]), self.gen_vals_slotted(self.values[1][len(self.values[1])//2:])]

        elif self.values[0] == 'split':
            return [self.gen_vals_slotted(self.values[2])]

        elif self.values[0] == 'split-alt':
            return [self.gen_vals_slotted(self.values[2][:len(self.values[2])//2]), self.gen_vals_slotted(self.values[2][len(self.values[2])//2:])]

        elif self.values[0] == 'val':
            return None

        elif self.values[0] == 'pass':
            return None

    def apply_nosplit(self, idxs, vals, bit):
        r = []
        for v in idxs:
            for i in vals:
                r.append(v | (i << bit))
        return r

    def apply_split(self, idxs, vals, bit1, bit2, m1):
        m2 = (1 << m1) - 1
        r = []
        for i in vals:
            i1 = i >> m1
            i2 = i & m2
            for v in idxs:
                r.append(v | (i1 << bit1) | (i2 << bit2))
        return r

    def expand_idxs(self, params, idxs):
        if len(params) != abs(self.pcount):
            print("Incorrect number of parameters on %s call, expected %d, got %d" % (self.name, abs(self.pcount), len(params)))
            sys.exit(1)
        if self.pcount < 0:
            return idxs
        if self.values[0] == 'range' or self.values[0] == 'single' or self.values[0] == 'single-alt' or self.values[0] == 'val':
            return self.apply_nosplit(idxs, self.ivals, params[0])
        elif self.values[0] == 'split-range' or self.values[0] == 'split' or self.values[0] == 'split-alt':
            return self.apply_split(idxs, self.ivals, params[0], params[1], self.values[1])
        elif self.values[0] == 'pass':
            return idxs
        else:
            print("unknown expansion %s" % self.values[0])
            sys.exit(1)

    def get_slot_count(self):
        if self.svals == None or self.pcount < 0:
            return 1
        return len(self.svals[0])

    def get_val_idxs_slotted(self, slot, params, idxs):
        if self.values[0] == 'val' or self.values[0] == 'range':
            return None, self.apply_nosplit(idxs, self.ivals, params[0])
        if self.values[0] == 'split-range':
            return None, self.apply_split(idxs, self.ivals, params[0], params[1], self.values[1])
        if self.svals == None:
            return None, idxs
        variant = 0
        if self.values[0] == 'single-alt' or self.values[0] == 'split-alt':
            variant = (idxs[0] >> params[-1]) & 1
        if self.pcount < 0:
            if self.values[0] == 'single' or self.values[0] == 'single-alt':
                entryid = (idxs[0] >> params[0]) & ((1 << self.bcount) - 1)
            else:
                assert(self.values[0] == 'split' or self.values[0] == 'split-alt')
                entryid = (idxs[0] >> params[0]) & ((1 << self.values[1]) - 1)
                entryid |= ((idxs[0] >> params[1]) & (1 << (self.bcount - self.values[1]) - 1)) << self.values[1]
            return self.svals[variant][entryid][0], idxs
        else:
            entry = self.svals[variant][slot]
            if self.values[0] == 'single' or self.values[0] == 'single-alt':
                return entry[0], self.apply_nosplit(idxs, entry[1], params[0])
            else:
                assert(self.values[0] == 'split' or self.values[0] == 'split-alt')
                return entry[0], self.apply_split(idxs, entry[1], params[0], params[1], self.values[1])

    def need_array(self):
        return self.values[0] == "single" or self.values[0] == "single-alt" or self.values[0] == "split" or self.values[0] == "split-alt"

    def gen_array(self, f):
        vl = self.values[2 if self.values[0] == 'split' or self.values[0] == 'split-alt' else 1]
        count = 0
        s = ''
        for e in vl:
            if e == None:
                s += ' nullptr,'
                count += 1
            elif e == 'r' or e == 'n' or e == 'm':
                for i in range(8):
                    s += ' "%s%d",' % (e, i)
                count += 8
            elif e == '(r)':
                for i in range(8):
                    s += ' "(r%d)",' % i
                count += 8
            elif e == '(r)-':
                for i in range(8):
                    s += ' "(r%d)-",' % i
                count += 8
            elif e == '(r)+':
                for i in range(8):
                    s += ' "(r%d)+",' % i
                count += 8
            elif e == '-(r)':
                for i in range(8):
                    s += ' "-(r%d)",' % i
                count += 8
            elif e == '(r)-n':
                for i in range(8):
                    s += ' "(r%d)-n%d",' % (i, i)
                count += 8
            elif e == '(r)+n':
                for i in range(8):
                    s += ' "(r%d)+n%d",' % (i, i)
                count += 8
            elif e == '(r+n)':
                for i in range(8):
                    s += ' "(r%d+n%d)",' % (i, i)
                count += 8
            elif e == '(rh)+n':
                for i in range(4, 8):
                    s += ' "(r%d)+n%d",' % (i, i)
                count += 4
            elif e == '(rh)-':
                for i in range(4, 8):
                    s += ' "(r%d)-",' % i
                count += 4
            elif e == '(rh)+':
                for i in range(4, 8):
                    s += ' "(r%d)+",' % i
                count += 4
            elif e == '(rh)':
                for i in range(4, 8):
                    s += ' "(r%d)",' % i
                count += 4
            elif e == '(rl)+n':
                for i in range(4):
                    s += ' "(r%d)+n%d",' % (i, i)
                count += 4
            elif e == '(rl)-':
                for i in range(4):
                    s += ' "(r%d)-",' % i
                count += 4
            elif e == '(rl)+':
                for i in range(4):
                    s += ' "(r%d)+",' % i
                count += 4
            elif e == '(rl)':
                for i in range(4):
                    s += ' "(r%d)",' % i
                count += 4
            else:
                s += ' "%s",' % e
                count += 1
        print("const char *const dsp563xx_disassembler::ts_%s[%d] = {%s };" % (self.name, count, s[:-1]), file=f)

    def format(self):
        if self.values[0] == "single" or self.values[0] == "single-alt" or self.values[0] == "split" or self.values[0] == "split-alt":
            return '%s'
        if self.values[0] == "range" or self.values[0] == "split-range":
            mode = self.values[3 if self.values[0] == "split-range" else 2]
            if mode == 'imm':
                return '$%%0%dx' % ((self.bcount + 3) // 4)
            elif mode == 'immm':
                return '$%x'
            elif mode == 'imms':
                return '%s$%x'
            elif mode == 'bit' or mode == 'shift':
                return '%d'
            elif mode == 'asap' or mode == 'asaq' or mode == 'pcrel' or mode == 'abs':
                return '$%06x'
        if self.name == 'exabs' or self.name == 'expcrel' or self.name == 'eximm' or self.name == 'exco' or self.name == 'eam1a' or self.name == 'eam1i':
            return '$%06x'
        elif self.name == 'exoff':
            return '%s$%x'
        return '[' + self.name + ']'

    def brange(self, bit, bc):
        s = ''
        for bit in range(bit+bc, bit, -1):
            s += ', %d' % (bit-1)
        return s

    def get_value_expression(self, params):
        if self.values[0] == "single":
            return 'BIT(opcode, %d, %d)' % (params[0], self.bcount)
        elif self.values[0] == "single-alt":
            return 'bitswap<%d>(opcode, %d%s)' % (self.bcount+1, params[1], self.brange(params[0], self.bcount))
        elif self.values[0] == 'split':
            b2 = self.values[1]
            b1 = self.bcount - b2
            return 'bitswap<%d>(opcode%s%s)' % (self.bcount, self.brange(params[0], b1), self.brange(params[1], b2))
        elif self.values[0] == 'split-alt':
            b2 = self.values[1]
            b1 = self.bcount - b2
            return 'bitswap<%d>(opcode, %d%s%s)' % (self.bcount+1, params[2], self.brange(params[0], b1), self.brange(params[1], b2))
        elif self.values[0] == 'range':
            mode = self.values[2]
            if mode == 'imm' or mode == 'bit' or mode == 'shift' or mode == 'abs':
                return 'BIT(opcode, %d, %d)' % (params[0], self.bcount)
            elif mode == 'imms':
                return 'util::sext(opcode >> %d, %d)' % (params[0], self.bcount)
            elif mode == 'immm':
                return '0x800000 >> BIT(opcode, %d, %d)' % (params[0], self.bcount)
            elif mode == 'asap':
                return '0xffffc0 + BIT(opcode, %d, %d)' % (params[0], self.bcount)
            elif mode == 'asaq':
                return '0xffff80 + BIT(opcode, %d, %d)' % (params[0], self.bcount)
            elif mode == 'pcrel':
                return '(m_core->m_pc + util::sext(BIT(opcode, %d, %d), %d)) & 0xffffff' % (params[0], self.bcount)
            else:
                print('unsupported range on %s %s' % (mode, self.name))
        elif self.values[0] == 'split-range':
            b2 = self.values[1]
            b1 = self.bcount - b2
            mode = self.values[3]
            if mode == 'imm' or mode == 'bit' or mode == 'shift':
                return 'bitswap<%d>(opcode%s%s)' % (self.bcount, self.brange(params[0], b1), self.brange(params[1], b2))
            elif mode == 'imms':
                return 'util::sext(bitswap<%d>(opcode%s%s), %d)' % (self.bcount, self.brange(params[0], b1), self.brange(params[1], b2), self.bcount)
            elif mode == 'asap':
                return '0xffffc0 + bitswap<%d>(opcode%s%s)' % (self.bcount, self.brange(params[0], b1), self.brange(params[1], b2))
            elif mode == 'asaq':
                return '0xffff80 + bitswap<%d>(opcode%s%s)' % (self.bcount, self.brange(params[0], b1), self.brange(params[1], b2))
            elif mode == 'pcrel':
                return '(m_core->m_pc + util::sext(bitswap<%d>(opcode%s%s), %d)) & 0xffffff' % (self.bcount, self.brange(params[0], b1), self.brange(params[1], b2), self.bcount)
            else:
                print('unsupported split-range on %s %s' % (mode, self.name))
        elif self.is_extension():
            return 'exv'
        elif self.name == 'expcrel':
            return '(m_core->m_pc+exv) & 0xffffff'
        else:
            print('unsupported get_value_expression on %s %s' % (self.values[0], self.name))
        return ''

    def bit_field(self, params):
        """(position, width) when the value is a plain field of the opcode, as BIT(opcode, position, width)"""
        if self.values[0] == 'single' or (self.values[0] == 'range' and self.values[2] in ('imm', 'bit', 'shift', 'abs')):
            return params[0], self.bcount
        return None

    def is_extension(self):
        return self.name in ('exabs', 'eximm', 'exoff', 'exco', 'eam1a', 'eam1i')

    def param(self, params):
        if self.values[0] == "single":
            return ', ts_%s[BIT(opcode, %d, %d)]' % (self.name, params[0], self.bcount)
        elif self.values[0] == "single-alt":
            return ', ts_%s[bitswap<%d>(opcode, %d%s)]' % (self.name, self.bcount+1, params[1], self.brange(params[0], self.bcount))
        elif self.values[0] == 'split':
            b2 = self.values[1]
            b1 = self.bcount - b2
            return ', ts_%s[bitswap<%d>(opcode%s%s)]' % (self.name, self.bcount, self.brange(params[0], b1), self.brange(params[1], b2))
        elif self.values[0] == 'split-alt':
            b2 = self.values[1]
            b1 = self.bcount - b2
            return ', ts_%s[bitswap<%d>(opcode, %d%s%s)]' % (self.name, self.bcount+1, params[2], self.brange(params[0], b1), self.brange(params[1], b2))
        elif self.values[0] == 'range':
            mode = self.values[2]
            if mode == 'imm' or mode == 'bit' or mode == 'shift' or mode == 'abs':
                return ', BIT(opcode, %d, %d)' % (params[0], self.bcount)
            elif mode == 'imms':
                return ', BIT(opcode, %d) ? "-" : "+", std::abs(util::sext(opcode >> %d, %d))' % (self.bcount - 1, params[0], self.bcount)
            elif mode == 'immm':
                return ', 0x800000 >> BIT(opcode, %d, %d)' % (params[0], self.bcount)
            elif mode == 'asap':
                return ', 0xffffc0 + BIT(opcode, %d, %d)' % (params[0], self.bcount)
            elif mode == 'asaq':
                return ', 0xffff80 + BIT(opcode, %d, %d)' % (params[0], self.bcount)
            elif mode == 'pcrel':
                return ', (pc + BIT(opcode, %d, %d)) & 0xffffff' % (params[0], self.bcount)
        elif self.values[0] == 'split-range':
            b2 = self.values[1]
            b1 = self.bcount - b2
            mode = self.values[3]
            if mode == 'imm' or mode == 'bit' or mode == 'shift':
                return ', bitswap<%d>(opcode%s%s)' % (self.bcount, self.brange(params[0], b1), self.brange(params[1], b2))
            elif mode == 'imms':
                return ', BIT(opcode, %d) ? "-" : "+", std::abs(util::sext(bitswap<%d>(opcode%s%s), %d))' % (params[0] + b1 - 1, self.bcount, self.brange(params[0], b1), self.brange(params[1], b2), self.bcount)
            elif mode == 'asap':
                return ', 0xffffc0 + bitswap<%d>(opcode%s%s)' % (self.bcount, self.brange(params[0], b1), self.brange(params[1], b2))
            elif mode == 'asaq':
                return ', 0xffff80 + bitswap<%d>(opcode%s%s)' % (self.bcount, self.brange(params[0], b1), self.brange(params[1], b2))
            elif mode == 'pcrel':
                return ', (pc + util::sext(bitswap<%d>(opcode%s%s), %d)) & 0xffffff' % (self.bcount, self.brange(params[0], b1), self.brange(params[1], b2), self.bcount)
        elif self.name == 'exabs' or self.name == 'eximm' or self.name == 'exco' or self.name == 'eam1a' or self.name == 'eam1i':
            return ', exv'
        elif self.name == 'exoff':
            return ', BIT(exv, 23) ? "-" : "+", std::abs(util::sext(exv, 24))'
        elif self.name == 'expcrel':
            return ', (pc+exv) & 0xffffff'
        return ''

Function("acc", 1, ["single", ['a', 'b']])
Function("nacc", -1, ["single", ['b', 'a']])
Function("xyr", 1, ["single", ['x', 'y']])
Function("daos", 1, ["single", ['x0', 'y0', 'x1', 'y1']])
Function("daos3", 2, ["single-alt", ['b', None, None, None, 'x0', 'y0', 'x1', 'y1', 'a', None, None, None, 'x0', 'y0', 'x1', 'y1']])
Function("dao3", 1, ["single", [None, None, 'a1', 'b1', 'x0', 'y0', 'x1', 'y1']])
Function("dao3b", 1, ["single", [None, None, 'a0', 'b0', 'x0', 'y0', 'x1', 'y1']])
Function("fvbr1", 1, ["single", [None, None, None, None, 'x0', 'x1', 'y0', 'y1', 'a0', 'b0', 'a2', 'b2', 'a1', 'b1', 'a', 'b', 'r', 'n']])
Function("fvbr1s", 2, ["split", 3, [None, None, None, None, 'x0', 'x1', 'y0', 'y1', 'a0', 'b0', 'a2', 'b2', 'a1', 'b1', 'a', 'b', 'r', 'n']])
Function("fvbr2", 1, ["single", ['m', None, None, 'ep', None, None, None, None, None,
                                 'vba', 'sc', None, None, None, None, None, None,
                                 'sz', 'sr', 'omr', 'sp', 'ssh', 'ssl', 'la', 'lc']])
Function("imm12", 2, ["split-range", 8, 4096, "imm"])
Function("imm8", 1, ["range", 256, "imm"])
Function("imm6", 1, ["range", 64, "imm"])
Function("imm5m", 1, ["range", 24, "immm"])
Function("imm1", 1, ["range", 2, "imm"])
Function("bit5", 1, ["range", 24, "bit"])
Function("shift5", 1, ["range", 24, "shift"])
Function("shift6", 1, ["range", 56, "shift"])
Function("actrl", 1, ["single", [None, None, 'a1', 'b1', 'x0', 'y0', 'x1', 'y1']])
Function("eam4", 1, ["single", ['(r)-n', '(r)+n', '(r)-', '(r)+']])
Function("eam1", 1, ["single", ['(r)-n', '(r)+n', '(r)-', '(r)+', '(r)', '(r+n)', None, None, None, None, None, None, None, None, '-(r)']])
Function("eam1a", 1, ["val", 0x30, "abs"])
Function("eam1i", 1, ["val", 0x34, "imm"])
Function("asa6", 1, ["range", 64, "abs"])
Function("asa6p", 1, ["range", 64, "asap"])
Function("asa6q", 1, ["range", 64, "asaq"])
Function("asa6qs", 2, ["split-range", 5, 64, "asaq"])
Function("tbrx", 1, ["single", ['x0', 'x1', 'a', 'b']])
Function("tbry", 1, ["single", ['y0', 'y1', 'a', 'b']])
Function("xreg", 1, ["single", ['x0', 'x1']])
Function("yreg", 1, ["single", ['y0', 'y1']])
Function("lmr", 2, ["split", 2, ['a10', 'b10', 'x', 'y', 'a', 'b', 'ab', 'ba']])
# X:Y move modes, MM/mm = 00 (Rn), 01 (Rn)+Nn, 10 (Rn)-, 11 (Rn)+ (family manual table 12-13)
Function("xyeax", 1, ["single", ['(r)', '(r)+n', '(r)-', '(r)+']])
Function("xyeay", 3, ["split-alt", 2, ['(rh)', '(rh)+n', '(rh)-', '(rh)+', '(rl)', '(rl)+n', '(rl)-', '(rl)+']])
Function("ar", 1, ["single", ['r']])
Function("exoff", 0, ["pass"])
Function("eximm", 0, ["pass"])
Function("expcrel", 0, ["pass"])
Function("exabs", 0, ["pass"])
Function("exco", 0, ["pass"])
Function("pcrel", 2, ["split-range", 5, 512, "pcrel"])
Function("sda7", 2, ["split-range", 1, 128, "imms"])
Function("sda7b", 2, ["split-range", 4, 128, "imms"])
Function("abs12", 1, ["range", 4096, "abs"])
Function("fobr", 1, ["single", [None, None, None, None, 'x0', 'x1', 'y0', 'y1',
                                'a0', 'b0', 'a2', 'b2', 'a1', 'b1', 'a', 'b']])
Function("sbr", 1, ["single", [None, None, None, None, 'x0', 'x1', 'y0', 'y1',
                               'a0', 'b0', 'a2', 'b2', 'a1', 'b1', 'a', 'b',
                               'r', 'n', 'm',
                               None, None, 'ep', None, None, None, None, None,
                               'vba', 'sc', None, None, None, None, None, None,
                               'sz', 'sr', 'omr', 'sp', 'ssh', 'ssl', 'la', 'lc']])
Function("sbr_nos", 1, ["single", [None, None, None, None, 'x0', 'x1', 'y0', 'y1',
                                   'a0', 'b0', 'a2', 'b2', 'a1', 'b1', 'a', 'b',
                                   'r', 'n', 'm',
                                   None, None, 'ep', None, None, None, None, None,
                                   'vba', 'sc', None, None, None, None, None, None,
                                   'sz', 'sr', 'omr', 'sp', None, 'ssl', 'la', 'lc']])
Function("ctrl", 1, ["single", ['mr', 'ccr', 'com', 'eom']])
Function("cc", 1, ["single", ['cc', 'ge', 'ne', 'pl', 'nn', 'ec', 'lc', 'gt', 'cs', 'lt', 'eq', 'mi', 'nr', 'es', 'ls', 'le']])
Function("xyc", 1, ["single", ['x', 'y']])
Function("ss", 2, ["split", 1, ['ss', None, 'su', 'uu']])
Function("ss1", 1, ["single", ['su', 'uu']])
Function("sign", 1, ["single", ['+', '-']])
Function("damo4_a",  1, ["single", ['x0', 'y0', 'x1', 'y1', 'x0', 'y0', 'x1', 'y1', 'x1', 'y1', 'x0', 'y0', 'y1', 'x0', 'y0', 'x1']])
Function("damo4_b", -1, ["single", ['x0', 'y0', 'x0', 'y0', 'y1', 'x0', 'y0', 'x1', 'x1', 'y1', 'x1', 'y1', 'x0', 'y0', 'x1', 'y1']])
Function("agu", 1, ["single", ['r', 'n']])
Function("damo1_a",  1, ["single", ['x0', 'y0', 'x1', 'y1', 'x0', 'y0', 'x1', 'y1']])
Function("damo1_b", -1, ["single", ['x0', 'y0', 'x0', 'y0', 'y1', 'x0', 'y0', 'x1']])
Function("damo2", 1, ["single", ['y1', 'x0', 'y0', 'x1']])
Function("qq2", 1, ["single", ['x0', 'y0', 'x1', 'y1']])  # 24-bit-immediate mpy/mac forms: QQ field = x0,y0,x1,y1

NormalRegs = ['a', 'a0', 'a1', 'a2', 'b', 'b0', 'b1', 'b2', 'x0', 'x1', 'y0', 'y1', 'a10', 'b10', 'ab', 'ba', 'x', 'y', 'ep', 'vba', 'sc', 'sz', 'sr', 'omr', 'sp', 'ssh', 'ssl', 'la', 'lc', 'mr', 'ccr', 'com', 'eom']
ArrayRegs = ['r', 'n', 'm']
IndirectRegs = ['(r)-n', '(r)+n', '(r)-', '(r)+', '(r)', '(r+n)', '-(r)']
DasmFlags = ['over', 'cond', 'out']

class Slot:
    def __init__(self, name, func):
        global functions
        if func not in functions:
            print("Unknown function %s" % func)
            sys.exit(1)
        self.name = name
        self.func = functions[func]
        self.params = []
        self.used = False

    def mark_used(self):
        self.used = True

    def add_param(self, p):
        self.params.append(p)

    def format(self):
        return self.func.format()

    def param(self):
        return self.func.param(self.params)

    def get_ftype(self):
        return self.func.get_ftype()

    def get_slot_count(self):
        return self.func.get_slot_count()

    def get_val_idxs_slotted(self, slot, idxs):
        return self.func.get_val_idxs_slotted(slot, self.params, idxs)

    def get_value_expression(self):
        return self.func.get_value_expression(self.params)

    def bit_field(self):
        return self.func.bit_field(self.params)

class Variant:
    def __init__(self, inst, cid, has_ex):
        self.inst = inst
        self.cid = cid
        self.slots = {}
        self.has_ex = has_ex

    def add_slot(self, s, value):
        self.slots[s.name] = value

    def create_name(self, segs):
        self.name = ''
        for s in segs:
            if type(s) == str:
                self.name += s
            else:
                if s.name in self.slots:
                    self.name += self.slots[s.name]
                else:
                    self.name += '[' + s.name + ']'

    def generate_code(self, f, post):
        """Prints the handler's C++; returns its micro-operations (a NativeMove)"""
        native = NativeMove()
        if self.inst.unhandled():
            if self.name != '':
                print('\t\tunhandled("%s");' % self.name, file=f)
        else:
            self.inst.source[SourceType.interp_post if post else SourceType.interp_pre].gen(f, self.slots, self.inst.slots, self.inst.mnemonic, native)
        return native

class MoveStatement:
    """A statement of a move, written in dsp563xx.lst as '@dst = src', '@rn v = pos, bits' (v is the
    address register number in BIT(opcode, pos, bits)) or '@use $s' (the slot is computed for its side
    effect alone).  The generator prints its C++ and NativeMove makes its micro-operations from this one
    description.  An operand is tmp1 or tmp2; memory, x:[addr], y:[addr], p:[addr] or $s:[addr] for the
    space slot s names; a register by name (ah is A through the limiter, x0, ...); or a slot, $s or
    $s:h, as destination $d:wh.  addr is $a, $a + $b, or rel(v, $o): R[v] plus $o, R unchanged."""
    REGS = ['x0', 'x1', 'y0', 'y1', 'a0', 'a1', 'b0', 'b1', 'ah', 'bh']
    SPACES = {'x': 'm_x', 'y': 'm_y', 'p': 'm_p'}

    def __init__(self, text):
        self.text = text
        if text.startswith('rn '):
            self.kind = 'rn'
            self.var, field = self.split(text[3:], ' = ')
            pos, bits = self.split(field, ', ')
            self.pos, self.bits = int(pos), int(bits)
        elif text.startswith('use '):
            self.kind, self.slot = 'use', self.slot_name(text[4:])
        else:
            dst, src = self.split(text, ' = ')
            self.kind, self.dst, self.src = 'move', self.operand(dst), self.operand(src)

    def bad(self):
        sys.exit('dsp563xx-make.py: unknown move statement @%s' % self.text)

    def split(self, text, sep):
        parts = text.split(sep)
        if len(parts) != 2:
            self.bad()
        return parts

    def slot_name(self, o):
        # $s or $s:mode
        name = o[1:].split(':')[0]
        if not o.startswith('$') or not name.isalnum() or o.count(':') > 1:
            self.bad()
        return o

    def operand(self, o):
        if o in ('tmp1', 'tmp2'):
            return ('tmp', int(o[3]))
        if ':[' in o and o.endswith(']'):
            space, address = o[:-1].split(':[', 1)
            if space not in self.SPACES:
                self.slot_name(space)
            return ('mem', space, self.address(address))
        if o in self.REGS:
            return ('reg', o)
        return ('slot', self.slot_name(o))

    def address(self, a):
        if a.startswith('rel(') and a.endswith(')'):
            v, o = self.split(a[4:-1], ', ')
            return ('rel', v, self.slot_name(o))
        if ' + ' in a:
            x, y = self.split(a, ' + ')
            return ('sum', self.slot_name(x), self.slot_name(y))
        return ('slot', self.slot_name(a))

    def space_cxx(self, space):
        return self.SPACES[space] if space in self.SPACES else space + ':m'

    def address_cxx(self, a):
        if a[0] == 'rel':
            return 'calc_add_r(%s, %s)' % (a[1], a[2])
        if a[0] == 'sum':
            return '%s + %s' % (a[1], a[2])
        return a[1]

    def value_cxx(self, o):
        if o[0] == 'tmp':
            return 'm_core->m_tmp%d' % o[1]
        if o[0] == 'mem':
            return '%s.read_dword(%s)' % (self.space_cxx(o[1]), self.address_cxx(o[2]))
        if o[0] == 'reg':
            return 'get_%s()' % o[1]
        return o[1]

    def cxx(self):
        """The statement as C++, with its slots still to expand"""
        if self.kind == 'rn':
            return 'int %s = BIT(opcode, %d, %d) & 7;' % (self.var, self.pos, self.bits)
        if self.kind == 'use':
            return '(void)(%s);' % self.slot
        d, v = self.dst, self.value_cxx(self.src)
        if d[0] == 'tmp':
            return 'm_core->m_tmp%d = %s;' % (d[1], v)
        if d[0] == 'mem':
            return '%s.write_dword(%s, %s);' % (self.space_cxx(d[1]), self.address_cxx(d[2]), v)
        if d[0] == 'reg':
            return 'set_%s(%s);' % (d[1], v)
        return '%s(%s);' % (d[1], v)

class Source:
    def __init__(self):
        self.text = []
        self.stmts = []
        self.slots = {}

    def empty(self):
        return len(self.text) == 0

    def parse(self, line):
        r = []
        isa = lambda c: (c >= 'a' and c <= 'z') or (c >= '0' and c <= '9')
        isp = lambda c: c == '+'
        pos = 0
        while True:
            spos = pos
            while pos != len(line) and line[pos] != '$':
                pos += 1
            if pos != spos:
                r.append(line[spos:pos])
            if pos == len(line):
                break
            pos += 1
            if pos == len(line):
                print("$ at end of line")
                sys.exit(1)
            if not (isa(line[pos]) or isp(line[pos])):
                print("Unexpected %c after $" % line[pos])
                sys.exit(1)
            spos = pos
            if isa(line[pos]):
                pos += 1
                while pos != len(line) and isa(line[pos]):
                    pos += 1
            else:
                pos += 1
            sname = line[spos:pos]
            smode = ''
            if pos != len(line) and line[pos] == ':':
                pos += 1
                spos = pos
                while pos != len(line) and isa(line[pos]):
                    pos += 1
                smode = line[spos:pos]
            if smode != '' and smode != 'w' and smode != 'm' and smode != '1' and smode != 'w1' and smode != 'h' and smode != 'wh' and smode != 'wb' and smode != 'l' and smode != 'wl':
                print("Unexpected slot mode %s" % smode)
                sys.exit(1)
            smode_id = SlotMode.memory if smode == 'm' else SlotMode.write if 'w' in smode else SlotMode.read
            schange_id = SlotChange.sel1 if '1' in smode else SlotChange.bus24 if 'h' in smode else SlotChange.bus8 if 'b' in smode else SlotChange.bus48 if 'l' in smode else SlotChange.none
            if sname not in self.slots:
                self.slots[sname] = [False]*3
            self.slots[sname][smode_id] = True
            sub = []
            if pos != len(line) and line[pos] == '(':
                pos += 1
                depth = 1
                spos = pos
                while pos != len(line) and depth != 0:
                    if line[pos] == '(':
                        depth += 1
                    if line[pos] == ')':
                        depth -= 1
                    pos += 1
                if depth != 0:
                    print("Unbalanced parenthesis")
                    sys.exit(1)
                sub = self.parse(line[spos:pos-1])
            r.append([sname, smode_id, schange_id, sub])
        return r

    def add(self, line):
        st = MoveStatement(line[1:]) if line.startswith('@') else None
        self.stmts.append(st)
        self.text.append(self.parse(st.cxx() if st else line))

    def expand(self, line, slots, islots, regs24=None):
        global NormalRegs
        s = ''
        if regs24 is None:
            regs24 = set()
        for e in line:
            if type(e) == str:
                s += e
                continue
            if e[1] == SlotMode.read:
                if e[0] in slots:
                    slot = slots[e[0]]
                    if slot == 'a' or slot == 'b':
                        if e[2] == SlotChange.sel1:
                            s += e[0] + '_1'
                        elif e[2] == SlotChange.bus24:
                            s += e[0] + '_h'
                        elif e[2] == SlotChange.bus48:
                            s += e[0] + '_l'
                        else:
                            s += e[0]
                    else:
                        if e[0] in islots and islots[e[0]].func.name == 'sign':
                            s += 'neg'
                        else:
                            s += e[0]
                else:
                    s += e[0]
            elif e[1] == SlotMode.memory:
                if e[0] not in slots:
                    print("uninstanciated slot (memory)", e)
                s += 'm_' + slots[e[0]]
            else:
                sub = self.expand(e[3], slots, islots, regs24)
                if e[0] in slots:
                    slot = slots[e[0]]
                    if slot in NormalRegs:
                        if slot == 'a' or slot == 'b':
                            if e[2] == SlotChange.sel1:
                                s += 'set_%s1(%s)' % (slot, sub)
                            elif e[2] == SlotChange.bus24:
                                s += 'set_%sh(%s)' % (slot, sub)
                            elif e[2] == SlotChange.bus8:
                                s += 'set_%sf(%s)' % (slot, sub)
                            elif e[2] == SlotChange.bus48:
                                s += 'set_%sl(%s)' % (slot, sub)
                            else:
                                # tfr 24bit-reg -> acc: sign-extend into a1/b1 field
                                if sub in regs24:
                                    s += 'set_%s(tfr56(%s))' % (slot, sub)
                                else:
                                    s += 'set_%s(%s)' % (slot, sub)
                        elif (slot == 'x0' or slot == 'x1' or slot == 'y0' or slot == 'y1') and e[2] == SlotChange.bus8:
                            s += 'set_%sf(%s)' % (slot, sub)
                        else:
                            s += 'set_%s(%s)' % (slot, sub)
                    elif slot in ArrayRegs:
                        si = islots[e[0]].get_value_expression() + ' & 7'
                        s += 'set_%s(%s, %s)' % (slot, si, sub)
                    else:
                        print("instanciated slot (write)", e, slot)
                else:
                    print("Write on uninstanciated slot %s" % e[0])
                    sys.exit(1)
        return s

    def ab_scan_gen(self, f, slot, inst, line, changes, native):
        for e in line:
            if type(e) == list and e[0] == slot and e[1] == SlotMode.read:
                if e[2] not in changes:
                    changes.append(e[2])
                    if e[2] == SlotChange.none:
                        print('\t\tu64 %s = get_%s();' % (slot, inst), file=f)
                        native.fail()
                    elif e[2] == SlotChange.sel1:
                        print('\t\tu32 %s_1 = get_%s1();' % (slot, inst), file=f)
                        native.reg(slot + '_1', inst + '1')
                    elif e[2] == SlotChange.bus24:
                        print('\t\tu32 %s_h = get_%sh();' % (slot, inst), file=f)
                        native.limit(slot + '_h', inst)
                    elif e[2] == SlotChange.bus48:
                        print('\t\tu64 %s_l = get_%sl();' % (slot, inst), file=f)
                        native.fail()
                    else:
                        print("unhandled SlotChange %d" % e[2])
                        native.fail()
            if type(e) == list:
                self.ab_scan_gen(f, slot, inst, e[3], changes, native)

    def gen_xy_address(self, f, slot, islots, native):
        # The addresses of a dual X:Y move, decoded when the instruction runs: one handler serves every
        # register and update mode.  Y's register is in the other bank than X's.
        sinfo = islots[slot]
        if sinfo.func.name == 'xyeax':
            rpos, rbits, mpos, xslot = sinfo.params[0], 3, sinfo.params[0] + 3, None
            print('\t\tint %s_r = BIT(opcode, %d, %d);' % (slot, rpos, rbits), file=f)
        else:
            mpos, rpos, rbits = sinfo.params[0], sinfo.params[1], 2
            xslot = [s for s in islots if islots[s].func.name == 'xyeax'][0]
            print('\t\t// rr selects R4-R7 when X uses R0-R3, and the reverse', file=f)
            print('\t\tint %s_r = BIT(opcode, %d, %d) + (%s_r >= 4 ? 0 : 4);' % (slot, rpos, rbits, xslot), file=f)
        print('\t\tu32 %s = get_r(%s_r);' % (slot, slot), file=f)
        print('\t\tswitch(BIT(opcode, %d, 2)) {' % mpos, file=f)
        print('\t\tcase 1: add_r(%s_r, m_core->m_n[%s_r]); break;' % (slot, slot), file=f)
        print('\t\tcase 2: add_r(%s_r, -1); break;' % slot, file=f)
        print('\t\tcase 3: add_r(%s_r, 1); break;' % slot, file=f)
        print('\t\t}', file=f)
        native.xy_address(slot, xslot, rpos, rbits, mpos)

    def gen(self, f, slots, islots, idstr='', native=None):
        if native is None:
            native = NativeMove()
        regs24 = set()
        xy_addresses = []
        for slot, sinfo in self.slots.items():
            if sinfo[SlotMode.read]:
                if slot in slots:
                    inst = slots[slot]
                    if islots[slot].func.name in ('xyeax', 'xyeay'):
                        xy_addresses.append(slot)
                    elif inst in NormalRegs:
                        if inst == 'a' or inst == 'b':
                            changes = []
                            for line in self.text:
                                self.ab_scan_gen(f, slot, inst, line, changes, native)
                        elif inst == 'a10' or inst == 'b10' or inst == 'ab' or inst == 'ba' or inst == 'x' or inst == 'y':
                            print('\t\tu64 %s = get_%s();' % (slot, inst), file=f)
                            native.fail()
                        else:
                            if inst in ('a2', 'b2'):
                                print('\t\tu32 %s = (u32)util::sext(get_%s(), 8);' % (slot, inst), file=f)
                                native.fail()
                            elif inst in ('x0', 'x1', 'y0', 'y1') and idstr in ('cmpu', 'cmpm'):
                                print('\t\tu64 %s = (u64)util::sext(get_%s(), 24) << 24;' % (slot, inst), file=f)
                                native.fail()
                            else:
                                print('\t\tu32 %s = get_%s();' % (slot, inst), file=f)
                                native.reg(slot, inst)
                            if inst in ('x0', 'x1', 'y0', 'y1'):
                                regs24.add(slot)
                    elif inst in ArrayRegs:
                        print('\t\tu32 %s = get_%s(%s & 7);' % (slot, inst, islots[slot].get_value_expression()), file=f)
                        native.array_reg(slot, inst, islots[slot].bit_field())
                    elif inst in IndirectRegs:
                        print('\t\tint %s_r = %s & 7;' % (slot, islots[slot].get_value_expression()), file=f)
                        native.ivar_reg(slot + '_r', islots[slot].bit_field())
                        is_lua = idstr == 'lua'
                        if inst == '(r)-n':
                            if is_lua:
                                print('\t\tu32 %s = calc_add_r(%s_r, -m_core->m_n[%s_r]);' % (slot, slot, slot), file=f)
                            else:
                                print('\t\tu32 %s = get_r(%s_r);' % (slot, slot), file=f)
                                print('\t\tadd_r(%s_r, -m_core->m_n[%s_r]);' % (slot, slot), file=f)
                        elif inst == '(r)+n':
                            if is_lua:
                                print('\t\tu32 %s = calc_add_r(%s_r, m_core->m_n[%s_r]);' % (slot, slot, slot), file=f)
                            else:
                                print('\t\tu32 %s = get_r(%s_r);' % (slot, slot), file=f)
                                print('\t\tadd_r(%s_r, m_core->m_n[%s_r]);' % (slot, slot), file=f)
                        elif inst == '(r)-':
                            if is_lua:
                                print('\t\tu32 %s = calc_add_r(%s_r, -1);' % (slot, slot), file=f)
                            else:
                                print('\t\tu32 %s = get_r(%s_r);' % (slot, slot), file=f)
                                print('\t\tadd_r(%s_r, -1);' % (slot), file=f)
                        elif inst == '(r)+':
                            if is_lua:
                                print('\t\tu32 %s = calc_add_r(%s_r, 1);' % (slot, slot), file=f)
                            else:
                                print('\t\tu32 %s = get_r(%s_r);' % (slot, slot), file=f)
                                print('\t\tadd_r(%s_r, 1);' % (slot), file=f)
                        elif inst == '(r)':
                            print('\t\tu32 %s = get_r(%s_r);' % (slot, slot), file=f)
                        elif inst == '(r+n)':
                            print('\t\tu32 %s = calc_add_r(%s_r, m_core->m_n[%s_r]);' % (slot, slot, slot), file=f)
                        elif inst == '-(r)':
                            if not is_lua:
                                print('\t\tadd_r(%s_r, -1);' % (slot), file=f)
                            print('\t\tu32 %s = get_r(%s_r);' % (slot, slot), file=f)
                        else:
                            print("Unimplemented IndirectRegs %s" % inst)
                            sys.exit(1)
                        native.indirect(slot, slot + '_r', inst, is_lua)
                    elif islots[slot].func.name == 'cc':
                        print('\t\tbool %s = test_%s();' % (slot, inst), file=f)
                        native.fail()
                    elif islots[slot].func.name == 'sign':
                        print('\t\tbool neg = %s;' % (1 if inst == '-' else 0), file=f)
                        native.fail()
                    else:
                        print("instanciated slot (read)", slot, inst)
                else:
                    print('\t\tu32 %s = %s;' % (slot, islots[slot].get_value_expression()), file=f)
                    native.value(slot, islots[slot])

        for slot in xy_addresses:
            self.gen_xy_address(f, slot, islots, native)

        # the variable a slot reference expands to
        name = lambda t: self.expand(Source().parse(t), slots, islots, regs24)
        for line, st in zip(self.text, self.stmts):
            s = self.expand(line, slots, islots, regs24)
            print('\t\t' + s, file=f)
            if st:
                native.move(st, slots, name)
            elif not s.startswith('//'):
                native.fail()

class Instruction:
    def __init__(self, idx, mode, head, ditable, dtable, citable, ctable):
        self.did = len(dtable)
        self.cid = len(ctable)
        dtable.append(self)
        self.mode = mode
        sidx = self.find_separator(head)
        self.idstr = head[:sidx].rstrip(' \t')
        self.mnemonic = self.idstr[6:].strip(' \t').split(' ')[0] if len(self.idstr) > 6 else self.idstr
        self.parse_slots(head, sidx+2)
        self.check_ex()
        self.fill_ditable(ditable, dtable, idx)
        self.parse_dasm(head[6:sidx].strip(' \t').rstrip(' \t'))
        self.fill_citable(citable, ctable, idx)
        self.source = [Source(), Source(), Source(), Source()]

    def unhandled(self):
        return self.source[SourceType.interp_pre].empty() and self.source[SourceType.interp_post].empty()

    def unhandled_drc(self):
        return self.source[SourceType.drc_pre].empty() and self.source[SourceType.drc_post].empty()

    def add(self, mode, line):
        self.source[mode].add(line)

    def find_separator(self, head):
        sidx = 6
        while sidx != len(head) and head[sidx:sidx+3] != ' - ' and head[sidx:] != ' -':
            sidx += 1
        if sidx == len(head):
            print("Missing '-' separator in instruction %s" % ll)
            sys.exit(1)
        return sidx

    def parse_slots(self, head, pos):
        self.slots = {}
        self.flags = []
        while pos != len(head):
            while pos != len(head) and head[pos] == ' ':
                pos += 1
            if pos == len(head):
                break
            sname = ''
            while pos != len(head) and head[pos] != ':' and head[pos] != '(' and head[pos] != ' ':
                sname += head[pos]
                pos += 1
            if pos == len(head) or head[pos] == ' ':
                if sname not in DasmFlags:
                    print("Unknown dasm flag %s" % sname)
                    sys.exit(1)
                self.flags.append(sname)
                continue
            if pos == len(head) or head[pos] != ':':
                print("Missing : after slot name %s [%s]" % (sname, head[0]))
                sys.exit(1)
            pos += 1
            fname = ''
            while pos != len(head) and head[pos] != '(':
                fname += head[pos]
                pos += 1
            if pos == len(head):
                print("Missing ( after function name %s [%s]" % (fname, head[0]))
                sys.exit(1)
            sinfo = Slot(sname, fname)
            pos += 1
            while True:
                while pos != len(head) and head[pos] == ' ':
                    pos += 1
                if pos != len(head) and head[pos] == ')':
                    pos += 1
                    break
                if pos == len(head):
                    break
                nb = ''
                while pos != len(head) and head[pos] != ',' and head[pos] != ')':
                    nb += head[pos]
                    pos += 1
                if nb == '':
                    print("Unexpected character in function parameters of %s [%s]" % (fname, head[0]))
                    sys.exit(1)
                sinfo.add_param(int(nb))
                while pos != len(head) and head[pos] == ' ':
                    pos += 1
                if pos != len(head) and head[pos] == ',':
                    pos += 1
                    continue
                if pos != len(head) and head[pos] != ')':
                    print("Unexpected character in function parameters of %s [%s]" % (fname, head[0]))
                    sys.exit(1)
                pos += 1
                break
            self.slots[sname] = sinfo

    def check_ex(self):
        self.has_ex = False
        for slot, sinfo in self.slots.items():
            if sinfo.func.has_ex:
                self.has_ex = True
                break

    def fill_ditable(self, ditable, dtable, idx):
        global functions
        shift = 8 if self.mode == IType.move else 0
        idxs = [idx << shift]
        idxc = None
        if idx == idxc:
            print('.'.join(["%06x" % _ for _ in idxs]), self.slots)
        for slot, sinfo in self.slots.items():
            idxs = sinfo.func.expand_idxs(sinfo.params, idxs)
            if idx==idxc:
                print(slot, sinfo.func.name, '.'.join(["%06x" % _ for _ in idxs]))
        if idx == idxc:
            print('.'.join(["%06x" % _ for _ in idxs]))
        for idx in idxs:
            idx2 = idx >> shift
            if ditable[idx2] != 0:
                print("Collision %06x [%s] [%s]" % (idx, self.idstr, dtable[ditable[idx2]].idstr))
                sys.exit(1)
            ditable[idx2] = self.did

    def parse_dasm(self, dasm):
        self.segs = []
        isa = lambda c: (c >= 'a' and c <= 'z') or (c >= '0' and c <= '9')
        isp = lambda c: c == '+'
        s = None
        p_is_a = False
        for i in range(len(dasm)):
            c = dasm[i]
            if isp(c):
                if s != None:
                    self.segs.append(s)
                s = None
                self.segs.append(c)
            elif isa(c):
                if s != None:
                    if p_is_a:
                        s += c
                    else:
                        self.segs.append(s)
                        p_is_a = True
                        s = c
                else:
                    p_is_a = True
                    s = c
            else:
                if s != None:
                    if not p_is_a:
                        s += c
                    else:
                        self.segs.append(s)
                        p_is_a = False
                        s = c
                else:
                    p_is_a = False
                    s = c
        if s != None:
            self.segs.append(s)
        if len(self.segs) > 0 and (self.segs[0][-2:] == 'cc' or self.segs[0][-2:] == 'ss'):
            self.segs.insert(1, self.segs[0][-2:])
            self.segs[0] = self.segs[0][:-2]
        for i in range(len(self.segs)):
            if self.segs[i] in self.slots:
                slot = self.slots[self.segs[i]]
                if slot.used:
                    print("%s: slot %s used twice" % (dasm, self.segs[i]))
                    sys.exit(1)
                slot.mark_used()
                self.segs[i] = slot
        for slot, sinfo in self.slots.items():
            if not sinfo.used:
                print("%s: slot %s not used" % (dasm, slot))
                sys.exit(1)

    def dasm_format(self):
        da = ''
        param = ''
        for s in self.segs:
            if type(s) == str:
                da += s
            else:
                fmt = s.format()
                if fmt == '%s$%x' and da[-1] == '+':
                    da = da[:-1]
                da += fmt
                param += s.param()
        if param:
            return 'util::string_format("' + da + '"' + param + ')'
        else:
            return '"' + da + '"'

    def fill_citable(self, citable, ctable, idx):
        slotorder = []
        has_ex = False
        for slot, sinfo in self.slots.items():
            if sinfo.func.has_ex:
                has_ex = True
            # single-alt/split-alt slots must be expanded last so their variant
            # bit (taken from other slots, e.g. acc for daos3) is already present
            # in idxs when get_val_idxs_slotted computes it
            alt = 1 if sinfo.func.values[0] in ('single-alt', 'split-alt') else 0
            slotorder.append([alt, sinfo.get_ftype(), sinfo])
        slotorder.sort(key=lambda s: (s[0], s[1]))
#        print("%s: %s" % (self.idstr, ' '.join([s[1].name+'.'+s[1].func.name+('.%d' % s[0]) for s in slotorder])))
        shift = 8 if self.mode == IType.move else 0
        indexes = [0]*len(slotorder)
        imax = []
        for s in slotorder:
            imax.append(s[2].get_slot_count())
        while True:
            idxs = [idx << shift]
            cid = len(ctable)
            vv = Variant(self, cid, has_ex)
            ctable.append(vv)
            for si in range(len(slotorder)):
                s = slotorder[si][2]
                entry, idxs = s.get_val_idxs_slotted(indexes[si], idxs)
                if entry != None:
                    vv.add_slot(s, entry)
            vv.create_name(self.segs)
#            print("%4d: %s %s" % (cid, vv.name, '.'.join(['%06x' % _ for _ in idxs])))
#            print("%4d: %s" % (cid, vv.name))
            for idxl in idxs:
                idx2 = idxl >> shift
                citable[idx2] = cid
            si = len(slotorder) - 1
            while si >= 0:
                indexes[si] += 1
                if indexes[si] < imax[si]:
                    break
                indexes[si] = 0
                si -= 1
            if si == -1:
                break

# the register state a handler names is in the structure m_core points to
STATE = ['m_ccr', 'm_emr', 'm_ifcc_ccr', 'm_mr', 'm_npc', 'm_pc', 'm_rep', 'm_skip', 'm_temp_lc', 'm_tmp1', 'm_tmp2', 'm_wait']

class ISA:
    def __init__(self):
        self.dipar = [0] * 0x100
        self.dipars = [ None ]
        self.dnpar = [0] * 0x1000000
        self.dnpars = [ None ]
        self.dmove = [0] * 0x10000
        self.dmoves = [ None ]
        self.cipar = [0] * 0x100
        self.cipars = [ None ]
        self.cnpar = [0] * 0x1000000
        self.cnpars = [ None ]
        self.cmove = [0] * 0x10000
        self.cmoves = [ None ]
        self.inst = None

    def load(self, fname):
        inst = None
        mode = None
        for l in open(fname, "rt"):
            ll = l.rstrip('\r\n \t')
            if len(ll) == 0 or ll[0] == '#':
                continue
            if ll[0] != ' ' and ll[0] != '\t':
                if ll[:4] == '....':
                    idx = int(ll[4:6], 16)
                    inst = Instruction(idx, IType.ipar, ll, self.dipar, self.dipars, self.cipar, self.cipars)
                elif ll[4:6] == '..':
                    idx = int(ll[0:4], 16)
                    inst = Instruction(idx, IType.move, ll, self.dmove, self.dmoves, self.cmove, self.cmoves)
                else:
                    idx = int(ll[:6], 16)
                    inst = Instruction(idx, IType.npar, ll, self.dnpar, self.dnpars, self.cnpar, self.cnpars)
                mode = SourceType.interp_pre
            else:
                ll = ll.lstrip(' \t')
                if ll[0] == '#':
                    continue
                if ll == '%p':
                    mode = SourceType.interp_post
                elif ll == '%d':
                    mode = SourceType.drc_pre
                elif ll == '%dp':
                    mode = SourceType.drc_post
                else:
                    for m in STATE:
                        ll = ll.replace(m, 'm_core->' + m)
                    inst.add(mode, ll)

    def coverage(self, array):
        r = 0
        i0 = 0
        i1 = 0
        for i in range(len(array)):
            if array[i] != 0:
                r += 1
                if i0 == 0:
                    i0 = i
                i1 = i
        return r / (len(array) if len(array) != 0x1000000 else 0x100000) * 100, i0, i1, r

    def dump(self):
        print("d ipar = %4d (%5.2f%%     %02x-    %02x %6x)" % (len(self.dipars), *self.coverage(self.dipar)))
        print("d npar = %4d (%5.2f%% %06x-%06x %6x)" % (len(self.dnpars), *self.coverage(self.dnpar)))
        print("d move = %4d (%5.2f%%   %04x-  %04x %6x)" % (len(self.dmoves), *self.coverage(self.dmove)))
        print("c ipar = %4d (%5.2f%%     %02x-    %02x %6x)" % (len(self.cipars), *self.coverage(self.cipar)))
        print("c npar = %4d (%5.2f%% %06x-%06x %6x)" % (len(self.cnpars), *self.coverage(self.cnpar)))
        print("c move = %4d (%5.2f%%   %04x-  %04x %6x)" % (len(self.cmoves), *self.coverage(self.cmove)))


    def check_move_npar_collisions(self):
        for i in range(0x1000000):
            if self.dnpar[i] != 0 and self.dmove[i >> 8] != 0:
                print("move/npar collision %06x [%s] [%s]" % (i, self.dmoves[self.dmove[i>>8]].idstr, self.dnpars[self.dnpar[i]]))
                sys.exit(1)

    def gen_index_array(self, f, array):
        for i in range(0, len(array), 32):
            s = '\t'
            for j in range(32):
                s += "%d," % array[i+j]
            print(s, file=f)

    def gen_flags_array(self, f, array):
        for i in range(0, 256, 16):
            s = '\t'
            for j in range(16):
                if i+j < len(array) and array[i+j] and len(array[i+j].flags) > 0:
                    s += '|'.join(['STEP_' + flag.upper() for flag in array[i+j].flags]) + ','
                else:
                    s += '0,'
            print(s, file=f)

    def gen_ex_array(self, f, insts):
        s = '\t'
        total = 64*((len(insts) + 63) // 64)
        for i in range(0, total, 64):
            v = 0
            if (i & 7) != 0:
                s += ' '
            for j in range(64):
                if i+j >= len(insts):
                    break
                if (i+j) and insts[i+j].has_ex:
                    v |= 1 << j
            s += '0x%016x' % v
            if total > 64:
                s += ','
            if (i & (7*64)) == (7*64):
                print(s, file=f)
                s = '\t'
        if len(s) > 1:
            print(s, file=f)

    def gen_dasm_switch(self, f, insts):
        for i in range(len(insts)):
            if insts[i] == None:
                print("\tcase %d: return \"\";" % i, file=f)
            else:
                print("\tcase %d: return %s;" % (i, insts[i].dasm_format()), file=f);

    def gen_disasm(self, fname):
        f = open(fname, "wt")
        print("// license:BSD-3-Clause", file=f)
        print("// copyright-holders:Olivier Galibert", file=f)
        print("", file=f)
        print("// Generated file, do not edit, run dsp563xx-make.py instead", file=f)
        print("", file=f)
        print("#include \"emu.h\"", file=f)
        print("#include \"dsp563xxd.h\"", file=f)
        print("", file=f)
        print("const u8 dsp563xx_disassembler::t_ipar[0x100] = {", file=f)
        self.gen_index_array(f, self.dipar)
        print("};", file=f)
        print("", file=f)
        print("const u8 dsp563xx_disassembler::t_move[0x10000] = {", file=f)
        self.gen_index_array(f, self.dmove)
        print("};", file=f)
        print("", file=f)
        print("const u8 dsp563xx_disassembler::t_npar[0x100000] = {", file=f)
        self.gen_index_array(f, self.dnpar[:0x100000])
        print("};", file=f)
        print("", file=f)
        print("const u64 dsp563xx_disassembler::t_move_ex =", file=f)
        self.gen_ex_array(f, self.dmoves)
        print(";", file=f)
        print("", file=f)
        print("const u64 dsp563xx_disassembler::t_npar_ex[%d] = {" % ((len(self.dnpars)+63)//64), file=f)
        self.gen_ex_array(f, self.dnpars)
        print("};", file=f)
        print("", file=f)
        print("const u32 dsp563xx_disassembler::t_npar_flags[0x100] = {", file=f)
        self.gen_flags_array(f, self.dnpars)
        print("};", file=f)
        print("", file=f)
        for _,ff in functions.items():
            if ff.need_array():
                ff.gen_array(f)
        print("", file=f)
        print("std::string dsp563xx_disassembler::disasm_ipar(u8 kipar, u32 opcode, u32 exv, u32 pc)", file=f)
        print("{", file=f)
        print("\tswitch(kipar) {", file=f)
        self.gen_dasm_switch(f, self.dipars)
        print("\t}", file=f)
        print("\tabort();", file=f)
        print("}", file=f)
        print("", file=f)
        print("std::string dsp563xx_disassembler::disasm_move(u8 kmove, u32 opcode, u32 exv, u32 pc)", file=f)
        print("{", file=f)
        print("\tswitch(kmove) {", file=f)
        self.gen_dasm_switch(f, self.dmoves)
        print("\t}", file=f)
        print("\tabort();", file=f)
        print("}", file=f)
        print("", file=f)
        print("std::string dsp563xx_disassembler::disasm_npar(u8 knpar, u32 opcode, u32 exv, u32 pc)", file=f)
        print("{", file=f)
        print("\tswitch(knpar) {", file=f)
        self.gen_dasm_switch(f, self.dnpars)
        print("\t}", file=f)
        print("\tabort();", file=f)
        print("}", file=f)

    def gen_itable(self, fname):
        f = open(fname, "wt")
        print("// license:BSD-3-Clause", file=f)
        print("// copyright-holders:Olivier Galibert", file=f)
        print("", file=f)
        print("// Generated file, do not edit, run dsp563xx-make.py instead", file=f)
        print("", file=f)
        print("#include \"emu.h\"", file=f)
        print("#include \"dsp563xx.h\"", file=f)
        print("", file=f)
        print("const u16 dsp563xx_device::t_ipar[0x100] = {", file=f)
        self.gen_index_array(f, self.cipar)
        print("};", file=f)
        print("", file=f)
        print("const u16 dsp563xx_device::t_move[0x10000] = {", file=f)
        self.gen_index_array(f, self.cmove)
        print("};", file=f)
        print("", file=f)
        print("const u16 dsp563xx_device::t_npar[0x100000] = {", file=f)
        self.gen_index_array(f, self.cnpar[:0x100000])
        print("};", file=f)
        print("", file=f)
        print("const u64 dsp563xx_device::t_move_ex[40] = {", file=f)
        self.gen_ex_array(f, self.cmoves)
        print("};", file=f)
        print("", file=f)
        print("const u64 dsp563xx_device::t_npar_ex[%d] = {" % ((len(self.cnpars)+63)//64), file=f)
        self.gen_ex_array(f, self.cnpars)
        print("};", file=f)

    # opcode bits that are the same in every opcode dispatching to each index
    def fixed_bits(self, table, count, shift, exclude=None):
        ands = [0xffffff] * count
        ors = [0] * count
        for i in range(len(table)):
            k = table[i]
            if k and (exclude is None or not exclude(i)):
                ands[k] &= i << shift
                ors[k] |= i << shift
        free = (1 << shift) - 1
        return [(~(a ^ o) & 0xffffff & ~free, a & ~free) for a, o in zip(ands, ors)]

    def gen_interp_functions(self, f, insts, post, name, params, fixed=None):
        import io
        table = []
        for i in range(len(insts)):
            body = ''
            if insts[i] != None:
                b = io.StringIO()
                insts[i].generate_code(b, post)
                body = b.getvalue()
            if body.strip() == '':
                table.append('nullptr')
                continue
            print('', file=f)
            print('template<> inline void dsp563xx_device::%s<%d>(%s) // %s' % (name, i, params, insts[i].name), file=f)
            print('{', file=f)
            if fixed and fixed[i][0] and 'opcode' in body:
                print('\topcode = (opcode & 0x%06x) | 0x%06x;' % (~fixed[i][0] & 0xffffff, fixed[i][1]), file=f)
            print(body.replace('\n\t\t', '\n\t')[1:] if body.startswith('\t\t') else body, end='', file=f)
            print('}', file=f)
            table.append('&dsp563xx_device::%s<%d>' % (name, i))
        print('', file=f)
        print('const dsp563xx_device::op_fn dsp563xx_device::t_%s[%d] = {' % (name, len(table)), file=f)
        for t in table:
            print('\t%s,' % t, file=f)
        print('};', file=f)
        # the recompiler's entry points to the same handlers
        caller = name.replace('op_', 'call_')
        print('', file=f)
        print('template<u16 K> void dsp563xx_device::%s(void *insn)' % caller, file=f)
        print('{', file=f)
        print('\tauto &i = *static_cast<dsp563xx_insn *>(insn);', file=f)
        print('\ti.cpu->%s<K>(i.opcode, i.exv);' % name, file=f)
        print('}', file=f)
        print('', file=f)
        print('const dsp563xx_device::call_fn dsp563xx_device::t_%s[%d] = {' % (caller, len(table)), file=f)
        for t in table:
            print('\t%s,' % (t if t == 'nullptr' else t.replace('::' + name + '<', '::' + caller + '<')), file=f)
        print('};', file=f)

    def gen_interp(self, fname):
        f = open(fname, "wt")
        print("// license:BSD-3-Clause", file=f)
        print("// copyright-holders:Olivier Galibert", file=f)
        print("", file=f)
        print("// Generated file, do not edit, run dsp563xx-make.py instead", file=f)
        print("", file=f)
        print("#include \"emu.h\"", file=f)
        print("#include \"dsp563xx.h\"", file=f)
        print("#include \"dsp563xx-native.h\"", file=f)
        mp = 'u32 opcode, u32 exv'
        self.gen_interp_functions(f, self.cipars, False, 'op_ipar', mp)
        fmove = self.fixed_bits(self.cmove, len(self.cmoves), 8)
        fnpar = self.fixed_bits(self.cnpar[:0x100000], len(self.cnpars), 0, lambda o: self.cmove[o >> 8] != 0)
        self.gen_interp_functions(f, self.cmoves, False, 'op_pre_move', mp, fmove)
        self.gen_interp_functions(f, self.cmoves, True, 'op_post_move', mp, fmove)
        self.gen_interp_functions(f, self.cnpars, False, 'op_npar', mp, fnpar)

        native = Native()
        native.gen_props(f, self.cipars, False, 'op_ipar')
        native.gen_props(f, self.cmoves, False, 'op_pre_move')
        native.gen_props(f, self.cmoves, True, 'op_post_move')
        native.gen_props(f, self.cnpars, False, 'op_npar')
        native.gen_alu(f, self.cipars, 'ipar')
        native.gen_alu(f, self.cnpars, 'npar')
        native.gen_uops(f, self.cmoves, False, 'pre_move')
        native.gen_uops(f, self.cmoves, True, 'post_move')
        native.gen_uops(f, self.cnpars, False, 'npar')
        native.check()
        native.gen_header('dsp563xx-native.h')

# What the recompiler (dsp563xxdrc.cpp) knows about each generated handler, written into the tables of
# dsp563xx-interp.cpp and the enumerations of dsp563xx-native.h:
#  - its properties: what the recompiler must handle around the call, from the state members its C++
#    names and the functions it calls, each listed with what it does (Native.MEMBERS, Native.CALLS)
#  - the ALU operations compiled natively, by mnemonic and operand registers (Native.alu())
#  - the parallel moves compiled natively, as micro-operations (NativeMove): Source.gen() reports the
#    addressing modes and register reads it prints, and the move's statements, written in dsp563xx.lst
#    as MoveStatements, give both the C++ and the micro-operations.  A move with any other statement
#    is called.

CXX_OPERATORS = ['<<=', '>>=', '->', '::', '==', '!=', '<=', '>=', '&&', '||', '<<', '>>', '++', '--',
                 '+=', '-=', '*=', '/=', '%=', '|=', '&=', '^=']

def cxx_tokens(text):
    """C++ text as a list of identifiers, numbers, string literals and operators, without comments"""
    tokens = []
    i = 0
    while i < len(text):
        c = text[i]
        if c.isspace():
            i += 1
        elif text.startswith('//', i):
            e = text.find('\n', i)
            i = len(text) if e < 0 else e
        elif text.startswith('/*', i):
            i = text.index('*/', i) + 2
        elif c.isalnum() or c == '_':
            e = i
            while e < len(text) and (text[e].isalnum() or text[e] == '_'):
                e += 1
            tokens.append(text[i:e])
            i = e
        elif c == '"':
            e = i + 1
            while text[e] != '"':
                e += 2 if text[e] == '\\' else 1
            tokens.append(text[i:e+1])
            i = e + 1
        else:
            op = next((o for o in CXX_OPERATORS if text.startswith(o, i)), c)
            tokens.append(op)
            i += len(op)
    return tokens

class NotNative(Exception):
    pass

def native_step(f):
    """A step of a NativeMove: nothing once the move is not native, and a statement outside the
    subset makes it not native"""
    def step(self, *args):
        if self.ok:
            try:
                f(self, *args)
            except NotNative:
                self.ok = False
    return step

class NativeMove:
    """The micro-operations (dsp563xx_native::uop) of one move handler, collected while Source.gen() prints
    its C++.  A slot is one of the UML integer registers I1 to I4, holding an address or a value; an
    ivar is a number known when compiling (a register number, an offset)."""
    SLOTS = 4  # I1 to I4: UOP_SLOTS in dsp563xx-native.h
    IVARS = 8  # UOP_IVARS in dsp563xx-native.h
    REGS = ['x0', 'x1', 'y0', 'y1', 'a0', 'a1', 'b0', 'b1']
    # the 7-bit (R+offset) offset UOP_OFFSET7 decodes: sda7(11, 6)
    OFFSET7 = ('sda7', [11, 6])

    def __init__(self):
        self.ok = True
        self.uops = []
        self.slots = {}
        self.ivars = {}

    def fail(self):
        self.ok = False

    def add(self, op, a=0, b=0, c=0, d=0):
        self.uops.append((op, a, b, c, d))

    def slot(self, var):
        if var not in self.slots:
            if len(self.slots) == self.SLOTS:
                raise NotNative
            self.slots[var] = len(self.slots) + 1
        return self.slots[var]

    def ivar(self, var):
        if var not in self.ivars:
            if len(self.ivars) == self.IVARS:
                raise NotNative
            self.ivars[var] = len(self.ivars)
        return self.ivars[var]

    def known(self, table, var):
        if var not in table:
            raise NotNative
        return table[var]

    def operand(self, reg):
        """The operand (dsp563xx_native::operand) of a register: ah and bh are the accumulators"""
        return Native.OPERANDS.index(reg[0] if reg in ('ah', 'bh') else reg)

    def get(self, var, reg):
        if reg in ('ah', 'bh'):
            self.add('LIMIT', self.slot(var), self.operand(reg))
        else:
            self.add('REG', self.slot(var), self.operand(reg))

    # what Source.gen() prints before the move's text

    @native_step
    def reg(self, var, reg):
        if reg not in self.REGS:
            raise NotNative
        self.get(var, reg)

    @native_step
    def limit(self, var, acc):
        self.get(var, acc + 'h')

    @native_step
    def array_reg(self, var, reg, field):
        if reg != 'r' or field is None:
            raise NotNative
        r = self.ivar('_rn')
        self.add('IVAR_REG', r, *field)
        self.add('GETR', self.slot(var), r)

    @native_step
    def ivar_reg(self, var, field):
        if field is None:
            raise NotNative
        self.add('IVAR_REG', self.ivar(var), *field)

    @native_step
    def indirect(self, var, rvar, mode, lua):
        r = self.known(self.ivars, rvar)
        update = {'(r)-n': 'SUB_N', '(r)+n': 'ADD_N', '(r)-': 'DEC', '(r)+': 'INC', '(r)': None, '-(r)': None}
        if mode not in update or (lua and mode != '(r)' and mode != '-(r)'):
            raise NotNative
        if mode == '-(r)' and not lua:
            self.add('UPDATE', r, Native.update('DEC'))
        self.add('GETR', self.slot(var), r)
        if update[mode]:
            self.add('UPDATE', r, Native.update(update[mode]))

    @native_step
    def value(self, var, sinfo):
        field = sinfo.bit_field()
        if field is not None:
            self.add('CONST', self.slot(var), *field)
        elif sinfo.func.is_extension():
            self.add('EXTENSION', self.slot(var))
        elif (sinfo.func.name, sinfo.params) == self.OFFSET7:
            self.add('OFFSET7', self.ivar(var))
        else:
            raise NotNative

    @native_step
    def xy_address(self, var, xvar, rpos, rbits, mpos):
        r = self.ivar(var + '_r')
        if xvar is None:
            self.add('IVAR', r, rpos, rbits)
        else:
            self.add('IVAR_OTHER_BANK', r, rpos, rbits, self.known(self.ivars, xvar + '_r'))
        self.add('GETR', self.slot(var), r)
        self.add('UPDATE_BY_MODE', r, mpos, 2)

    # the move's statements

    @native_step
    def move(self, st, slots, name):
        """The micro-operations of st, a MoveStatement; slots: the variant's slot instances; name(t):
        the variable slot reference t expands to"""
        if st.kind == 'use':
            return
        if st.kind == 'rn':
            self.add('IVAR_REG', self.ivar(st.var), st.pos, st.bits)
            return
        d, v = st.dst, st.src
        if d[0] == 'tmp':
            if v[0] == 'mem':
                self.read(d[1], v, slots, name)
            elif v[0] == 'reg':
                if v[1] not in self.REGS + ['ah', 'bh']:
                    raise NotNative
                var = 'tmp%d' % d[1]
                self.get(var, v[1])
                self.add('TMP', d[1], self.slots[var])
            elif v[0] == 'slot':
                self.add('TMP', d[1], self.known(self.slots, name(v[1])))
            else:
                raise NotNative
        elif d[0] == 'mem':
            space = self.space(d[1], slots)
            ea = self.address(d[2], name)
            if v[0] == 'tmp':
                self.add('WRITE_TMP', v[1], space, ea)
            elif v[0] == 'slot':
                self.add('WRITE', self.known(self.slots, name(v[1])), space, ea)
            else:
                raise NotNative
        else:
            reg = self.operand(d[1] if d[0] == 'reg' else self.written(d[1], slots))
            if v[0] == 'tmp':
                n = v[1]
            elif v[0] == 'mem':
                n = 1
                self.read(n, v, slots, name)
            else:
                raise NotNative
            self.add('SETR', reg, n)

    def written(self, t, slots):
        """The register a destination slot reference writes, if SETR can"""
        sname, mode = t[1:].split(':')
        reg = slots.get(sname)
        # as Source.expand() writes them: set_x0() unless a byte, set_ah() for bits 47-24
        if reg in ('x0', 'x1', 'y0', 'y1') and mode != 'wb':
            return reg
        if reg in ('a', 'b') and mode == 'wh':
            return reg + 'h'
        raise NotNative

    def space(self, space, slots):
        # X or Y: 0 or 1
        if space.startswith('$'):
            space = slots.get(space[1:])
        if space not in ('x', 'y'):
            raise NotNative
        return int(space == 'y')

    def read(self, n, v, slots, name):
        # tmp[n] = memory
        space = self.space(v[1], slots)
        ea = self.address(v[2], name)
        self.add('READ', n, space, ea)

    def address(self, a, name):
        """The slot holding a memory address: a value, the sum of two, or R plus an offset"""
        if a[0] == 'rel':
            r = self.known(self.ivars, a[1])
            o = self.known(self.ivars, name(a[2]))
            ea = self.slot('_ea')
            self.add('EA_OFFSET', ea, r, o)
            return ea
        x = self.known(self.slots, name(a[1]))
        if a[0] == 'sum':
            y = self.known(self.slots, name(a[2]))
            ea = self.slot('_ea')
            self.add('SUM', ea, x, y)
            return ea
        return x

class Native:
    # prop: what a handler does that the recompiler handles around its call
    PROPS = [
        'PROP_PC',   # reads the PC, which compiled code otherwise only has as a constant
        'PROP_NPC',  # sets the next PC: a change of flow
        'PROP_SKIP', # a conditional move: the ALU operation runs only if it does not set m_skip
        'PROP_REP',  # starts a REP, which the interpreter runs
        'PROP_WAIT', # WAIT, which the interpreter runs
        'PROP_MR',   # writes MR or EMR: the interrupt mask may drop, which lets an interrupt in
        'PROP_CCR',  # reads or writes CCR, or the modes the flags depend on: flags computed lazily must be in CCR first
    ]

    # The props of each state member a handler names; 'MR' is PROP_MR when the handler assigns it.
    # A member not listed stops the generator: list it with what it does.
    MEMBERS = {
        'm_pc': ['PROP_PC'], 'm_npc': ['PROP_NPC'], 'm_skip': ['PROP_SKIP'], 'm_rep': ['PROP_REP'],
        'm_wait': ['PROP_WAIT'], 'm_ccr': ['PROP_CCR'], 'm_mr': ['PROP_CCR', 'MR'], 'm_emr': ['PROP_CCR', 'MR'],
        'm_core': [], 'm_tmp1': [], 'm_tmp2': [], 'm_n': [], 'm_x': [], 'm_y': [], 'm_p': [],
        'm_temp_lc': [], 'm_ifcc_ccr': [],
    }

    # The props of each function a handler calls.  A function not listed stops the generator: list it
    # with what it does, through what it calls too.
    CALLS = {
        # C++ and MAME, and memory accesses
        'if': [], 'for': [], 'switch': [], 'u64': [], 'BIT': [], 'sext': [], 'read_dword': [], 'write_dword': [],
        # the flags
        'get_ccr': ['PROP_CCR'], 'set_ccr': ['PROP_CCR'], 'get_sr': ['PROP_CCR'], 'set_sr': ['PROP_CCR', 'PROP_MR'],
        'get_mr': ['PROP_CCR'], 'set_mr': ['PROP_CCR', 'PROP_MR'], 'set_emr': ['PROP_CCR', 'PROP_MR'],
        'update_eun56': ['PROP_CCR'],
        # the ALU helpers set the flags, and read the scaling mode
        'do_adc56': ['PROP_CCR'], 'do_add56': ['PROP_CCR'], 'do_asl56': ['PROP_CCR'], 'do_asr56': ['PROP_CCR'],
        'do_lsl24': ['PROP_CCR'], 'do_lsr24': ['PROP_CCR'], 'do_mpy56': ['PROP_CCR'], 'do_rnd56': ['PROP_CCR'],
        'do_rol24': ['PROP_CCR'], 'do_ror24': ['PROP_CCR'], 'do_sbc56': ['PROP_CCR'], 'do_sub56': ['PROP_CCR'],
        'do_tst56': ['PROP_CCR'],
        # the conditions read the flags
        'test_cc': ['PROP_CCR'], 'test_cs': ['PROP_CCR'], 'test_ec': ['PROP_CCR'], 'test_eq': ['PROP_CCR'],
        'test_es': ['PROP_CCR'], 'test_ge': ['PROP_CCR'], 'test_gt': ['PROP_CCR'], 'test_le': ['PROP_CCR'],
        'test_ls': ['PROP_CCR'], 'test_lt': ['PROP_CCR'], 'test_mi': ['PROP_CCR'], 'test_ne': ['PROP_CCR'],
        'test_nn': ['PROP_CCR'], 'test_nr': ['PROP_CCR'], 'test_pl': ['PROP_CCR'],
        # through the data shifter and limiter: L only ever gets set, which commutes with flags computed
        # lazily, and the scaling mode is not lazy
        'get_ah': [], 'get_bh': [], 'get_al': [], 'get_bl': [], 'get_ab': [], 'get_ba': [],
        # the other registers; set_m() and set_la() tell the recompiler themselves
        'get_a': [], 'get_a0': [], 'get_a1': [], 'get_a2': [], 'get_a10': [], 'get_b': [], 'get_b0': [],
        'get_b1': [], 'get_b2': [], 'get_b10': [], 'get_x': [], 'get_x0': [], 'get_x1': [], 'get_y': [],
        'get_y0': [], 'get_y1': [], 'get_r': [], 'get_n': [], 'get_m': [], 'get_ep': [], 'get_la': [],
        'get_lc': [], 'get_omr': [], 'get_com': [], 'get_eom': [], 'get_sc': [], 'get_sp': [], 'get_ssh': [],
        'get_ssl': [], 'get_sz': [], 'get_vba': [],
        'set_a': [], 'set_a0': [], 'set_a1': [], 'set_a2': [], 'set_a10': [], 'set_ab': [], 'set_af': [],
        'set_ah': [], 'set_al': [], 'set_b': [], 'set_b0': [], 'set_b1': [], 'set_b2': [], 'set_b10': [],
        'set_ba': [], 'set_bf': [], 'set_bh': [], 'set_bl': [], 'set_x': [], 'set_x0': [], 'set_x0f': [],
        'set_x1': [], 'set_x1f': [], 'set_y': [], 'set_y0': [], 'set_y0f': [], 'set_y1': [], 'set_y1f': [],
        'set_r': [], 'set_n': [], 'set_m': [], 'set_ep': [], 'set_la': [], 'set_lc': [], 'set_omr': [],
        'set_com': [], 'set_eom': [], 'set_sc': [], 'set_sp': [], 'set_ssh': [], 'set_ssl': [], 'set_sz': [],
        'set_vba': [], 'tfr56': [], 'add_r': [], 'calc_add_r': [], 'inc_sp': [], 'dec_sp': [],
    }

    # operand: the registers natively compiled code names; imm is the immediate of
    # mac/mpy #i, 0x800000 >> BIT(opcode, 8, 5)
    OPERANDS = ['x0', 'x1', 'y0', 'y1', 'a', 'b', 'x', 'y', 'imm', 'a0', 'a1', 'b0', 'b1']

    # alu_op
    ALU_OPS = ['none', 'mac', 'mpy', 'add', 'sub', 'tfr', 'tst', 'cmp', 'asr', 'abs', 'neg', 'maccr', 'mpyr']

    # uop_op, in order, with what the fields a, b, c and d mean.  A slot is one of
    # the UML integer registers I1 to I4, holding an address or a value; an ivar is a number known
    # when compiling (a register number, an offset); tmp is m_tmp1 or m_tmp2; space is 0 for X, 1
    # for Y
    UOPS = [
        ('END', 'end of the list'),
        ('IVAR', 'ivar[a] = BIT(opcode, b, c)'),
        ('IVAR_REG', 'ivar[a] = BIT(opcode, b, c) & 7: an address register number'),
        ('IVAR_OTHER_BANK', 'ivar[a] = BIT(opcode, b, c) + (ivar[d] >= 4 ? 0 : 4): the second address register of a dual X:Y move, in the other bank than ivar[d]'),
        ('GETR', 'slot[a] = R[ivar[b]]'),
        ('UPDATE_BY_MODE', 'R[ivar[a]] updated by the mode in BIT(opcode, b, c): 0 none, 1 +N, 2 -1, 3 +1'),
        ('UPDATE', 'R[ivar[a]] updated by b, a uop_update'),
        ('READ', 'tmp[a] = memory in space b at slot[c]'),
        ('EXTENSION', 'slot[a] = the extension word'),
        ('CONST', 'slot[a] = BIT(opcode, b, c)'),
        ('REG', 'slot[a] = register b: OPD_X0 to OPD_Y1, OPD_A0 to OPD_B1'),
        ('LIMIT', 'slot[a] = bits 47-24 of accumulator b (OPD_A or OPD_B) through the data shifter and limiter'),
        ('TMP', 'tmp[a] = slot[b]'),
        ('WRITE', 'memory in space b at slot[c] = slot[a]'),
        ('WRITE_TMP', 'memory in space b at slot[c] = tmp[a]'),
        ('SETR', 'register a (OPD_X0 to OPD_Y1, or OPD_A or OPD_B, bits 47-24, sign extended) = tmp[b]'),
        ('OFFSET7', 'ivar[a] = the 7-bit offset of (R+offset), sign extended'),
        ('EA_OFFSET', 'slot[a] = R[ivar[b]] + ivar[c], modulo M, R unchanged'),
        ('SUM', 'slot[a] = (slot[b] + slot[c]) & 0xffffff'),
    ]

    # uop_update
    UPDATES = [('INC', '+1'), ('DEC', '-1'), ('ADD_N', '+N'), ('SUB_N', '-N')]

    @staticmethod
    def update(name):
        return [u[0] for u in Native.UPDATES].index(name)

    # How many handlers are compiled natively.  A change to dsp563xx.lst that moves a handler out of
    # what the recompiler compiles natively changes these: update them once that is intended.
    COUNTS = {
        'ipar alu': 184,
        'npar alu': 64,
        'pre_move uops': 2194,
        'post_move uops': 1756,
        'npar uops': 92,
    }

    MULTIPLIES = ('mac', 'mpy', 'maccr', 'mpyr')
    REG24 = ('x0', 'x1', 'y0', 'y1')
    ACC = ('a', 'b')

    def __init__(self):
        self.counts = {k: 0 for k in self.COUNTS}

    def props(self, body, name):
        """The props of a handler, from the members it names and the functions it calls (MEMBERS, CALLS)"""
        t = cxx_tokens(body)
        p = set()
        for a, b in zip(t, t[1:] + [None]):
            if a in self.MEMBERS:
                for q in self.MEMBERS[a]:
                    if q != 'MR':
                        p.add(q)
                    elif b in ('=', '|=', '&=', '^='):
                        p.add('PROP_MR')
            elif a.startswith('m_'):
                sys.exit('dsp563xx-make.py: %s names %s: add it to Native.MEMBERS' % (name, a))
            elif b == '(' and (a[0].isalpha() or a[0] == '_'):
                if a not in self.CALLS:
                    sys.exit('dsp563xx-make.py: %s calls %s: add it to Native.CALLS' % (name, a))
                p.update(self.CALLS[a])
        return sum(1 << self.PROPS.index(q) for q in p)

    def operands(self, v):
        """The operands of variant v as the disassembler shows them: per operand, the list of its
        parts, a register name where the variant fixes it, the Slot otherwise, and any literal text"""
        ops = [[]]
        for s in v.inst.segs[1:]:
            if type(s) == Slot:
                ops[-1].append(v.slots.get(s.name, s))
            else:
                for k, piece in enumerate(s.split(',')):
                    if k:
                        ops.append([])
                    if piece.strip():
                        ops[-1].append(piece.strip())
        return ops

    def alu(self, v):
        """(op, s1, s2, d, negate) of the ALU operation compiled natively for variant v, or None"""
        mn = v.inst.mnemonic
        ops = self.operands(v)
        reg = lambda op, regs: op[0] if len(op) == 1 and op[0] in regs else None
        if mn in self.MULTIPLIES and len(ops) == 3 and len(ops[0]) == 2 and ops[0][0] in ('+', '-') and ops[0][1] in self.REG24:
            d = reg(ops[2], self.ACC)
            s2 = reg(ops[1], self.REG24)
            if s2 is None and len(ops[1]) == 2 and ops[1][0] == '#' and type(ops[1][1]) == Slot and (ops[1][1].func.name, ops[1][1].params) == ('imm5m', [8]):
                s2 = 'imm'
            if d and s2:
                return (mn, ops[0][1], s2, d, ops[0][0] == '-')
        if len(ops) == 2:
            d = reg(ops[1], self.ACC)
            s = reg(ops[0], self.REG24 + (('x', 'y', 'a', 'b') if mn in ('add', 'sub') else ('a', 'b')))
            if mn in ('add', 'sub', 'tfr', 'cmp') and d and s and s != d:
                return (mn, s, 'x0', d, False)
        if len(ops) == 1 and mn in ('tst', 'asr', 'abs', 'neg'):
            d = reg(ops[0], self.ACC)
            if d:
                return (mn, 'x0', 'x0', d, False)
        return None

    def gen_alu(self, f, insts, name):
        descs = []
        for i in range(len(insts)):
            d = self.alu(insts[i]) if insts[i] is not None else None
            if d:
                self.counts[name + ' alu'] += 1
            descs.append(d)
        print('', file=f)
        print('const dsp563xx_native::alu dsp563xx_native::op_%s_alu[%d] = {' % (name, len(descs)), file=f)
        line = []
        for i, d in enumerate(descs):
            if d:
                if line:
                    print('\t%s' % ' '.join(line), file=f)
                    line = []
                print('\t{ ALU_%s, OPD_%s, OPD_%s, OPD_%s, %s }, // %d: %s' % (d[0].upper(), d[1].upper(), d[2].upper(), d[3].upper(), 'true' if d[4] else 'false', i, insts[i].name), file=f)
            else:
                line.append('{},')
                if len(line) == 16:
                    print('\t%s' % ' '.join(line), file=f)
                    line = []
        if line:
            print('\t%s' % ' '.join(line), file=f)
        print('};', file=f)

    def gen_props(self, f, insts, post, name):
        import io
        props = []
        for i in range(len(insts)):
            body = ''
            if insts[i] != None:
                b = io.StringIO()
                insts[i].generate_code(b, post)
                body = b.getvalue()
            props.append(self.props(body, '%s<%d>' % (name, i)))
        print('', file=f)
        print('const u8 dsp563xx_native::%s_props[%d] = {' % (name, len(props)), file=f)
        for i in range(0, len(props), 32):
            print('\t%s' % ''.join('%d,' % p for p in props[i:i+32]), file=f)
        print('};', file=f)

    def format_uop(self, u):
        fields = [str(x) for x in u[1:]]
        if u[0] in ('REG', 'LIMIT'):
            fields[1] = 'OPD_' + self.OPERANDS[u[2]].upper()
        elif u[0] == 'SETR':
            fields[0] = 'OPD_' + self.OPERANDS[u[1]].upper()
        elif u[0] == 'UPDATE':
            fields[1] = 'UPDATE_' + self.UPDATES[u[2]][0]
        while fields and fields[-1] == '0':
            fields.pop()
        return '{ %s },' % ', '.join(['UOP_' + u[0]] + fields)

    def gen_uops(self, f, insts, post, name):
        import io
        index, lines, count = [], [], 1
        for i in range(len(insts)):
            uops = None
            if insts[i] != None and not insts[i].inst.unhandled():
                b = io.StringIO()
                native = insts[i].generate_code(b, post)
                if b.getvalue().strip() and native.ok:
                    uops = native.uops
            # an empty list for a handler that does nothing: nothing to call
            if uops is not None:
                self.counts[name + ' uops'] += 1
                index.append(count)
                count += len(uops) + 1
                lines.append('\t%s {}, // %d: %s' % (' '.join(self.format_uop(u) for u in uops), i, insts[i].name))
            else:
                index.append(0)
        print('', file=f)
        print('const u16 dsp563xx_native::op_%s_native[%d] = {' % (name, len(index)), file=f)
        for i in range(0, len(index), 16):
            print('\t%s' % ''.join('%d,' % p for p in index[i:i+16]), file=f)
        print('};', file=f)
        print('', file=f)
        print('const dsp563xx_native::uop dsp563xx_native::%s_uops[%d] = {' % (name, count), file=f)
        print('\t{},', file=f)
        for l in lines:
            print(l, file=f)
        print('};', file=f)

    def check(self):
        bad = [k for k in self.COUNTS if self.COUNTS[k] != self.counts[k]]
        if bad:
            sys.exit('dsp563xx-make.py: the recompiler compiles a different number of handlers natively than expected: %s; found %s' % (', '.join(bad), self.counts))

    def gen_header(self, fname):
        f = open(fname, "wt")
        print("// license:BSD-3-Clause", file=f)
        print("// copyright-holders:Olivier Galibert", file=f)
        print("", file=f)
        print("// Generated file, do not edit, run dsp563xx-make.py instead", file=f)
        print("", file=f)
        print("// What the recompiler knows about the handlers, from the tables in dsp563xx-interp.cpp", file=f)
        print("", file=f)
        print("#ifndef MAME_CPU_DSP563XX_DSP563XX_NATIVE_H", file=f)
        print("#define MAME_CPU_DSP563XX_DSP563XX_NATIVE_H", file=f)
        print("", file=f)
        print("#pragma once", file=f)
        print("", file=f)
        print("namespace dsp563xx_native {", file=f)
        print("", file=f)
        print("// the most slots (UML I1 to I4, numbered from 1) and integer variables one handler's micro-operations use", file=f)
        print("constexpr int UOP_SLOTS = %d;" % NativeMove.SLOTS, file=f)
        print("constexpr int UOP_IVARS = %d;" % NativeMove.IVARS, file=f)
        print("", file=f)
        print("// what a handler touches, that the recompiler handles around its call", file=f)
        print("enum prop : u8 {", file=f)
        for bit, name in enumerate(self.PROPS):
            print("\t%s = 0x%02x," % (name, 1 << bit), file=f)
        print("};", file=f)
        print("", file=f)
        print("// the registers natively compiled code names; OPD_IMM is the immediate of mac/mpy #i, 0x800000 >> BIT(opcode, 8, 5)", file=f)
        print("enum operand : u8 {", file=f)
        for o in self.OPERANDS:
            print("\tOPD_%s," % o.upper(), file=f)
        print("};", file=f)
        print("", file=f)
        print("// the ALU operations compiled natively", file=f)
        print("enum alu_op : u8 {", file=f)
        for o in self.ALU_OPS:
            print("\tALU_%s," % o.upper(), file=f)
        print("};", file=f)
        print("", file=f)
        print("// d = s1 * s2 (negated if negate) for the multiplications, d = d op s1 otherwise", file=f)
        print("struct alu {", file=f)
        print("\talu_op op;", file=f)
        print("\toperand s1, s2, d;", file=f)
        print("\tbool negate;", file=f)
        print("};", file=f)
        print("", file=f)
        print("// Parallel moves compiled natively, as micro-operations.  A slot is one of the UML integer registers", file=f)
        print("// I1 to I4, holding an address or a value; an ivar is a number known when compiling (a register", file=f)
        print("// number, an offset); tmp is m_tmp1 or m_tmp2; space is 0 for X, 1 for Y", file=f)
        print("enum uop_op : u8 {", file=f)
        for name, doc in self.UOPS:
            print("\tUOP_%s, // %s" % (name, doc), file=f)
        print("};", file=f)
        print("", file=f)
        print("struct uop {", file=f)
        print("\tuop_op op;", file=f)
        print("\tu8 a, b, c, d;", file=f)
        print("};", file=f)
        print("", file=f)
        print("// how UOP_UPDATE changes R", file=f)
        print("enum uop_update : u8 {", file=f)
        for name, doc in self.UPDATES:
            print("\tUPDATE_%s, // %s" % (name, doc), file=f)
        print("};", file=f)
        print("", file=f)
        print("// per handler: its prop bits, its natively compiled ALU operation, and the index of its", file=f)
        print("// micro-operations in the *_uops tables (0 for none)", file=f)
        print("extern const u8 op_ipar_props[], op_pre_move_props[], op_post_move_props[], op_npar_props[];", file=f)
        print("extern const alu op_ipar_alu[], op_npar_alu[];", file=f)
        print("extern const u16 op_pre_move_native[], op_post_move_native[], op_npar_native[];", file=f)
        print("extern const uop pre_move_uops[], post_move_uops[], npar_uops[];", file=f)
        print("", file=f)
        print("} // namespace dsp563xx_native", file=f)
        print("", file=f)
        print("#endif // MAME_CPU_DSP563XX_DSP563XX_NATIVE_H", file=f)

isa = ISA()
isa.load("dsp563xx.lst")
isa.check_move_npar_collisions()
isa.dump()

isa.gen_disasm("dsp563xxd-tables.cpp")
isa.gen_itable("dsp563xx-tables.cpp")
isa.gen_interp("dsp563xx-interp.cpp")
