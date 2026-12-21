// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP 563xx recompiler
//
// Each instruction becomes calls to the interpreter's handlers, with only the checks they need
// around them.  Common ALU operations and parallel moves are compiled natively, from the
// descriptions dsp563xx-make.py generates (dsp563xx-native.h), their flags computed only when
// something reads them.  A write tap on program memory finds code that changes; it is compiled as it
// is and interpreted when it differs.  REP, WAIT and code outside plain memory run in the interpreter.

#include "emu.h"
#include "dsp563xxdrc.h"

#include "cpu/drcumlsh.h"

#include <algorithm>

using namespace uml;
using namespace dsp563xx_native;

namespace {

// the 56 bits of an accumulator
constexpr u64 MASK56 = 0xff'ffff'ffff'ffffU;

// the UML integer register a micro-operation slot lives in
parameter slot_reg(int n)
{
	return parameter::make_ireg(REG_I0 + n);
}

} // anonymous namespace

// Which flags compiled code has yet to compute from the last native ALU result
enum dsp563xx_recompiler::lazy_flags : u32 {
	FLAGS_DONE, // CCR is up to date
	FLAGS_MPY,  // E, U, N, Z, V and L, as do_mpy56()
	FLAGS_ADD,  // those and C, as do_add56()
	FLAGS_RND   // as do_rnd56()
};

// What compiled code keeps besides the registers, in the cache beside them
struct dsp563xx_recompiler::drc_state {
	// the run stops at the next check where the cycle count is at or below this
	int icount_floor;
	// nonzero: the cache is flushed before more code runs
	u32 flush;
	// the last native ALU result whose flags are not in CCR yet: the result, sign extended to 64 bits;
	// the carry of an addition, in bit 56; overflows past 56 bits since the flags were last computed,
	// in bit 56, for L
	u64 lazy_result, lazy_carry, lazy_limit;
	// a lazy_flags: code entered from elsewhere finds FLAGS_DONE
	u32 lazy_kind;
	// arguments and results of the C functions compiled code calls
	u32 address, value, arg0, arg1;
	// modulo addressing, per R: the modulo mask, M and M + 1 shifted into bits 31-8, and whether
	// M is anything but linear
	std::array<u32, 8> mod_mask, mod_m8, mod_size8, mod_on;
	// I1, kept while the modulo path needs it
	u32 spill;
	// the interrupt mask before an instruction that may lower it
	u32 irq_mask;
};

// Out-of-line code a block places after its end
enum dsp563xx_recompiler::cold_kind : u8 {
	COLD_MODULO,        // R updated in modulo or another non-linear mode
	COLD_EA_OFFSET,     // R plus an offset in a non-linear mode
	COLD_LIMIT,         // an accumulator through the limiter, when it may change it
	COLD_READ,          // a read outside the memory found when compiling
	COLD_WRITE,         // a write outside the memory found when compiling
	COLD_CODE_CHANGED,  // the instruction is not the one compiled: it is interpreted
	COLD_OUT_OF_CYCLES, // out of cycles, or asked to stop
	COLD_LOOP_LAST      // the last pass of a DO loop, or a forever loop
};

struct dsp563xx_recompiler::cold_path {
	cold_kind kind;
	uml::code_label entry, resume;
	offs_t pc;                 // COLD_CODE_CHANGED, COLD_OUT_OF_CYCLES: where to go on
	lazy_flags flags; // COLD_CODE_CHANGED, COLD_OUT_OF_CYCLES: flags pending there
	int reg;                   // COLD_MODULO, COLD_EA_OFFSET: R; COLD_LIMIT: the accumulator
	dsp563xx_native::uop_update update; // COLD_MODULO
	s32 offset;                // COLD_EA_OFFSET
	int slot;                  // COLD_EA_OFFSET, COLD_LIMIT: the UML register for the result
	int space;                 // COLD_READ, COLD_WRITE: 0 X, 1 Y
	uml::parameter address, value; // COLD_READ, COLD_WRITE
	int region;                // COLD_READ, COLD_WRITE: the host memory region tried first
	bool ranged;               // COLD_READ, COLD_WRITE: the inline path only covered memory around the predicted address
};

// An instruction as the recompiler sees it: its handlers, what they touch, and what is native
struct dsp563xx_recompiler::drc_insn {
	offs_t pc, next;
	u32 opcode;
	bool ex;
	// first is the pre-move or the non-parallel instruction
	dsp563xx_device::call_fn first, ipar, post;
	u8 props, first_props, ipar_props, post_props;
	// the ALU operation, natively compiled instead of ipar, or of first for a non-parallel one
	const dsp563xx_native::alu *alu;
	bool alu_replaces_first;
	// the micro-operations natively compiled instead of first and post, or nullptr
	const dsp563xx_native::uop *first_uops, *post_uops;
};

dsp563xx_recompiler::dsp563xx_recompiler(dsp563xx_device &cpu) :
	m_cpu(cpu),
	m_drcuml(std::make_unique<drcuml_state>(cpu, CACHE_SIZE)),
	m_entry(nullptr),
	m_nocode(nullptr),
	m_fast_entry(nullptr),
	m_fast_nocode(nullptr),
	m_insns_used(0),
	m_running(false),
	m_retap(true),
	m_tapping(false),
	m_regions{ 0, 0 },
	m_block(nullptr),
	m_next_label(1),
	m_flags(FLAGS_DONE)
{
	m_drcuml->initialize(drcuml_state::OPTION_NO_FPU, 2, 24, 0, MAX_SEQUENCE);
	// the registers move into the cache, where compiled code reaches them with short offsets
	m_core = m_cpu.m_core = m_drcuml->cache_alloc_near<dsp563xx_core_state>();
	m_state = m_drcuml->cache_alloc_near<drc_state>();
	// in the cache, within reach of the code that passes them
	m_insns = m_drcuml->cache_alloc<dsp563xx_insn []>(INSNS);
	m_compiled.assign(1 << 24, false);
	m_modified.assign(1 << 24, false);
	m_watched.assign(1 << 16, false);
	m_loop_ends.assign(1 << 24, false);
	m_cpu.m_x.set_watch_callback([this] (offs_t a, u32 data) { code_written(a, data, false); });
	m_cpu.m_y.set_watch_callback([this] (offs_t a, u32 data) { code_written(a, data, false); });
	for(dsp563xx_fast_space *fs : { &m_cpu.m_x, &m_cpu.m_y }) {
		u32 *read[2], *write[2];
		for(int i = 0; i != 2; i++) {
			read[i] = m_drcuml->cache_alloc<u32 []>(dsp563xx_fast_space::NATIVE_PAGES);
			write[i] = m_drcuml->cache_alloc<u32 []>(dsp563xx_fast_space::NATIVE_PAGES);
		}
		fs->native(&m_regions, read, write);
	}
	m_p_subscription = m_cpu.space(AS_PROGRAM).add_change_notifier([this] (read_or_write mode) { if(!m_tapping) { m_retap = true; map_changed(); } });
	// compiled code holds the X and Y memory it found
	m_x_subscription = m_cpu.space(AS_DATA).add_change_notifier([this] (read_or_write mode) { map_changed(); });
	m_y_subscription = m_cpu.space(AS_IO).add_change_notifier([this] (read_or_write mode) { map_changed(); });
	m_state->flush = 1;
}

dsp563xx_recompiler::~dsp563xx_recompiler()
{
}

void dsp563xx_recompiler::reset()
{
	m_state->flush = 1;
}

void dsp563xx_recompiler::post_load()
{
	m_state->flush = 1;
	loop_address_changed(m_core->m_la);
	for(int i = 0; i != 8; i++)
		modulo_changed(i);
}

void dsp563xx_recompiler::stop_soon()
{
	if(m_running)
		m_state->icount_floor = m_core->m_icount;
}

void dsp563xx_recompiler::modulo_changed(int index)
{
	u32 const m = m_core->m_m[index];
	m_state->mod_mask[index] = m_cpu.calc_modulo_mask(m);
	m_state->mod_m8[index] = m << 8;
	m_state->mod_size8[index] = (m + 1) << 8;
	m_state->mod_on[index] = (m & 0xffff) != 0xffff;
}

