// license:BSD-3-Clause
// copyright-holders:Olivier Galibert

// Generated file, do not edit, run dsp563xx-make.py instead

// What the recompiler knows about the handlers, from the tables in dsp563xx-interp.cpp

#ifndef MAME_CPU_DSP563XX_DSP563XX_NATIVE_H
#define MAME_CPU_DSP563XX_DSP563XX_NATIVE_H

#pragma once

namespace dsp563xx_native {

// the most slots (UML I1 to I4, numbered from 1) and integer variables one handler's micro-operations use
constexpr int UOP_SLOTS = 4;
constexpr int UOP_IVARS = 8;

// what a handler touches, that the recompiler handles around its call
enum prop : u8 {
	PROP_PC = 0x01,
	PROP_NPC = 0x02,
	PROP_SKIP = 0x04,
	PROP_REP = 0x08,
	PROP_WAIT = 0x10,
	PROP_MR = 0x20,
	PROP_CCR = 0x40,
};

// the registers natively compiled code names; OPD_IMM is the immediate of mac/mpy #i, 0x800000 >> BIT(opcode, 8, 5)
enum operand : u8 {
	OPD_X0,
	OPD_X1,
	OPD_Y0,
	OPD_Y1,
	OPD_A,
	OPD_B,
	OPD_X,
	OPD_Y,
	OPD_IMM,
	OPD_A0,
	OPD_A1,
	OPD_B0,
	OPD_B1,
};

// the ALU operations compiled natively
enum alu_op : u8 {
	ALU_NONE,
	ALU_MAC,
	ALU_MPY,
	ALU_ADD,
	ALU_SUB,
	ALU_TFR,
	ALU_TST,
	ALU_CMP,
	ALU_ASR,
	ALU_ABS,
	ALU_NEG,
	ALU_MACCR,
	ALU_MPYR,
};

// d = s1 * s2 (negated if negate) for the multiplications, d = d op s1 otherwise
struct alu {
	alu_op op;
	operand s1, s2, d;
	bool negate;
};

// Parallel moves compiled natively, as micro-operations.  A slot is one of the UML integer registers
// I1 to I4, holding an address or a value; an ivar is a number known when compiling (a register
// number, an offset); tmp is m_tmp1 or m_tmp2; space is 0 for X, 1 for Y
enum uop_op : u8 {
	UOP_END, // end of the list
	UOP_IVAR, // ivar[a] = BIT(opcode, b, c)
	UOP_IVAR_REG, // ivar[a] = BIT(opcode, b, c) & 7: an address register number
	UOP_IVAR_OTHER_BANK, // ivar[a] = BIT(opcode, b, c) + (ivar[d] >= 4 ? 0 : 4): the second address register of a dual X:Y move, in the other bank than ivar[d]
	UOP_GETR, // slot[a] = R[ivar[b]]
	UOP_UPDATE_BY_MODE, // R[ivar[a]] updated by the mode in BIT(opcode, b, c): 0 none, 1 +N, 2 -1, 3 +1
	UOP_UPDATE, // R[ivar[a]] updated by b, a uop_update
	UOP_READ, // tmp[a] = memory in space b at slot[c]
	UOP_EXTENSION, // slot[a] = the extension word
	UOP_CONST, // slot[a] = BIT(opcode, b, c)
	UOP_REG, // slot[a] = register b: OPD_X0 to OPD_Y1, OPD_A0 to OPD_B1
	UOP_LIMIT, // slot[a] = bits 47-24 of accumulator b (OPD_A or OPD_B) through the data shifter and limiter
	UOP_TMP, // tmp[a] = slot[b]
	UOP_WRITE, // memory in space b at slot[c] = slot[a]
	UOP_WRITE_TMP, // memory in space b at slot[c] = tmp[a]
	UOP_SETR, // register a (OPD_X0 to OPD_Y1, or OPD_A or OPD_B, bits 47-24, sign extended) = tmp[b]
	UOP_OFFSET7, // ivar[a] = the 7-bit offset of (R+offset), sign extended
	UOP_EA_OFFSET, // slot[a] = R[ivar[b]] + ivar[c], modulo M, R unchanged
	UOP_SUM, // slot[a] = (slot[b] + slot[c]) & 0xffffff
};

struct uop {
	uop_op op;
	u8 a, b, c, d;
};

// how UOP_UPDATE changes R
enum uop_update : u8 {
	UPDATE_INC, // +1
	UPDATE_DEC, // -1
	UPDATE_ADD_N, // +N
	UPDATE_SUB_N, // -N
};

// per handler: its prop bits, its natively compiled ALU operation, and the index of its
// micro-operations in the *_uops tables (0 for none)
extern const u8 op_ipar_props[], op_pre_move_props[], op_post_move_props[], op_npar_props[];
extern const alu op_ipar_alu[], op_npar_alu[];
extern const u16 op_pre_move_native[], op_post_move_native[], op_npar_native[];
extern const uop pre_move_uops[], post_move_uops[], npar_uops[];

} // namespace dsp563xx_native

#endif // MAME_CPU_DSP563XX_DSP563XX_NATIVE_H