// LA names a new end of a DO loop: compile again, with the end of the loop
void dsp563xx_recompiler::loop_address_changed(offs_t address)
{
	if(m_loop_ends[address & 0xffffff])
		return;
	m_loop_ends[address & 0xffffff] = true;
	m_state->flush = 1;
	stop_soon();
}

void dsp563xx_recompiler::map_changed()
{
	m_watched.assign(1 << 16, false);
	m_state->flush = 1;
	stop_soon();
}

// A write that changes compiled code ends the run after the writing instruction; a partial write
// (from the debugger) counts as a change
void dsp563xx_recompiler::code_written(offs_t address, u32 data, bool partial)
{
	address &= 0xffffff;
	if(m_compiled[address] && !m_modified[address]) {
		u32 const *const p = m_cpu.m_p.direct(address);
		if(!partial && p && *p == data)
			return;
		m_modified[address] = true;
		m_state->flush = 1;
		stop_soon();
	}
}

// Memory installed in P after the tap replaces it there
void dsp563xx_recompiler::tap()
{
	m_tapping = true;
	m_p_tap.remove();
	m_p_tap = m_cpu.space(AS_PROGRAM).install_write_tap(0, 0xffffff, "dsp563xx_drc",
			[this] (offs_t offset, u32 &data, u32 mem_mask) { code_written(offset, data, mem_mask != 0xffffffff); });
	m_tapping = false;
	m_retap = false;
}

// X and Y writes reach code in memory that the program space shares with them
void dsp563xx_recompiler::mark_compiled(offs_t address)
{
	address &= 0xffffff;
	m_compiled[address] = true;
	offs_t const page = address >> 8;
	if(m_watched[page])
		return;
	m_watched[page] = true;
	void *const p = m_cpu.space(AS_PROGRAM).get_read_ptr(address);
	if(!p)
		return;
	// FIXME: X and Y writes to code are seen only where they map the same memory at the same address as P,
	// and writes by other bus masters straight into shared memory are not seen at all
	bool watched = false;
	if(m_cpu.space(AS_DATA).get_write_ptr(address) == p) {
		m_cpu.m_x.watch(address);
		watched = true;
	}
	if(m_cpu.space(AS_IO).get_write_ptr(address) == p) {
		m_cpu.m_y.watch(address);
		watched = true;
	}
	// code compiled before stores to this page directly
	if(watched) {
		m_state->flush = 1;
		stop_soon();
	}
}

// CCR from the last native result: E, U, N, Z, V and L, and C after an addition
void dsp563xx_recompiler::flags(bool carry)
{
	if(!m_state->lazy_kind)
		return;
	using cpu = dsp563xx_device;
	m_state->lazy_kind = FLAGS_DONE;
	u32 const f = m_cpu.flags56(m_state->lazy_result) | (BIT(m_state->lazy_limit, 56) ? cpu::CCR_L : 0) | ((carry && BIT(m_state->lazy_carry, 56)) ? cpu::CCR_C : 0);
	m_core->m_ccr = (m_core->m_ccr & ~(cpu::CCR_E | cpu::CCR_U | cpu::CCR_N | cpu::CCR_Z | cpu::CCR_V | (carry ? cpu::CCR_C : 0))) | f;
	m_state->lazy_limit = 0;
}

void dsp563xx_recompiler::c_flags_mpy(void *param)
{
	static_cast<dsp563xx_recompiler *>(param)->flags(false);
}

void dsp563xx_recompiler::c_flags_add(void *param)
{
	static_cast<dsp563xx_recompiler *>(param)->flags(true);
}

// After a rounding multiply: the flags do_rnd56() gives
void dsp563xx_recompiler::c_flags_rnd(void *param)
{
	dsp563xx_recompiler &drc = *static_cast<dsp563xx_recompiler *>(param);
	drc_state &s = *drc.m_state;
	if(!s.lazy_kind)
		return;
	using cpu = dsp563xx_device;
	s.lazy_kind = FLAGS_DONE;
	drc.m_core->m_ccr = (drc.m_core->m_ccr & ~(cpu::CCR_N | cpu::CCR_Z | cpu::CCR_V | cpu::CCR_E | cpu::CCR_U))
			| drc.m_cpu.rnd_flags56(s.lazy_result) | (BIT(s.lazy_limit, 56) ? cpu::CCR_L : 0);
	s.lazy_limit = 0;
}

template <int Space>
void dsp563xx_recompiler::c_read(void *param)
{
	dsp563xx_recompiler &drc = *static_cast<dsp563xx_recompiler *>(param);
	drc.m_state->value = (Space ? drc.m_cpu.m_y : drc.m_cpu.m_x).read_dword(drc.m_state->address);
}

template <int Space>
void dsp563xx_recompiler::c_write(void *param)
{
	dsp563xx_recompiler &drc = *static_cast<dsp563xx_recompiler *>(param);
	(Space ? drc.m_cpu.m_y : drc.m_cpu.m_x).write_dword(drc.m_state->address, drc.m_state->value);
}

void dsp563xx_recompiler::c_add_r(void *param)
{
	dsp563xx_recompiler &drc = *static_cast<dsp563xx_recompiler *>(param);
	drc.m_cpu.add_r(drc.m_state->arg0, s32(drc.m_state->arg1));
}

void dsp563xx_recompiler::c_calc_add_r(void *param)
{
	dsp563xx_recompiler &drc = *static_cast<dsp563xx_recompiler *>(param);
	drc.m_state->value = drc.m_cpu.calc_add_r(drc.m_state->arg0, s32(drc.m_state->arg1));
}

template <int Acc>
void dsp563xx_recompiler::c_limit(void *param)
{
	dsp563xx_recompiler &drc = *static_cast<dsp563xx_recompiler *>(param);
	drc.m_state->value = Acc ? drc.m_cpu.get_bh() : drc.m_cpu.get_ah();
}

void dsp563xx_recompiler::c_interpret(void *param)
{
	dsp563xx_recompiler &drc = *static_cast<dsp563xx_recompiler *>(param);
	u32 const mask = drc.m_core->m_mr & 3;
	drc.m_cpu.interpret_one();
	// a lower interrupt mask: back to run(), which looks for interrupts
	if((drc.m_core->m_mr & 3) < mask)
		drc.stop_soon();
}

void dsp563xx_recompiler::c_interrupt_flow(void *param)
{
	dsp563xx_recompiler &drc = *static_cast<dsp563xx_recompiler *>(param);
	if(drc.m_core->m_irq_fast && !drc.m_core->m_rep)
		drc.m_cpu.interrupt_flow();
}

void dsp563xx_recompiler::c_loop_end(void *param)
{
	static_cast<dsp563xx_recompiler *>(param)->m_cpu.loop_end();
}

void dsp563xx_recompiler::decode(drc_insn &insn, offs_t pc, u32 opcode)
{
	u16 kmove, knpar, kipar;
	m_cpu.decode_keys(opcode, kmove, knpar, kipar);
	insn.pc = pc;
	insn.opcode = opcode;
	insn.ex = dsp563xx_device::has_ex(kmove, knpar);
	insn.next = (pc + (insn.ex ? 2 : 1)) & 0xffffff;
	insn.first = kmove ? dsp563xx_device::t_call_pre_move[kmove] : dsp563xx_device::t_call_npar[knpar];
	insn.ipar = dsp563xx_device::t_call_ipar[kipar];
	insn.post = dsp563xx_device::t_call_post_move[kmove];
	insn.first_props = kmove ? op_pre_move_props[kmove] : op_npar_props[knpar];
	insn.ipar_props = op_ipar_props[kipar];
	insn.post_props = op_post_move_props[kmove];
	insn.props = insn.first_props | insn.ipar_props | insn.post_props;
	// a conditional move may skip the ALU operation, so that one stays a call
	const alu &op = knpar ? op_npar_alu[knpar] : op_ipar_alu[kipar];
	insn.alu = op.op != ALU_NONE && !(insn.props & PROP_SKIP) ? &op : nullptr;
	insn.alu_replaces_first = knpar && op.op != ALU_NONE;
	u16 const first_uops = kmove ? op_pre_move_native[kmove] : op_npar_native[knpar];
	u16 const post_uops = op_post_move_native[kmove];
	insn.first_uops = !first_uops ? nullptr : kmove ? &pre_move_uops[first_uops] : &npar_uops[first_uops];
	insn.post_uops = post_uops ? &post_move_uops[post_uops] : nullptr;
}

void dsp563xx_recompiler::alloc_handle(code_handle *&handle, const char *name)
{
	if(!handle)
		handle = m_drcuml->handle_alloc(name);
}

// An exit taking the program counter as the exception parameter
void dsp563xx_recompiler::emit_exit_stub(code_handle &handle, int code)
{
	drcuml_block &block = *m_block;
	UML_HANDLE(block, handle);
	UML_GETEXP(block, I0);
	UML_MOV(block, mem(&m_core->m_pc), I0);
	UML_EXIT(block, code);
}

void dsp563xx_recompiler::flush()
{
	if(m_retap)
		tap();
	m_drcuml->reset();
	m_insns_used = 0;
	m_compiled.assign(1 << 24, false);

	alloc_handle(m_entry, "entry");
	alloc_handle(m_nocode, "nocode");
	alloc_handle(m_fast_entry, "fast_entry");
	alloc_handle(m_fast_nocode, "fast_nocode");

	m_block = &m_drcuml->begin_block(64);
	drcuml_block &block = *m_block;

	UML_HANDLE(block, *m_entry);
	UML_MOV(block, I0, mem(&m_core->m_pc));
	UML_HASHJMP(block, 0, I0, *m_nocode);

	// a fast interrupt's words are compiled apart, in mode 1
	UML_HANDLE(block, *m_fast_entry);
	UML_MOV(block, I0, mem(&m_core->m_pc));
	UML_HASHJMP(block, 1, I0, *m_fast_nocode);

	emit_exit_stub(*m_nocode, EXECUTE_MISSING_CODE);
	emit_exit_stub(*m_fast_nocode, EXECUTE_MISSING_FAST);

	block.end();
}

// Puts pending flags in CCR, if flags says some are pending
void dsp563xx_recompiler::emit_settle_flags(lazy_flags &flags)
{
	drcuml_block &block = *m_block;
	if(flags != FLAGS_DONE)
		UML_CALLC(block, flags == FLAGS_ADD ? c_flags_add : flags == FLAGS_RND ? c_flags_rnd : c_flags_mpy, this);
	flags = FLAGS_DONE;
}

// Before an operation that sets every flag but C and L: C from a pending addition goes to CCR on its
// own, L stays pending
void dsp563xx_recompiler::emit_keep_carry()
{
	if(m_flags != FLAGS_ADD)
		return;
	drcuml_block &block = *m_block;
	code_label const skip = new_label();
	UML_CMP(block, mem(&m_state->lazy_kind), FLAGS_ADD);
	UML_JMPc(block, COND_NE, skip);
	UML_DBFXU(block, I0, mem(&m_state->lazy_carry), 56, 1);
	UML_LOAD(block, I2, &m_core->m_ccr, 0, SIZE_BYTE, SCALE_x1);
	UML_AND(block, I2, I2, ~u32(dsp563xx_device::CCR_C) & 0xff);
	UML_OR(block, I2, I2, I0);
	UML_STORE(block, &m_core->m_ccr, 0, I2, SIZE_BYTE, SCALE_x1);
	UML_LABEL(block, skip);
	m_flags = FLAGS_DONE;
}

// dst = the 24-bit register reg (OPD_X0 to OPD_Y1), sign extended and shifted left by shift
void dsp563xx_recompiler::emit_load24(parameter dst, int reg, int shift)
{
	drcuml_block &block = *m_block;
	u32 *const xy[4] = { &m_core->m_x0, &m_core->m_x1, &m_core->m_y0, &m_core->m_y1 };
	UML_DLOAD(block, dst, xy[reg], 0, SIZE_DWORD, SCALE_x4);
	UML_DBFXS(block, dst, dst, 0, 24);
	if(shift)
		UML_DSHL(block, dst, dst, shift);
}

// dst = the 56-bit accumulator, sign extended
void dsp563xx_recompiler::emit_load56(parameter dst, u64 *acc)
{
	drcuml_block &block = *m_block;
	UML_DBFXS(block, dst, mem(acc), 0, 56);
}

void dsp563xx_recompiler::emit_alu(const dsp563xx_native::alu &alu, u32 opcode)
{
	switch(alu.op) {
	case ALU_MAC: case ALU_MPY: emit_multiply(alu, opcode); break;
	case ALU_ADD: case ALU_SUB: case ALU_CMP: emit_add(alu); break;
	case ALU_ASR: emit_asr(alu); break;
	case ALU_ABS: case ALU_NEG: emit_abs_neg(alu); break;
	case ALU_MACCR: case ALU_MPYR: emit_round_multiply(alu, opcode); break;
	case ALU_TFR: emit_tfr(alu); break;
	case ALU_TST: emit_tst(alu); break;
	case ALU_NONE: break;
	}
}

// mac, mpy: d = (d +) s1 * s2, flags left pending
void dsp563xx_recompiler::emit_multiply(const dsp563xx_native::alu &alu, u32 opcode)
{
	drcuml_block &block = *m_block;
	u64 *const d = alu.d == OPD_A ? &m_core->m_a : &m_core->m_b;
	emit_keep_carry();
	emit_load24(I1, alu.s1, 8);
	if(alu.s2 == OPD_IMM) {
		UML_DMULSLW(block, I1, I1, u64(s64(util::sext(0x800000 >> BIT(opcode, 8, 5), 24)) << 8));
	} else {
		emit_load24(I2, alu.s2, 8);
		UML_DMULSLW(block, I1, I1, I2);
	}
	UML_DSAR(block, I1, I1, 15);
	if(alu.negate)
		UML_DSUB(block, I1, 0, I1);
	if(alu.op == ALU_MAC) {
		emit_load56(I2, d);
		UML_DADD(block, I1, I1, I2);
		UML_DSHL(block, I2, I1, 1);
		UML_DXOR(block, I2, I2, I1);
		UML_DOR(block, mem(&m_state->lazy_limit), mem(&m_state->lazy_limit), I2);
	}
	UML_DMOV(block, mem(&m_state->lazy_result), I1);
	UML_DAND(block, mem(d), I1, MASK56);
	UML_MOV(block, mem(&m_state->lazy_kind), FLAGS_MPY);
	m_flags = FLAGS_MPY;
}

// add, sub, cmp: d = d +/- s1 (cmp keeps d), flags left pending
void dsp563xx_recompiler::emit_add(const dsp563xx_native::alu &alu)
{
	drcuml_block &block = *m_block;
	u64 *const d = alu.d == OPD_A ? &m_core->m_a : &m_core->m_b;
	if(alu.s1 <= OPD_Y1) {
		emit_load24(I1, alu.s1, 24);
	} else if(alu.s1 == OPD_A || alu.s1 == OPD_B) {
		emit_load56(I1, alu.s1 == OPD_A ? &m_core->m_a : &m_core->m_b);
	} else {
		// X or Y: the 48-bit pair
		emit_load24(I1, alu.s1 == OPD_X ? OPD_X1 : OPD_Y1, 24);
		UML_DLOAD(block, I2, alu.s1 == OPD_X ? &m_core->m_x0 : &m_core->m_y0, 0, SIZE_DWORD, SCALE_x4);
		UML_DOR(block, I1, I1, I2);
	}
	bool const add = alu.op == ALU_ADD;
	// the carry from the unsigned 56-bit sum
	UML_DMOV(block, I3, mem(d));
	UML_DAND(block, I2, I1, MASK56);
	if(add)
		UML_DADD(block, mem(&m_state->lazy_carry), I3, I2);
	else
		UML_DSUB(block, mem(&m_state->lazy_carry), I3, I2);
	UML_DBFXS(block, I3, I3, 0, 56);
	if(add)
		UML_DADD(block, I1, I3, I1);
	else
		UML_DSUB(block, I1, I3, I1);
	UML_DSHL(block, I2, I1, 1);
	UML_DXOR(block, I2, I2, I1);
	UML_DOR(block, mem(&m_state->lazy_limit), mem(&m_state->lazy_limit), I2);
	UML_DMOV(block, mem(&m_state->lazy_result), I1);
	if(alu.op != ALU_CMP)
		UML_DAND(block, mem(d), I1, MASK56);
	UML_MOV(block, mem(&m_state->lazy_kind), FLAGS_ADD);
	m_flags = FLAGS_ADD;
}

// asr: d sign extended from bit 55, or 39 in sixteen-bit arithmetic, then shifted right; the bit
// shifted out is the carry
void dsp563xx_recompiler::emit_asr(const dsp563xx_native::alu &alu)
{
	drcuml_block &block = *m_block;
	u64 *const d = alu.d == OPD_A ? &m_core->m_a : &m_core->m_b;
	UML_LOAD(block, I2, &m_core->m_emr, 0, SIZE_BYTE, SCALE_x1);
	UML_AND(block, I2, I2, dsp563xx_device::EMR_SA);
	UML_SHL(block, I2, I2, 3);
	UML_ADD(block, I2, I2, 8);
	UML_DMOV(block, I1, mem(d));
	UML_DSHL(block, I1, I1, I2);
	UML_DSAR(block, I1, I1, I2);
	UML_DSHL(block, mem(&m_state->lazy_carry), I1, 56);
	UML_DSAR(block, I1, I1, 1);
	UML_DMOV(block, mem(&m_state->lazy_result), I1);
	UML_DAND(block, mem(d), I1, MASK56);
	UML_MOV(block, mem(&m_state->lazy_kind), FLAGS_ADD);
	m_flags = FLAGS_ADD;
}

// abs, neg, flags left pending
void dsp563xx_recompiler::emit_abs_neg(const dsp563xx_native::alu &alu)
{
	drcuml_block &block = *m_block;
	u64 *const d = alu.d == OPD_A ? &m_core->m_a : &m_core->m_b;
	emit_keep_carry();
	emit_load56(I1, d);
	if(alu.op == ALU_ABS) {
		UML_DSAR(block, I2, I1, 63);
		UML_DXOR(block, I1, I1, I2);
		UML_DSUB(block, I1, I1, I2);
	} else {
		UML_DSUB(block, I1, 0, I1);
	}
	UML_DSHL(block, I2, I1, 1);
	UML_DXOR(block, I2, I2, I1);
	UML_DOR(block, mem(&m_state->lazy_limit), mem(&m_state->lazy_limit), I2);
	UML_DMOV(block, mem(&m_state->lazy_result), I1);
	UML_DAND(block, mem(d), I1, MASK56);
	UML_MOV(block, mem(&m_state->lazy_kind), FLAGS_MPY);
	m_flags = FLAGS_MPY;
}

// maccr, mpyr: d = round((d +) s1 * s2), as do_rnd56(), flags left pending
void dsp563xx_recompiler::emit_round_multiply(const dsp563xx_native::alu &alu, u32 opcode)
{
	drcuml_block &block = *m_block;
	u64 *const d = alu.d == OPD_A ? &m_core->m_a : &m_core->m_b;
	emit_keep_carry();
	emit_load24(I1, alu.s1, 8);
	if(alu.s2 == OPD_IMM) {
		UML_DMULSLW(block, I1, I1, u64(s64(util::sext(0x800000 >> BIT(opcode, 8, 5), 24)) << 8));
	} else {
		emit_load24(I2, alu.s2, 8);
		UML_DMULSLW(block, I1, I1, I2);
	}
	UML_DSAR(block, I1, I1, 15);
	if(alu.negate)
		UML_DSUB(block, I1, 0, I1);
	if(alu.op == ALU_MACCR) {
		emit_load56(I2, d);
		UML_DADD(block, I1, I1, I2);
	}
	// rounding at bit 23, 22 when scaling up (S1), 24 when scaling down (S0)
	UML_LOAD(block, I3, &m_core->m_mr, 0, SIZE_BYTE, SCALE_x1);
	UML_SHR(block, I2, I3, 2);
	UML_BFXU(block, I3, I3, 3, 1);
	UML_XOR(block, I0, I3, 1);
	UML_AND(block, I2, I2, I0);
	UML_DSHL(block, I0, 0x800000, I2);
	UML_DSHR(block, I0, I0, I3);
	UML_DADD(block, I1, I1, I0);
	UML_DAND(block, I1, I1, MASK56);
	UML_DSHL(block, I2, I0, 1);
	UML_DSUB(block, I2, I2, 1);
	// convergent rounding unless RM: a tie rounds to even
	code_label const rounded = new_label();
	UML_LOAD(block, I3, &m_core->m_emr, 0, SIZE_BYTE, SCALE_x1);
	UML_TEST(block, I3, dsp563xx_device::EMR_RM);
	UML_JMPc(block, COND_NZ, rounded);
	UML_DTEST(block, I1, I2);
	UML_JMPc(block, COND_NZ, rounded);
	UML_DSHL(block, I3, I0, 1);
	UML_DXOR(block, I3, I3, ~u64(0));
	UML_DAND(block, I1, I1, I3);
	UML_LABEL(block, rounded);
	UML_DXOR(block, I2, I2, ~u64(0));
	UML_DAND(block, I1, I1, I2);
	UML_DMOV(block, mem(&m_state->lazy_result), I1);
	UML_DMOV(block, mem(d), I1);
	UML_MOV(block, mem(&m_state->lazy_kind), FLAGS_RND);
	m_flags = FLAGS_RND;
}

// tfr: d = s1, flags unchanged
void dsp563xx_recompiler::emit_tfr(const dsp563xx_native::alu &alu)
{
	drcuml_block &block = *m_block;
	u64 *const d = alu.d == OPD_A ? &m_core->m_a : &m_core->m_b;
	if(alu.s1 <= OPD_Y1) {
		emit_load24(I1, alu.s1, 24);
		UML_DAND(block, mem(d), I1, MASK56);
	} else {
		UML_DMOV(block, mem(d), mem(alu.s1 == OPD_A ? &m_core->m_a : &m_core->m_b));
	}
}

// tst: flags from d, left pending
void dsp563xx_recompiler::emit_tst(const dsp563xx_native::alu &alu)
{
	drcuml_block &block = *m_block;
	emit_keep_carry();
	emit_load56(I1, alu.d == OPD_A ? &m_core->m_a : &m_core->m_b);
	UML_DMOV(block, mem(&m_state->lazy_result), I1);
	UML_MOV(block, mem(&m_state->lazy_kind), FLAGS_MPY);
	m_flags = FLAGS_MPY;
}

// dst = R[r] changed by update, not wrapped
void dsp563xx_recompiler::emit_add_delta(parameter dst, int r, uop_update update)
{
	drcuml_block &block = *m_block;
	UML_MOV(block, dst, mem(&m_core->m_r[r]));
	switch(update) {
	case UPDATE_INC: UML_ADD(block, dst, dst, 1); break;
	case UPDATE_DEC: UML_SUB(block, dst, dst, 1); break;
	case UPDATE_ADD_N: UML_ADD(block, dst, dst, mem(&m_core->m_n[r])); break;
	case UPDATE_SUB_N: UML_SUB(block, dst, dst, mem(&m_core->m_n[r])); break;
	}
}

// R[r] changed by update: inline in linear mode, out of line otherwise
void dsp563xx_recompiler::emit_update_r(int r, uop_update update)
{
	drcuml_block &block = *m_block;
	cold_path cold{};
	cold.kind = COLD_MODULO;
	cold.entry = new_label();
	cold.resume = new_label();
	cold.reg = r;
	cold.update = update;
	UML_TEST(block, mem(&m_state->mod_on[r]), ~0);
	UML_JMPc(block, COND_NZ, cold.entry);
	emit_add_delta(I0, r, update);
	UML_AND(block, mem(&m_core->m_r[r]), I0, 0xffffff);
	UML_LABEL(block, cold.resume);
	m_cold.push_back(cold);
}

// Modulo M+1 (M from 1 to 7fff) natively, as calc_add_r(); bit-reversed and multiple-wrap modes call it
void dsp563xx_recompiler::emit_cold_modulo(const cold_path &cold)
{
	drcuml_block &block = *m_block;
	int const r = cold.reg;
	bool const by_n = cold.update == UPDATE_ADD_N || cold.update == UPDATE_SUB_N;
	code_label const call = new_label(), low = new_label(), high = new_label(), done = new_label();
	UML_LABEL(block, cold.entry);
	UML_MOV(block, I0, mem(&m_core->m_m[r]));
	UML_AND(block, I0, I0, 0xffff);
	UML_SUB(block, I0, I0, 1);
	UML_CMP(block, I0, 0x7ffe);
	UML_JMPc(block, COND_A, call);
	// I1 = the lower bound
	UML_MOV(block, mem(&m_state->spill), I1);
	UML_MOV(block, I1, mem(&m_state->mod_mask[r]));
	UML_XOR(block, I1, I1, 0xffffffff);
	UML_AND(block, I1, I1, mem(&m_core->m_r[r]));
	emit_add_delta(I0, r, cold.update);
	// as signed 24-bit numbers, in bits 31-8
	UML_SHL(block, I0, I0, 8);
	if(by_n) {
		// N a multiple of the modulo: no wrap
		UML_TEST(block, mem(&m_core->m_n[r]), mem(&m_state->mod_mask[r]));
		UML_JMPc(block, COND_Z, done);
	}
	UML_SHL(block, I1, I1, 8);
	UML_CMP(block, I0, I1);
	UML_JMPc(block, COND_GE, low);
	UML_ADD(block, I0, I0, mem(&m_state->mod_size8[r]));
	UML_LABEL(block, low);
	UML_ADD(block, I1, I1, mem(&m_state->mod_m8[r]));
	UML_CMP(block, I0, I1);
	UML_JMPc(block, COND_LE, high);
	UML_SUB(block, I0, I0, mem(&m_state->mod_size8[r]));
	UML_LABEL(block, high);
	UML_LABEL(block, done);
	UML_SHR(block, I0, I0, 8);
	UML_MOV(block, mem(&m_core->m_r[r]), I0);
	UML_MOV(block, I1, mem(&m_state->spill));
	UML_JMP(block, cold.resume);
	UML_LABEL(block, call);
	UML_MOV(block, mem(&m_state->arg0), r);
	switch(cold.update) {
	case UPDATE_INC: UML_MOV(block, mem(&m_state->arg1), 1); break;
	case UPDATE_DEC: UML_MOV(block, mem(&m_state->arg1), 0xffffffff); break;
	case UPDATE_ADD_N: UML_MOV(block, mem(&m_state->arg1), mem(&m_core->m_n[r])); break;
	case UPDATE_SUB_N: UML_SUB(block, mem(&m_state->arg1), 0, mem(&m_core->m_n[r])); break;
	}
	UML_CALLC(block, c_add_r, this);
	UML_JMP(block, cold.resume);
}

// I0 = the word at address, or value stored there, through the page table of a host memory region;
// to miss if the page is not in it
void dsp563xx_recompiler::emit_native_access(int space, bool write, parameter address, parameter value, int region, code_label miss)
{
	drcuml_block &block = *m_block;
	dsp563xx_fast_space &fs = space ? m_cpu.m_y : m_cpu.m_x;
	UML_SHR(block, I0, address, 8);
	UML_LOAD(block, I0, write ? fs.native_write(region) : fs.native_read(region), I0, SIZE_DWORD, SCALE_x4);
	UML_CMP(block, I0, dsp563xx_fast_space::NATIVE_NONE);
	UML_JMPc(block, COND_E, miss);
	UML_ADD(block, I0, I0, address);
	if(write)
		UML_STORE(block, reinterpret_cast<void *>(m_regions[region]), I0, value, SIZE_DWORD, SCALE_x4);
	else
		UML_LOAD(block, I0, reinterpret_cast<void *>(m_regions[region]), I0, SIZE_DWORD, SCALE_x4);
}

// I0 = the word in space at address.  predicted_address is where the address points now: the inline
// path reaches the memory found there; address_is_constant says it always will
void dsp563xx_recompiler::emit_read(int space, parameter address, offs_t predicted_address, bool address_is_constant)
{
	drcuml_block &block = *m_block;
	dsp563xx_fast_space &fs = space ? m_cpu.m_y : m_cpu.m_x;
	int const found = fs.native_region(predicted_address);
	int const region = std::max(found, 0);
	if(!m_regions[region] || (address_is_constant && found < 0)) {
		UML_MOV(block, mem(&m_state->address), address);
		UML_CALLC(block, space ? c_read<1> : c_read<0>, this);
		UML_MOV(block, I0, mem(&m_state->value));
		return;
	}
	cold_path cold{};
	cold.kind = COLD_READ;
	cold.entry = new_label();
	cold.resume = new_label();
	cold.space = space;
	cold.address = address;
	cold.region = region;
	offs_t lo = 0, hi = 0;
	u32 *base = nullptr;
	cold.ranged = found >= 0 && fs.range(predicted_address, false, lo, hi, base);
	if(cold.ranged) {
		// the memory around the predicted address, in one piece
		parameter index = address;
		if(lo) {
			UML_SUB(block, I0, address, lo);
			index = I0;
		}
		UML_CMP(block, index, hi - lo);
		UML_JMPc(block, COND_AE, cold.entry);
		UML_LOAD(block, I0, base, index, SIZE_DWORD, SCALE_x4);
	} else {
		emit_native_access(space, false, address, parameter(), region, cold.entry);
	}
	UML_LABEL(block, cold.resume);
	m_cold.push_back(cold);
}

// The word in value to space at address, as emit_read()
void dsp563xx_recompiler::emit_write(int space, parameter address, parameter value, offs_t predicted_address, bool address_is_constant)
{
	drcuml_block &block = *m_block;
	dsp563xx_fast_space &fs = space ? m_cpu.m_y : m_cpu.m_x;
	int const found = fs.native_write_region(predicted_address);
	int const region = std::max(found, 0);
	if(!m_regions[region] || (address_is_constant && found < 0)) {
		UML_MOV(block, mem(&m_state->address), address);
		UML_MOV(block, mem(&m_state->value), value);
		UML_CALLC(block, space ? c_write<1> : c_write<0>, this);
		return;
	}
	cold_path cold{};
	cold.kind = COLD_WRITE;
	cold.entry = new_label();
	cold.resume = new_label();
	cold.space = space;
	cold.address = address;
	cold.value = value;
	cold.region = region;
	offs_t lo = 0, hi = 0;
	u32 *base = nullptr;
	cold.ranged = found >= 0 && fs.range(predicted_address, true, lo, hi, base);
	if(cold.ranged) {
		// the memory around the predicted address, in one piece
		parameter index = address;
		if(lo) {
			UML_SUB(block, I0, address, lo);
			index = I0;
		}
		UML_CMP(block, index, hi - lo);
		UML_JMPc(block, COND_AE, cold.entry);
		UML_STORE(block, base, index, value, SIZE_DWORD, SCALE_x4);
	} else {
		emit_native_access(space, true, address, value, region, cold.entry);
	}
	UML_LABEL(block, cold.resume);
	m_cold.push_back(cold);
}

// A read or write that missed the inline path: through the page table of the region tried first if
// the inline path only covered a range, then of the other region, then through the address space
void dsp563xx_recompiler::emit_cold_access(const cold_path &cold, bool write)
{
	drcuml_block &block = *m_block;
	code_label const call = new_label(), other = new_label();
	UML_LABEL(block, cold.entry);
	if(cold.ranged) {
		emit_native_access(cold.space, write, cold.address, cold.value, cold.region, other);
		UML_JMP(block, cold.resume);
	}
	UML_LABEL(block, other);
	if(m_regions[cold.region ^ 1]) {
		emit_native_access(cold.space, write, cold.address, cold.value, cold.region ^ 1, call);
		UML_JMP(block, cold.resume);
	}
	UML_LABEL(block, call);
	UML_MOV(block, mem(&m_state->address), cold.address);
	if(write) {
		UML_MOV(block, mem(&m_state->value), cold.value);
		UML_CALLC(block, cold.space ? c_write<1> : c_write<0>, this);
	} else {
		UML_CALLC(block, cold.space ? c_read<1> : c_read<0>, this);
		UML_MOV(block, I0, mem(&m_state->value));
	}
	UML_JMP(block, cold.resume);
}

// A parallel move, natively: its micro-operations (dsp563xx-native.h)
void dsp563xx_recompiler::emit_uops(const uop *u, const drc_insn &insn, dsp563xx_insn &operands)
{
	drcuml_block &block = *m_block;
	u32 const opcode = insn.opcode;
	u32 *const xy[4] = { &m_core->m_x0, &m_core->m_x1, &m_core->m_y0, &m_core->m_y1 };
	u32 *const tmp[3] = { nullptr, &m_core->m_tmp1, &m_core->m_tmp2 };
	int ivar[UOP_IVARS] = { 0 };
	// per slot: where its address points now, and whether it always will
	offs_t predicted_address[UOP_SLOTS + 1] = { 0 };
	bool address_is_constant[UOP_SLOTS + 1] = { false };
	for(; u->op != UOP_END; u++) {
		switch(u->op) {
		case UOP_END:
			break;

		case UOP_IVAR:
			ivar[u->a] = BIT(opcode, u->b, u->c);
			break;

		case UOP_IVAR_REG:
			ivar[u->a] = BIT(opcode, u->b, u->c) & 7;
			break;

		case UOP_IVAR_OTHER_BANK:
			ivar[u->a] = BIT(opcode, u->b, u->c) + (ivar[u->d] >= 4 ? 0 : 4);
			break;

		case UOP_GETR:
			UML_MOV(block, slot_reg(u->a), mem(&m_core->m_r[ivar[u->b]]));
			predicted_address[u->a] = m_core->m_r[ivar[u->b]];
			address_is_constant[u->a] = false;
			break;

		case UOP_UPDATE_BY_MODE:
			switch(BIT(opcode, u->b, u->c)) {
			case 1: emit_update_r(ivar[u->a], UPDATE_ADD_N); break;
			case 2: emit_update_r(ivar[u->a], UPDATE_DEC); break;
			case 3: emit_update_r(ivar[u->a], UPDATE_INC); break;
			}
			break;

		case UOP_UPDATE:
			emit_update_r(ivar[u->a], uop_update(u->b));
			break;

		case UOP_READ:
			emit_read(u->b, slot_reg(u->c), predicted_address[u->c], address_is_constant[u->c]);
			UML_MOV(block, mem(tmp[u->a]), I0);
			break;

		case UOP_EXTENSION:
			UML_MOV(block, slot_reg(u->a), mem(&operands.exv));
			// constant unless the program changes it
			predicted_address[u->a] = operands.exv;
			address_is_constant[u->a] = !m_modified[(insn.pc + 1) & 0xffffff];
			break;

		case UOP_CONST:
			UML_MOV(block, slot_reg(u->a), BIT(opcode, u->b, u->c));
			predicted_address[u->a] = BIT(opcode, u->b, u->c);
			address_is_constant[u->a] = true;
			break;

		case UOP_REG:
			if(u->b <= OPD_Y1) {
				UML_MOV(block, slot_reg(u->a), mem(xy[u->b]));
			} else {
				bool const b = u->b == OPD_B0 || u->b == OPD_B1;
				bool const high = u->b == OPD_A1 || u->b == OPD_B1;
				UML_DBFXU(block, slot_reg(u->a), mem(b ? &m_core->m_b : &m_core->m_a), high ? 24 : 0, 24);
			}
			break;

		case UOP_LIMIT: {
			// unscaled and in the 48-bit range, the limiter changes nothing
			cold_path cold{};
			cold.kind = COLD_LIMIT;
			cold.entry = new_label();
			cold.resume = new_label();
			cold.reg = u->b;
			cold.slot = u->a;
			UML_LOAD(block, I0, &m_core->m_mr, 0, SIZE_BYTE, SCALE_x1);
			UML_TEST(block, I0, dsp563xx_device::MR_S0 | dsp563xx_device::MR_S1);
			UML_JMPc(block, COND_NZ, cold.entry);
			emit_load56(slot_reg(u->a), u->b == OPD_B ? &m_core->m_b : &m_core->m_a);
			UML_DBFXS(block, I0, slot_reg(u->a), 0, 48);
			UML_DCMP(block, I0, slot_reg(u->a));
			UML_JMPc(block, COND_NE, cold.entry);
			UML_DBFXU(block, slot_reg(u->a), slot_reg(u->a), 24, 24);
			UML_LABEL(block, cold.resume);
			m_cold.push_back(cold);
			break;
		}

		case UOP_TMP:
			UML_MOV(block, mem(tmp[u->a]), slot_reg(u->b));
			break;

		case UOP_WRITE:
			emit_write(u->b, slot_reg(u->c), slot_reg(u->a), predicted_address[u->c], address_is_constant[u->c]);
			break;

		case UOP_WRITE_TMP:
			emit_write(u->b, slot_reg(u->c), mem(tmp[u->a]), predicted_address[u->c], address_is_constant[u->c]);
			break;

		case UOP_SETR:
			if(u->a <= OPD_Y1) {
				UML_AND(block, I0, mem(tmp[u->b]), 0xffffff);
				UML_MOV(block, mem(xy[u->a]), I0);
			} else {
				UML_DLOAD(block, I0, tmp[u->b], 0, SIZE_DWORD, SCALE_x4);
				UML_DBFXS(block, I0, I0, 0, 24);
				UML_DSHL(block, I0, I0, 24);
				UML_DAND(block, mem(u->a == OPD_A ? &m_core->m_a : &m_core->m_b), I0, MASK56);
			}
			break;

		case UOP_OFFSET7:
			ivar[u->a] = util::sext(bitswap<7>(opcode, 16, 15, 14, 13, 12, 11, 6), 7);
			break;

		case UOP_EA_OFFSET: {
			// R plus an offset, modulo M, with R left as it is
			int const r = ivar[u->b];
			s32 const offset = ivar[u->c];
			cold_path cold{};
			cold.kind = COLD_EA_OFFSET;
			cold.entry = new_label();
			cold.resume = new_label();
			cold.reg = r;
			cold.offset = offset;
			cold.slot = u->a;
			UML_TEST(block, mem(&m_state->mod_on[r]), ~0);
			UML_JMPc(block, COND_NZ, cold.entry);
			UML_ADD(block, slot_reg(u->a), mem(&m_core->m_r[r]), u32(offset));
			UML_AND(block, slot_reg(u->a), slot_reg(u->a), 0xffffff);
			UML_LABEL(block, cold.resume);
			m_cold.push_back(cold);
			predicted_address[u->a] = (m_core->m_r[r] + offset) & 0xffffff;
			address_is_constant[u->a] = false;
			break;
		}

		case UOP_SUM:
			UML_ADD(block, slot_reg(u->a), slot_reg(u->b), slot_reg(u->c));
			UML_AND(block, slot_reg(u->a), slot_reg(u->a), 0xffffff);
			predicted_address[u->a] = (predicted_address[u->b] + predicted_address[u->c]) & 0xffffff;
			address_is_constant[u->a] = address_is_constant[u->b] && address_is_constant[u->c];
			break;
		}
	}
}

// The instruction at pc through the interpreter, then on to wherever it went, its address in I0;
// back to run() when the interpreter has to go on
void dsp563xx_recompiler::emit_interpret(offs_t pc)
{
	drcuml_block &block = *m_block;
	UML_MOV(block, mem(&m_core->m_pc), pc);
	UML_CALLC(block, c_interpret, this);
	UML_LOAD(block, I0, &m_core->m_rep, 0, SIZE_BYTE, SCALE_x1);
	UML_LOAD(block, I1, &m_core->m_wait, 0, SIZE_BYTE, SCALE_x1);
	UML_OR(block, I0, I0, I1);
	UML_LOAD(block, I1, &m_core->m_irq_fast, 0, SIZE_BYTE, SCALE_x1);
	UML_OR(block, I0, I0, I1);
	UML_OR(block, I0, I0, mem(&m_state->flush));
	UML_EXITc(block, COND_NZ, EXECUTE_CONTINUE);
	UML_MOV(block, I0, mem(&m_core->m_pc));
	UML_CMP(block, mem(&m_core->m_icount), mem(&m_state->icount_floor));
	UML_EXITc(block, COND_LE, EXECUTE_OUT_OF_CYCLES);
}

// At the end of an active DO loop: LC down and back to the start, or the last pass through loop_end();
// m_npc is where the instruction goes on
void dsp563xx_recompiler::emit_loop_end(const drc_insn &insn)
{
	drcuml_block &block = *m_block;
	UML_MOV(block, mem(&m_core->m_npc), insn.next);
	cold_path cold{};
	cold.kind = COLD_LOOP_LAST;
	cold.entry = new_label();
	cold.resume = new_label();
	UML_LOAD(block, I0, &m_core->m_emr, 0, SIZE_BYTE, SCALE_x1);
	UML_TEST(block, I0, dsp563xx_device::EMR_FV);
	UML_JMPc(block, COND_NZ, cold.entry);
	UML_CMP(block, mem(&m_core->m_lc), 1);
	UML_JMPc(block, COND_BE, cold.entry);
	UML_SUB(block, mem(&m_core->m_lc), mem(&m_core->m_lc), 1);
	UML_AND(block, I0, mem(&m_core->m_sp), 15);
	UML_LOAD(block, I0, m_core->m_stackh.data(), I0, SIZE_DWORD, SCALE_x4);
	UML_MOV(block, mem(&m_core->m_npc), I0);
	UML_LABEL(block, cold.resume);
	m_cold.push_back(cold);
}

// The instruction's parts, then the cycle count and the change of flow.  looping: at the end of an
// active DO loop, where emit_loop_end() has set m_npc
void dsp563xx_recompiler::emit_body(const drc_insn &insn, dsp563xx_insn &operands, bool looping, code_label done)
{
	drcuml_block &block = *m_block;
	u8 const props = insn.props;
	if(props & PROP_MR) {
		UML_LOAD(block, I0, &m_core->m_mr, 0, SIZE_BYTE, SCALE_x1);
		UML_AND(block, mem(&m_state->irq_mask), I0, 3);
	}
	// handlers that look at CCR need the pending flags there
	if((insn.first_props & PROP_CCR) && !(insn.alu && insn.alu_replaces_first))
		emit_settle_flags(m_flags);
	if(insn.ipar && !insn.alu && (insn.ipar_props & PROP_CCR))
		emit_settle_flags(m_flags);
	if(props & PROP_PC)
		UML_MOV(block, mem(&m_core->m_pc), insn.pc);
	// the interpreter takes a repeated instruction's address from m_npc
	if((props & (PROP_NPC | PROP_REP)) && !looping)
		UML_MOV(block, mem(&m_core->m_npc), insn.next);
	if(props & PROP_SKIP)
		UML_STORE(block, &m_core->m_skip, 0, 0, SIZE_BYTE, SCALE_x1);

	if(insn.first_uops)
		emit_uops(insn.first_uops, insn, operands);
	else if(insn.first && !(insn.alu && insn.alu_replaces_first))
		UML_CALLC(block, insn.first, &operands);
	if(insn.alu) {
		emit_alu(*insn.alu, insn.opcode);
	} else if(insn.ipar) {
		code_label const skip = new_label();
		if(props & PROP_SKIP) {
			UML_LOAD(block, I0, &m_core->m_skip, 0, SIZE_BYTE, SCALE_x1);
			UML_TEST(block, I0, ~0);
			UML_JMPc(block, COND_NZ, skip);
		}
		UML_CALLC(block, insn.ipar, &operands);
		UML_LABEL(block, skip);
	}
	if(insn.post_uops) {
		emit_uops(insn.post_uops, insn, operands);
	} else if(insn.post) {
		if(insn.post_props & PROP_CCR)
			emit_settle_flags(m_flags);
		UML_CALLC(block, insn.post, &operands);
	}

	bool const flow = looping || (props & PROP_NPC);
	if(!flow && !(props & (PROP_REP | PROP_WAIT | PROP_MR))) {
		// on to the next instruction, unless out of cycles or asked to stop
		cold_path cold{};
		cold.kind = COLD_OUT_OF_CYCLES;
		cold.entry = new_label();
		cold.pc = insn.next;
		cold.flags = m_flags;
		UML_SUB(block, mem(&m_core->m_icount), mem(&m_core->m_icount), 1);
		UML_CMP(block, mem(&m_core->m_icount), mem(&m_state->icount_floor));
		UML_JMPc(block, COND_LE, cold.entry);
		m_cold.push_back(cold);
		return;
	}
	emit_settle_flags(m_flags);
	UML_SUB(block, mem(&m_core->m_icount), mem(&m_core->m_icount), 1);

	UML_MOV(block, I0, flow ? mem(&m_core->m_npc) : parameter(u64(insn.next)));
	UML_MOV(block, mem(&m_core->m_pc), I0);
	if(props & (PROP_REP | PROP_WAIT)) {
		// REP and WAIT are the interpreter's
		UML_LOAD(block, I1, &m_core->m_rep, 0, SIZE_BYTE, SCALE_x1);
		UML_LOAD(block, I2, &m_core->m_wait, 0, SIZE_BYTE, SCALE_x1);
		UML_OR(block, I1, I1, I2);
		UML_EXITc(block, COND_NZ, EXECUTE_INTERPRET);
	}
	// a lower interrupt mask: run() looks for interrupts
	if(props & PROP_MR) {
		UML_LOAD(block, I1, &m_core->m_mr, 0, SIZE_BYTE, SCALE_x1);
		UML_AND(block, I1, I1, 3);
		UML_CMP(block, I1, mem(&m_state->irq_mask));
		UML_EXITc(block, COND_B, EXECUTE_CONTINUE);
	}
	UML_CMP(block, mem(&m_core->m_icount), mem(&m_state->icount_floor));
	UML_EXITc(block, COND_LE, EXECUTE_OUT_OF_CYCLES);
	if(flow) {
		UML_CMP(block, I0, insn.next);
		UML_JMPc(block, COND_E, done);
		UML_HASHJMP(block, 0, I0, *m_nocode);
	}
}

void dsp563xx_recompiler::emit_cold(const cold_path &cold)
{
	drcuml_block &block = *m_block;
	switch(cold.kind) {
	case COLD_MODULO:
		emit_cold_modulo(cold);
		break;

	case COLD_EA_OFFSET:
		UML_LABEL(block, cold.entry);
		UML_MOV(block, mem(&m_state->arg0), cold.reg);
		UML_MOV(block, mem(&m_state->arg1), u32(cold.offset));
		UML_CALLC(block, c_calc_add_r, this);
		UML_MOV(block, slot_reg(cold.slot), mem(&m_state->value));
		UML_JMP(block, cold.resume);
		break;

	case COLD_LIMIT:
		UML_LABEL(block, cold.entry);
		UML_CALLC(block, cold.reg == OPD_B ? c_limit<1> : c_limit<0>, this);
		UML_MOV(block, slot_reg(cold.slot), mem(&m_state->value));
		UML_JMP(block, cold.resume);
		break;

	case COLD_READ:
		emit_cold_access(cold, false);
		break;

	case COLD_WRITE:
		emit_cold_access(cold, true);
		break;

	case COLD_CODE_CHANGED: {
		UML_LABEL(block, cold.entry);
		lazy_flags flags = cold.flags;
		emit_settle_flags(flags);
		emit_interpret(cold.pc);
		UML_HASHJMP(block, 0, I0, *m_nocode);
		break;
	}

	case COLD_OUT_OF_CYCLES: {
		UML_LABEL(block, cold.entry);
		lazy_flags flags = cold.flags;
		emit_settle_flags(flags);
		UML_MOV(block, mem(&m_core->m_pc), cold.pc);
		UML_EXIT(block, EXECUTE_OUT_OF_CYCLES);
		break;
	}

	case COLD_LOOP_LAST:
		UML_LABEL(block, cold.entry);
		UML_CALLC(block, c_loop_end, this);
		UML_JMP(block, cold.resume);
		break;
	}
}

// A block: up to MAX_SEQUENCE instructions from pc, to the first one already compiled
void dsp563xx_recompiler::compile(offs_t pc)
{
	if(m_insns_used + MAX_SEQUENCE > INSNS)
		flush();

	for(;;) {
		try {
			m_block = &m_drcuml->begin_block(MAX_SEQUENCE * 512);
			drcuml_block &block = *m_block;
			m_next_label = 1;
			m_cold.clear();
			m_flags = FLAGS_DONE;
			offs_t cur = pc;

			for(u32 n = 0; n != MAX_SEQUENCE; n++) {
				if(n && (m_drcuml->hash_exists(0, cur) || block.maxinst() - block.instruction_count() < UML_PER_INSN + m_cold.size() * UML_PER_COLD)) {
					emit_settle_flags(m_flags);
					UML_HASHJMP(block, 0, cur, *m_nocode);
					break;
				}
				[[maybe_unused]] u32 const start = block.instruction_count();
				UML_HASH(block, 0, cur);

				u32 *const op = m_cpu.m_p.direct(cur);
				u32 *const ext = m_cpu.m_p.direct(cur + 1);
				drc_insn insn;
				if(op)
					decode(insn, cur, *op & 0xffffff);
				// outside plain memory: interpreted
				if(!op || (insn.ex && !ext)) {
					emit_settle_flags(m_flags);
					emit_interpret(cur);
					UML_HASHJMP(block, 0, I0, *m_nocode);
					if(op)
						mark_compiled(cur);
					break;
				}
				mark_compiled(cur);
				dsp563xx_insn &operands = m_insns[m_insns_used++];
				operands.cpu = &m_cpu;
				operands.opcode = insn.opcode;
				operands.exv = insn.ex ? (*ext & 0xffffff) : 0;
				// code that changes: compiled as it is now, interpreted when it differs
				if(m_modified[cur]) {
					cold_path cold{};
					cold.kind = COLD_CODE_CHANGED;
					cold.entry = new_label();
					cold.pc = cur;
					cold.flags = m_flags;
					UML_LOAD(block, I0, op, 0, SIZE_DWORD, SCALE_x4);
					UML_AND(block, I0, I0, 0xffffff);
					UML_CMP(block, I0, insn.opcode);
					UML_JMPc(block, COND_NE, cold.entry);
					m_cold.push_back(cold);
				}
				if(insn.ex) {
					mark_compiled(cur + 1);
					// an extension word that changes is a variable: read it each time
					if(m_modified[(cur + 1) & 0xffffff]) {
						UML_LOAD(block, I0, ext, 0, SIZE_DWORD, SCALE_x4);
						UML_AND(block, I0, I0, 0xffffff);
						UML_STORE(block, &operands.exv, 0, I0, SIZE_DWORD, SCALE_x4);
					}
				}

				code_label const done = new_label();
				if(m_loop_ends[cur] || (insn.ex && m_loop_ends[(cur + 1) & 0xffffff])) {
					// LA names this instruction: the end of a DO loop when LF is set
					code_label const plain = new_label();
					code_label const at_end = new_label();
					UML_CMP(block, mem(&m_core->m_la), cur);
					UML_JMPc(block, COND_E, at_end);
					if(insn.ex) {
						UML_CMP(block, mem(&m_core->m_la), (cur + 1) & 0xffffff);
						UML_JMPc(block, COND_E, at_end);
					}
					UML_JMP(block, plain);
					UML_LABEL(block, at_end);
					UML_LOAD(block, I0, &m_core->m_mr, 0, SIZE_BYTE, SCALE_x1);
					UML_TEST(block, I0, dsp563xx_device::MR_LF);
					UML_JMPc(block, COND_Z, plain);
					emit_loop_end(insn);
					// computing the flags again on the way out of this path changes nothing
					lazy_flags const before = m_flags;
					emit_body(insn, operands, true, done);
					m_flags = before;
					UML_LABEL(block, plain);
				}
				emit_body(insn, operands, false, done);
				UML_LABEL(block, done);
				assert(block.instruction_count() - start <= UML_PER_INSN);

				cur = insn.next;
				if(n == MAX_SEQUENCE - 1) {
					emit_settle_flags(m_flags);
					UML_HASHJMP(block, 0, cur, *m_nocode);
				}
			}
			// emit_cold() may add none: m_cold does not grow while it runs
			for(const cold_path &cold : m_cold) {
				[[maybe_unused]] u32 const start = block.instruction_count();
				emit_cold(cold);
				assert(block.instruction_count() - start <= UML_PER_COLD);
			}
			block.end();
			return;
		} catch(drcuml_block::abort_compilation &) {
			flush();
		}
	}
}

// The words of a fast interrupt, as the interpreter runs them: plain instructions only, through
// their handlers, the interrupt's end checked after each
void dsp563xx_recompiler::compile_fast(offs_t pc)
{
	if(m_insns_used + 2 > INSNS)
		flush();

	for(;;) {
		try {
			m_block = &m_drcuml->begin_block(128);
			drcuml_block &block = *m_block;
			offs_t cur = pc;
			UML_HASH(block, 1, pc);
			for(int n = 0; n != 2; n++) {
				u32 *const op = m_cpu.m_p.direct(cur);
				u32 *const ext = m_cpu.m_p.direct(cur + 1);
				drc_insn insn;
				if(op)
					decode(insn, cur, *op & 0xffffff);
				if(!op || m_modified[cur] || (insn.ex && (!ext || m_modified[(cur + 1) & 0xffffff])) ||
				   (insn.props & (PROP_NPC | PROP_REP | PROP_WAIT | PROP_MR)) ||
				   m_loop_ends[cur] || (insn.ex && m_loop_ends[(cur + 1) & 0xffffff])) {
					UML_EXIT(block, n ? EXECUTE_CONTINUE : EXECUTE_INTERPRET);
					break;
				}
				mark_compiled(cur);
				if(insn.ex)
					mark_compiled(cur + 1);
				dsp563xx_insn &operands = m_insns[m_insns_used++];
				operands.cpu = &m_cpu;
				operands.opcode = insn.opcode;
				operands.exv = insn.ex ? (*ext & 0xffffff) : 0;
				if(insn.props & PROP_PC)
					UML_MOV(block, mem(&m_core->m_pc), cur);
				UML_MOV(block, mem(&m_core->m_npc), insn.next);
				if(insn.props & PROP_SKIP)
					UML_STORE(block, &m_core->m_skip, 0, 0, SIZE_BYTE, SCALE_x1);
				if(insn.first)
					UML_CALLC(block, insn.first, &operands);
				if(insn.ipar) {
					if(insn.props & PROP_SKIP) {
						UML_LOAD(block, I0, &m_core->m_skip, 0, SIZE_BYTE, SCALE_x1);
						UML_TEST(block, I0, ~0);
						UML_CALLCc(block, COND_Z, insn.ipar, &operands);
					} else {
						UML_CALLC(block, insn.ipar, &operands);
					}
				}
				if(insn.post)
					UML_CALLC(block, insn.post, &operands);
				UML_SUB(block, mem(&m_core->m_icount), mem(&m_core->m_icount), 1);
				UML_MOV(block, mem(&m_core->m_pc), insn.next);
				UML_CALLC(block, c_interrupt_flow, this);
				if(n) {
					UML_EXIT(block, EXECUTE_CONTINUE);
					break;
				}
				// on to the second word while the interrupt goes on
				UML_LOAD(block, I0, &m_core->m_irq_fast, 0, SIZE_BYTE, SCALE_x1);
				UML_TEST(block, I0, ~0);
				UML_EXITc(block, COND_Z, EXECUTE_CONTINUE);
				UML_CMP(block, mem(&m_core->m_icount), mem(&m_state->icount_floor));
				UML_EXITc(block, COND_LE, EXECUTE_OUT_OF_CYCLES);
				UML_CMP(block, mem(&m_core->m_pc), insn.next);
				UML_EXITc(block, COND_NE, EXECUTE_CONTINUE);
				cur = insn.next;
			}
			block.end();
			return;
		} catch(drcuml_block::abort_compilation &) {
			flush();
		}
	}
}

void dsp563xx_recompiler::run()
{
	bool interpret = false;
	m_running = true;
	while(m_core->m_icount > 0) {
		m_state->icount_floor = 0;
		if(m_state->flush) {
			flush();
			m_state->flush = 0;
		}
		// compiled code leaves interrupts to here
		if(!interpret && m_core->m_irq_level >= (m_core->m_mr & 3) && !m_core->m_rep && !m_core->m_irq_fast)
			m_cpu.take_interrupt();
		if(m_core->m_irq_fast && !interpret && !m_core->m_rep && !m_core->m_wait) {
			switch(m_drcuml->execute(*m_fast_entry)) {
			case EXECUTE_MISSING_FAST:
				compile_fast(m_core->m_pc);
				break;
			case EXECUTE_INTERPRET:
				interpret = true;
				break;
			}
			continue;
		}
		if(interpret || m_core->m_rep || m_core->m_irq_fast || m_core->m_wait) {
			interpret = false;
			if(!m_cpu.interpret_one())
				break;
			continue;
		}
		switch(m_drcuml->execute(*m_entry)) {
		case EXECUTE_MISSING_CODE:
			compile(m_core->m_pc);
			break;
		case EXECUTE_INTERPRET:
			interpret = true;
			break;
		}
	}
	m_state->icount_floor = 0;
	m_running = false;
}
