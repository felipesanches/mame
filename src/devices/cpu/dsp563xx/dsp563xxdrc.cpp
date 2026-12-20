// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP 563xx recompiler
//
// Each instruction becomes calls to the interpreter's handlers, with only the checks they need
// around them.  Common ALU operations and parallel moves are compiled natively, their flags
// computed only when something reads them.  A write tap on program memory finds code that changes;
// it is compiled as it is and interpreted when it differs.  REP, WAIT and code outside plain memory
// run in the interpreter.

#include "emu.h"
#include "dsp563xx.h"

#include "cpu/drcumlsh.h"

void dsp563xx_device::drc_init()
{
	m_drcuml = std::make_unique<drcuml_state>(*this, DRC_CACHE_SIZE);
	m_drcuml->initialize(DRCUML_OPTION_NO_FPU, 2, 24, 0, DRC_MAX_SEQUENCE);
	m_core = m_drcuml->cache_alloc_near<core_state>();
	// in the cache, within reach of the code that passes them
	m_drc_ctx = m_drcuml->cache_alloc<insn_ctx[]>(DRC_CONTEXTS);
	m_drc_compiled.assign(1 << 24, false);
	m_drc_modified.assign(1 << 24, false);
	m_drc_watched.assign(1 << 16, false);
	m_drc_loop_ends.assign(1 << 24, false);
	m_core->m_lz_r = m_core->m_lz_c = m_core->m_lz_l = 0;
	m_core->m_lz_kind = 0;
	m_core->m_drc_ea = m_core->m_drc_val = m_core->m_drc_arg0 = m_core->m_drc_arg1 = m_core->m_drc_spill = m_core->m_drc_mask = 0;
	m_drc_regions = { 0, 0 };
	for(fast_space *fs : { &m_x, &m_y }) {
		u32 *read[2], *write[2];
		for(int i = 0; i != 2; i++) {
			read[i] = m_drcuml->cache_alloc<u32[]>(fast_space::NATIVE_PAGES);
			write[i] = m_drcuml->cache_alloc<u32[]>(fast_space::NATIVE_PAGES);
		}
		fs->native(&m_drc_regions, read, write);
	}
	m_drc_p_subscription = space(AS_P).add_change_notifier([this] (read_or_write mode) { if(!m_drc_tapping) { m_drc_retap = true; drc_map_changed(); } });
	// compiled code holds the X and Y memory it found
	m_drc_x_subscription = space(AS_X).add_change_notifier([this] (read_or_write mode) { drc_map_changed(); });
	m_drc_y_subscription = space(AS_Y).add_change_notifier([this] (read_or_write mode) { drc_map_changed(); });
	m_drc_tapping = false;
	m_drc_retap = true;
	m_entry = m_nocode = m_out_of_cycles = m_interp = m_flush_exit = m_fast_entry = m_fast_nocode = nullptr;
	m_drc_ctx_used = 0;
	m_core->m_drc_flush = 1;
}

// a write that changes compiled code ends the run after the writing instruction
void dsp563xx_device::drc_code_written(offs_t address, u32 data)
{
	address &= 0xffffff;
	if(m_drc_compiled[address] && !m_drc_modified[address]) {
		u32 const *const p = m_p.direct(address);
		if(p && *p == data)
			return;
		m_drc_modified[address] = true;
		m_core->m_drc_flush = 1;
		drc_attention();
	}
}

// memory installed in P after the tap replaces it there
void dsp563xx_device::drc_tap()
{
	m_drc_tapping = true;
	m_drc_p_tap.remove();
	m_drc_p_tap = space(AS_P).install_write_tap(0, 0xffffff, "dsp563xx_drc", [this] (offs_t offset, u32 &data, u32 mem_mask) { drc_code_written(offset, mem_mask == 0xffffffff ? data : ~m_p.read_dword(offset)); });
	m_drc_tapping = false;
	m_drc_retap = false;
}

void dsp563xx_device::drc_map_changed()
{
	m_core->m_drc_flush = 1;
	drc_attention();
}

// CCR from the last natively computed result: E, U, N, Z and V (and L), and C after an addition
void dsp563xx_device::drc_flags(bool carry)
{
	if(!m_core->m_lz_kind)
		return;
	m_core->m_lz_kind = 0;
	u64 const res = m_core->m_lz_r & 0xffffffffffffff;
	m_core->m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V|(carry ? CCR_C : 0));
	update_eun56(res);
	u32 const v = BIT(m_core->m_lz_r, 56) ^ BIT(res, 55);
	m_core->m_ccr |= (u32(!res) << 2) | (v << 1) | (u32(BIT(m_core->m_lz_l, 56)) << 6);
	if(carry)
		m_core->m_ccr |= u32(BIT(m_core->m_lz_c, 56));
	m_core->m_lz_l = 0;
}

// after a rounding multiply: the flags do_rnd56() gives
void dsp563xx_device::drc_flags_rnd(void *param)
{
	dsp563xx_device &cpu = *static_cast<dsp563xx_device *>(param);
	if(!cpu.m_core->m_lz_kind)
		return;
	cpu.m_core->m_lz_kind = 0;
	u64 const v = cpu.m_core->m_lz_r;
	u32 const e9 = BIT(v, 47, 9);
	cpu.m_core->m_ccr = (cpu.m_core->m_ccr & ~(CCR_N|CCR_Z|CCR_V|CCR_E|CCR_U))
			| (u32(BIT(v, 55)) << 3) | (u32(!v) << 2) | (u32(e9 - 1 < 0x1fe) << 5) | ((~u32(BIT(v, 47) ^ BIT(v, 46)) & 1) << 4)
			| (u32(BIT(cpu.m_core->m_lz_l, 56)) << 6);
	cpu.m_core->m_lz_l = 0;
}

void dsp563xx_device::drc_read_x(void *param)
{
	dsp563xx_device &cpu = *static_cast<dsp563xx_device *>(param);
	cpu.m_core->m_drc_val = cpu.m_x.read_dword(cpu.m_core->m_drc_ea);
}

void dsp563xx_device::drc_read_y(void *param)
{
	dsp563xx_device &cpu = *static_cast<dsp563xx_device *>(param);
	cpu.m_core->m_drc_val = cpu.m_y.read_dword(cpu.m_core->m_drc_ea);
}

void dsp563xx_device::drc_write_x(void *param)
{
	dsp563xx_device &cpu = *static_cast<dsp563xx_device *>(param);
	cpu.m_x.write_dword(cpu.m_core->m_drc_ea, cpu.m_core->m_drc_val);
}

void dsp563xx_device::drc_write_y(void *param)
{
	dsp563xx_device &cpu = *static_cast<dsp563xx_device *>(param);
	cpu.m_y.write_dword(cpu.m_core->m_drc_ea, cpu.m_core->m_drc_val);
}

void dsp563xx_device::drc_add_r(void *param)
{
	dsp563xx_device &cpu = *static_cast<dsp563xx_device *>(param);
	cpu.add_r(cpu.m_core->m_drc_arg0, s32(cpu.m_core->m_drc_arg1));
}

void dsp563xx_device::drc_calc_add_r(void *param)
{
	dsp563xx_device &cpu = *static_cast<dsp563xx_device *>(param);
	cpu.m_core->m_drc_val = cpu.calc_add_r(cpu.m_core->m_drc_arg0, s32(cpu.m_core->m_drc_arg1));
}

void dsp563xx_device::drc_limit_a(void *param)
{
	dsp563xx_device &cpu = *static_cast<dsp563xx_device *>(param);
	cpu.m_core->m_drc_val = cpu.get_ah();
}

void dsp563xx_device::drc_limit_b(void *param)
{
	dsp563xx_device &cpu = *static_cast<dsp563xx_device *>(param);
	cpu.m_core->m_drc_val = cpu.get_bh();
}

void dsp563xx_device::drc_flags_mpy(void *param)
{
	static_cast<dsp563xx_device *>(param)->drc_flags(false);
}

void dsp563xx_device::drc_flags_add(void *param)
{
	static_cast<dsp563xx_device *>(param)->drc_flags(true);
}

// LA names a new end of a DO loop: compile it again with the end of the loop
void dsp563xx_device::drc_new_loop_end(offs_t address)
{
	m_drc_loop_ends[address & 0xffffff] = true;
	m_core->m_drc_flush = 1;
	drc_attention();
}

// X and Y writes reach code in memory that the program space shares with them
void dsp563xx_device::drc_mark_compiled(offs_t address)
{
	address &= 0xffffff;
	m_drc_compiled[address] = true;
	offs_t const page = address >> 8;
	if(m_drc_watched[page])
		return;
	m_drc_watched[page] = true;
	void *const p = space(AS_P).get_read_ptr(address);
	if(!p)
		return;
	// FIXME: X and Y writes to code are seen only where they map the same memory at the same address as P,
	// and writes by other bus masters straight into shared memory are not seen at all
	bool watched = false;
	if(space(AS_X).get_write_ptr(address) == p) {
		m_x.watch(address, [this] (offs_t a, u32 data) { drc_code_written(a, data); });
		watched = true;
	}
	if(space(AS_Y).get_write_ptr(address) == p) {
		m_y.watch(address, [this] (offs_t a, u32 data) { drc_code_written(a, data); });
		watched = true;
	}
	// code compiled before stores to this page directly
	if(watched) {
		m_core->m_drc_flush = 1;
		drc_attention();
	}
}

void dsp563xx_device::drc_interpret(void *param)
{
	static_cast<dsp563xx_device *>(param)->drc_step();
}

void dsp563xx_device::drc_flush()
{
	using namespace uml;

	if(m_drc_retap)
		drc_tap();
	m_drcuml->reset();
	m_drc_ctx_used = 0;
	m_drc_compiled.assign(1 << 24, false);

	auto alloc = [this] (code_handle *&h, const char *name) { if(!h) h = m_drcuml->handle_alloc(name); };
	alloc(m_entry, "entry");
	alloc(m_nocode, "nocode");
	alloc(m_out_of_cycles, "out_of_cycles");
	alloc(m_interp, "interp");
	alloc(m_flush_exit, "flush_exit");
	alloc(m_fast_entry, "fast_entry");
	alloc(m_fast_nocode, "fast_nocode");

	drcuml_block &block(m_drcuml->begin_block(64));

	UML_HANDLE(block, *m_entry);
	UML_MOV(block, I0, mem(&m_core->m_pc));
	UML_HASHJMP(block, 0, I0, *m_nocode);

	// a fast interrupt's words are compiled apart, in mode 1
	UML_HANDLE(block, *m_fast_entry);
	UML_MOV(block, I0, mem(&m_core->m_pc));
	UML_HASHJMP(block, 1, I0, *m_fast_nocode);

	// these take the program counter as the exception parameter
	auto exit_at = [&] (code_handle &h, int code) {
		UML_HANDLE(block, h);
		UML_GETEXP(block, I0);
		UML_MOV(block, mem(&m_core->m_pc), I0);
		UML_EXIT(block, code);
	};
	exit_at(*m_nocode, EXECUTE_MISSING_CODE);
	exit_at(*m_out_of_cycles, EXECUTE_OUT_OF_CYCLES);
	exit_at(*m_interp, EXECUTE_INTERPRET);
	exit_at(*m_flush_exit, EXECUTE_CONTINUE);
	exit_at(*m_fast_nocode, EXECUTE_MISSING_FAST);

	block.end();
}

void dsp563xx_device::drc_compile(offs_t pc)
{
	using namespace uml;

	if(m_drc_ctx_used + DRC_MAX_SEQUENCE > DRC_CONTEXTS)
		drc_flush();

	u32 *const xy[4] = { &m_core->m_x0, &m_core->m_x1, &m_core->m_y0, &m_core->m_y1 };

	for(;;) {
		try {
			drcuml_block &block(m_drcuml->begin_block(DRC_MAX_SEQUENCE * 512));
			offs_t cur = pc;
			code_label label = 1;
			// out-of-line code, emitted after the block
			std::vector<std::function<void ()>> cold;

			// flags of a natively recompiled ALU operation are computed only when something may look at them
			enum { FLAGS_DONE, FLAGS_MPY, FLAGS_ADD, FLAGS_RND };
			int flags = FLAGS_DONE;
			auto settle = [&] (int &f) {
				if(f != FLAGS_DONE)
					UML_CALLC(block, f == FLAGS_ADD ? drc_flags_add : f == FLAGS_RND ? drc_flags_rnd : drc_flags_mpy, this);
				f = FLAGS_DONE;
			};
			// before an operation that sets every flag but C and L: C from a pending add or sub goes to
			// CCR on its own, L stays pending
			auto keep_carry = [&] () {
				if(flags != FLAGS_ADD)
					return;
				code_label const skip = label++;
				UML_CMP(block, mem(&m_core->m_lz_kind), FLAGS_ADD);
				UML_JMPc(block, COND_NE, skip);
				UML_DSHR(block, I0, mem(&m_core->m_lz_c), 56);
				UML_AND(block, I0, I0, 1);
				UML_LOAD(block, I2, &m_core->m_ccr, 0, SIZE_BYTE, SCALE_x1);
				UML_AND(block, I2, I2, ~u32(CCR_C) & 0xff);
				UML_OR(block, I2, I2, I0);
				UML_STORE(block, &m_core->m_ccr, 0, I2, SIZE_BYTE, SCALE_x1);
				UML_LABEL(block, skip);
				flags = FLAGS_DONE;
			};
			auto load24 = [&] (uml::parameter dst, int reg, int shift) {
				// the register, sign extended and shifted left
				UML_DLOAD(block, dst, xy[reg], 0, SIZE_DWORD, SCALE_x4);
				UML_DSHL(block, dst, dst, 40);
				UML_DSAR(block, dst, dst, 40 - shift);
			};
			auto acc = [&] (int reg) { return reg == 4 ? &m_core->m_a : &m_core->m_b; };
			auto alu = [&] (u32 desc, u32 opc) {
				int const op = desc & 15, s1 = BIT(desc, 4, 4), s2 = BIT(desc, 8, 4), dr = BIT(desc, 12, 4);
				u64 *const d = acc(dr);
				u64 const mask = 0xffffffffffffff;
				switch(op) {
				case 1: case 2: // mac, mpy
					keep_carry();
					load24(I1, s1, 8);
					if(s2 == 8)
						UML_DMOV(block, I2, u64(s64(util::sext(0x800000 >> BIT(opc, 8, 5), 24)) << 8));
					else
						load24(I2, s2, 8);
					UML_DMULSLW(block, I1, I1, I2);
					UML_DSAR(block, I1, I1, 15);
					if(BIT(desc, 16))
						UML_DSUB(block, I1, 0, I1);
					if(op == 1) {
						UML_DMOV(block, I2, mem(d));
						UML_DSHL(block, I2, I2, 8);
						UML_DSAR(block, I2, I2, 8);
						UML_DADD(block, I1, I1, I2);
						UML_DSHL(block, I2, I1, 1);
						UML_DXOR(block, I2, I2, I1);
						UML_DOR(block, mem(&m_core->m_lz_l), mem(&m_core->m_lz_l), I2);
					}
					UML_DMOV(block, mem(&m_core->m_lz_r), I1);
					UML_DAND(block, mem(d), I1, mask);
					UML_MOV(block, mem(&m_core->m_lz_kind), FLAGS_MPY);
					flags = FLAGS_MPY;
					break;
				case 3: case 4: case 7: // add, sub, cmp
					if(s1 < 4)
						load24(I1, s1, 24);
					else if(s1 < 6) {
						UML_DMOV(block, I1, mem(acc(s1)));
						UML_DSHL(block, I1, I1, 8);
						UML_DSAR(block, I1, I1, 8);
					} else {
						load24(I1, s1 == 6 ? 1 : 3, 24);
						UML_DLOAD(block, I2, s1 == 6 ? &m_core->m_x0 : &m_core->m_y0, 0, SIZE_DWORD, SCALE_x4);
						UML_DOR(block, I1, I1, I2);
					}
					UML_DMOV(block, I3, mem(d));
					UML_DAND(block, I2, I1, mask);
					if(op == 3)
						UML_DADD(block, mem(&m_core->m_lz_c), I3, I2);
					else
						UML_DSUB(block, mem(&m_core->m_lz_c), I3, I2);
					UML_DSHL(block, I3, I3, 8);
					UML_DSAR(block, I3, I3, 8);
					if(op == 3)
						UML_DADD(block, I1, I3, I1);
					else
						UML_DSUB(block, I1, I3, I1);
					UML_DSHL(block, I2, I1, 1);
					UML_DXOR(block, I2, I2, I1);
					UML_DOR(block, mem(&m_core->m_lz_l), mem(&m_core->m_lz_l), I2);
					UML_DMOV(block, mem(&m_core->m_lz_r), I1);
					if(op != 7)
						UML_DAND(block, mem(d), I1, mask);
					UML_MOV(block, mem(&m_core->m_lz_kind), FLAGS_ADD);
					flags = FLAGS_ADD;
					break;
				case 8: // asr: the accumulator sign extended from bit 55, or 39 in sixteen-bit arithmetic
					UML_LOAD(block, I2, &m_core->m_emr, 0, SIZE_BYTE, SCALE_x1);
					UML_AND(block, I2, I2, 2);
					UML_SHL(block, I2, I2, 3);
					UML_ADD(block, I2, I2, 8);
					UML_DMOV(block, I1, mem(d));
					UML_DSHL(block, I1, I1, I2);
					UML_DSAR(block, I1, I1, I2);
					UML_DSHL(block, mem(&m_core->m_lz_c), I1, 56);
					UML_DSAR(block, I1, I1, 1);
					UML_DMOV(block, mem(&m_core->m_lz_r), I1);
					UML_DAND(block, mem(d), I1, mask);
					UML_MOV(block, mem(&m_core->m_lz_kind), FLAGS_ADD);
					flags = FLAGS_ADD;
					break;
				case 9: case 10: // abs, neg
					keep_carry();
					UML_DMOV(block, I1, mem(d));
					UML_DSHL(block, I1, I1, 8);
					UML_DSAR(block, I1, I1, 8);
					if(op == 9) {
						UML_DSAR(block, I2, I1, 63);
						UML_DXOR(block, I1, I1, I2);
						UML_DSUB(block, I1, I1, I2);
					} else
						UML_DSUB(block, I1, 0, I1);
					UML_DSHL(block, I2, I1, 1);
					UML_DXOR(block, I2, I2, I1);
					UML_DOR(block, mem(&m_core->m_lz_l), mem(&m_core->m_lz_l), I2);
					UML_DMOV(block, mem(&m_core->m_lz_r), I1);
					UML_DAND(block, mem(d), I1, mask);
					UML_MOV(block, mem(&m_core->m_lz_kind), FLAGS_MPY);
					flags = FLAGS_MPY;
					break;
				case 11: case 12: { // maccr, mpyr
					keep_carry();
					load24(I1, s1, 8);
					if(s2 == 8)
						UML_DMOV(block, I2, u64(s64(util::sext(0x800000 >> BIT(opc, 8, 5), 24)) << 8));
					else
						load24(I2, s2, 8);
					UML_DMULSLW(block, I1, I1, I2);
					UML_DSAR(block, I1, I1, 15);
					if(BIT(desc, 16))
						UML_DSUB(block, I1, 0, I1);
					if(op == 11) {
						UML_DMOV(block, I2, mem(d));
						UML_DSHL(block, I2, I2, 8);
						UML_DSAR(block, I2, I2, 8);
						UML_DADD(block, I1, I1, I2);
					}
					// rounding at bit 23, 22 when scaling up (S1), 24 when scaling down (S0)
					UML_LOAD(block, I3, &m_core->m_mr, 0, SIZE_BYTE, SCALE_x1);
					UML_SHR(block, I2, I3, 2);
					UML_SHR(block, I3, I3, 3);
					UML_AND(block, I3, I3, 1);
					UML_XOR(block, I0, I3, 1);
					UML_AND(block, I2, I2, I0);
					UML_DMOV(block, I0, 0x800000);
					UML_DSHL(block, I0, I0, I2);
					UML_DSHR(block, I0, I0, I3);
					UML_DADD(block, I1, I1, I0);
					UML_DAND(block, I1, I1, mask);
					UML_DSHL(block, I2, I0, 1);
					UML_DSUB(block, I2, I2, 1);
					// convergent rounding unless RM: a tie rounds to even
					code_label const tie = label++;
					UML_LOAD(block, I3, &m_core->m_emr, 0, SIZE_BYTE, SCALE_x1);
					UML_TEST(block, I3, EMR_RM);
					UML_JMPc(block, COND_NZ, tie);
					UML_DTEST(block, I1, I2);
					UML_JMPc(block, COND_NZ, tie);
					UML_DSHL(block, I3, I0, 1);
					UML_DXOR(block, I3, I3, ~u64(0));
					UML_DAND(block, I1, I1, I3);
					UML_LABEL(block, tie);
					UML_DXOR(block, I2, I2, ~u64(0));
					UML_DAND(block, I1, I1, I2);
					UML_DMOV(block, mem(&m_core->m_lz_r), I1);
					UML_DMOV(block, mem(d), I1);
					UML_MOV(block, mem(&m_core->m_lz_kind), FLAGS_RND);
					flags = FLAGS_RND;
					break;
				}
				case 5: // tfr
					if(s1 < 4) {
						load24(I1, s1, 24);
						UML_DAND(block, mem(d), I1, mask);
					} else
						UML_DMOV(block, mem(d), mem(acc(s1)));
					break;
				case 6: // tst
					keep_carry();
					UML_DMOV(block, I1, mem(d));
					UML_DSHL(block, I1, I1, 8);
					UML_DSAR(block, I1, I1, 8);
					UML_DMOV(block, mem(&m_core->m_lz_r), I1);
					UML_MOV(block, mem(&m_core->m_lz_kind), FLAGS_MPY);
					flags = FLAGS_MPY;
					break;
				}
			};
			auto ireg = [] (int n) { return uml::parameter::make_ireg(uml::REG_I0 + n); };
			// r += delta, modulo M; natively when M is linear: kind 1 +1, 2 -1, 3 +n, 4 -n
			auto addr = [&] (int r, int kind) {
				code_label const slow = label++, resume = label++;
				UML_CMP(block, mem(&m_core->m_drc_mod_on[r]), 0);
				UML_JMPc(block, COND_NE, slow);
				UML_MOV(block, I0, mem(&m_core->m_r[r]));
				if(kind == 1)
					UML_ADD(block, I0, I0, 1);
				else if(kind == 2)
					UML_SUB(block, I0, I0, 1);
				else if(kind == 3)
					UML_ADD(block, I0, I0, mem(&m_core->m_n[r]));
				else
					UML_SUB(block, I0, I0, mem(&m_core->m_n[r]));
				UML_AND(block, mem(&m_core->m_r[r]), I0, 0xffffff);
				UML_LABEL(block, resume);
				cold.push_back([&block, this, slow, resume, r, kind, &label] () {
					UML_LABEL(block, slow);
					// modulo M+1 (M from 1 to 7fff) natively, as calc_add_r_mode(): bit-reversed and multiple-wrap modes call it
					code_label const call = label++, low = label++, high = label++, done = label++;
					UML_MOV(block, I0, mem(&m_core->m_m[r]));
					UML_AND(block, I0, I0, 0xffff);
					UML_SUB(block, I0, I0, 1);
					UML_CMP(block, I0, 0x7ffe);
					UML_JMPc(block, COND_A, call);
					UML_MOV(block, mem(&m_core->m_drc_spill), I1);
					UML_MOV(block, I1, mem(&m_core->m_drc_mod_mask[r]));
					UML_XOR(block, I1, I1, 0xffffffff);
					UML_AND(block, I1, I1, mem(&m_core->m_r[r]));
					UML_MOV(block, I0, mem(&m_core->m_r[r]));
					if(kind == 1)
						UML_ADD(block, I0, I0, 1);
					else if(kind == 2)
						UML_SUB(block, I0, I0, 1);
					else if(kind == 3)
						UML_ADD(block, I0, I0, mem(&m_core->m_n[r]));
					else
						UML_SUB(block, I0, I0, mem(&m_core->m_n[r]));
					// as signed 24-bit numbers, in bits 31-8
					UML_SHL(block, I0, I0, 8);
					if(kind >= 3) {
						UML_TEST(block, mem(&m_core->m_n[r]), mem(&m_core->m_drc_mod_mask[r]));
						UML_JMPc(block, COND_Z, done);
					}
					UML_SHL(block, I1, I1, 8);
					UML_CMP(block, I0, I1);
					UML_JMPc(block, COND_GE, low);
					UML_ADD(block, I0, I0, mem(&m_core->m_drc_mod_size8[r]));
					UML_LABEL(block, low);
					UML_ADD(block, I1, I1, mem(&m_core->m_drc_mod_m8[r]));
					UML_CMP(block, I0, I1);
					UML_JMPc(block, COND_LE, high);
					UML_SUB(block, I0, I0, mem(&m_core->m_drc_mod_size8[r]));
					UML_LABEL(block, high);
					UML_LABEL(block, done);
					UML_SHR(block, I0, I0, 8);
					UML_MOV(block, mem(&m_core->m_r[r]), I0);
					UML_MOV(block, I1, mem(&m_core->m_drc_spill));
					UML_JMP(block, resume);
					UML_LABEL(block, call);
					UML_MOV(block, mem(&m_core->m_drc_arg0), r);
					if(kind == 1)
						UML_MOV(block, mem(&m_core->m_drc_arg1), 1);
					else if(kind == 2)
						UML_MOV(block, mem(&m_core->m_drc_arg1), 0xffffffff);
					else if(kind == 3)
						UML_MOV(block, mem(&m_core->m_drc_arg1), mem(&m_core->m_n[r]));
					else
						UML_SUB(block, mem(&m_core->m_drc_arg1), 0, mem(&m_core->m_n[r]));
					UML_CALLC(block, drc_add_r, this);
					UML_JMP(block, resume);
				});
			};
			// I0 = the word at the address in a, from the region its page was in when compiled, else the other one
			auto read = [&] (bool y, uml::parameter a, offs_t guess, bool exact) {
				fast_space &fs = y ? m_y : m_x;
				int const guessed = fs.native_region(guess);
				int const region = std::max(guessed, 0);
				if(!m_drc_regions[region] || (exact && guessed < 0)) {
					UML_MOV(block, mem(&m_core->m_drc_ea), a);
					UML_CALLC(block, y ? drc_read_y : drc_read_x, this);
					UML_MOV(block, I0, mem(&m_core->m_drc_val));
					return;
				}
				bool const other = m_drc_regions[region ^ 1];
				code_label const slow = label++, resume = label++;
				offs_t lo = 0, hi = 0;
				u32 *base = nullptr;
				bool const ranged = guessed >= 0 && fs.range(guess, false, lo, hi, base);
				if(ranged) {
					// the memory around the guess, in one piece
					uml::parameter idx = a;
					if(lo) {
						UML_SUB(block, I0, a, lo);
						idx = I0;
					}
					UML_CMP(block, idx, hi - lo);
					UML_JMPc(block, COND_AE, slow);
					UML_LOAD(block, I0, base, idx, SIZE_DWORD, SCALE_x4);
				} else {
					UML_SHR(block, I0, a, 8);
					UML_LOAD(block, I0, fs.native_read(region), I0, SIZE_DWORD, SCALE_x4);
					UML_CMP(block, I0, fast_space::NATIVE_NONE);
					UML_JMPc(block, COND_E, slow);
					UML_ADD(block, I0, I0, a);
					UML_LOAD(block, I0, reinterpret_cast<void *>(m_drc_regions[region]), I0, SIZE_DWORD, SCALE_x4);
				}
				UML_LABEL(block, resume);
				cold.push_back([&block, &label, &fs, this, slow, resume, y, a, region, other, ranged] () {
					code_label const call = label++, next = label++;
					UML_LABEL(block, slow);
					if(ranged) {
						UML_SHR(block, I0, a, 8);
						UML_LOAD(block, I0, fs.native_read(region), I0, SIZE_DWORD, SCALE_x4);
						UML_CMP(block, I0, fast_space::NATIVE_NONE);
						UML_JMPc(block, COND_E, next);
						UML_ADD(block, I0, I0, a);
						UML_LOAD(block, I0, reinterpret_cast<void *>(m_drc_regions[region]), I0, SIZE_DWORD, SCALE_x4);
						UML_JMP(block, resume);
					}
					UML_LABEL(block, next);
					if(other) {
						UML_SHR(block, I0, a, 8);
						UML_LOAD(block, I0, fs.native_read(region ^ 1), I0, SIZE_DWORD, SCALE_x4);
						UML_CMP(block, I0, fast_space::NATIVE_NONE);
						UML_JMPc(block, COND_E, call);
						UML_ADD(block, I0, I0, a);
						UML_LOAD(block, I0, reinterpret_cast<void *>(m_drc_regions[region ^ 1]), I0, SIZE_DWORD, SCALE_x4);
						UML_JMP(block, resume);
					}
					UML_LABEL(block, call);
					UML_MOV(block, mem(&m_core->m_drc_ea), a);
					UML_CALLC(block, y ? drc_read_y : drc_read_x, this);
					UML_MOV(block, I0, mem(&m_core->m_drc_val));
					UML_JMP(block, resume);
				});
			};
			// the word in v to the address in a
			auto write = [&] (bool y, uml::parameter a, uml::parameter v, offs_t guess, bool exact) {
				fast_space &fs = y ? m_y : m_x;
				int const guessed = fs.native_write_region(guess);
				int const region = std::max(guessed, 0);
				if(!m_drc_regions[region] || (exact && guessed < 0)) {
					UML_MOV(block, mem(&m_core->m_drc_ea), a);
					UML_MOV(block, mem(&m_core->m_drc_val), v);
					UML_CALLC(block, y ? drc_write_y : drc_write_x, this);
					return;
				}
				bool const other = m_drc_regions[region ^ 1];
				code_label const slow = label++, resume = label++;
				offs_t lo = 0, hi = 0;
				u32 *base = nullptr;
				bool const ranged = guessed >= 0 && fs.range(guess, true, lo, hi, base);
				if(ranged) {
					// the memory around the guess, in one piece
					uml::parameter idx = a;
					if(lo) {
						UML_SUB(block, I0, a, lo);
						idx = I0;
					}
					UML_CMP(block, idx, hi - lo);
					UML_JMPc(block, COND_AE, slow);
					UML_STORE(block, base, idx, v, SIZE_DWORD, SCALE_x4);
				} else {
					UML_SHR(block, I0, a, 8);
					UML_LOAD(block, I0, fs.native_write(region), I0, SIZE_DWORD, SCALE_x4);
					UML_CMP(block, I0, fast_space::NATIVE_NONE);
					UML_JMPc(block, COND_E, slow);
					UML_ADD(block, I0, I0, a);
					UML_STORE(block, reinterpret_cast<void *>(m_drc_regions[region]), I0, v, SIZE_DWORD, SCALE_x4);
				}
				UML_LABEL(block, resume);
				cold.push_back([&block, &label, &fs, this, slow, resume, y, a, v, region, other, ranged] () {
					code_label const call = label++, next = label++;
					UML_LABEL(block, slow);
					if(ranged) {
						UML_SHR(block, I0, a, 8);
						UML_LOAD(block, I0, fs.native_write(region), I0, SIZE_DWORD, SCALE_x4);
						UML_CMP(block, I0, fast_space::NATIVE_NONE);
						UML_JMPc(block, COND_E, next);
						UML_ADD(block, I0, I0, a);
						UML_STORE(block, reinterpret_cast<void *>(m_drc_regions[region]), I0, v, SIZE_DWORD, SCALE_x4);
						UML_JMP(block, resume);
					}
					UML_LABEL(block, next);
					if(other) {
						UML_SHR(block, I0, a, 8);
						UML_LOAD(block, I0, fs.native_write(region ^ 1), I0, SIZE_DWORD, SCALE_x4);
						UML_CMP(block, I0, fast_space::NATIVE_NONE);
						UML_JMPc(block, COND_E, call);
						UML_ADD(block, I0, I0, a);
						UML_STORE(block, reinterpret_cast<void *>(m_drc_regions[region ^ 1]), I0, v, SIZE_DWORD, SCALE_x4);
						UML_JMP(block, resume);
					}
					UML_LABEL(block, call);
					UML_MOV(block, mem(&m_core->m_drc_ea), a);
					UML_MOV(block, mem(&m_core->m_drc_val), v);
					UML_CALLC(block, y ? drc_write_y : drc_write_x, this);
					UML_JMP(block, resume);
				});
			};
			auto pre = [&] (u32 const *u, u32 opc, insn_ctx &ctx) {
				int iv[8] = { 0 };
				// where each address slot points now; exact for absolute addresses
				offs_t guess[5] = { 0 };
				bool exact[5] = { false };
				for(; *u; u++) {
					int const op = *u & 0xff, a = BIT(*u, 8, 8), b = BIT(*u, 16, 8), c = BIT(*u, 24, 8);
					switch(op) {
					case 1: iv[a] = BIT(opc, b, c & 0x7f) & ((c & 0x80) ? 7 : ~0); break;
					case 2: iv[a] = BIT(opc, b, c & 15) + (iv[c >> 4] >= 4 ? 0 : 4); break;
					case 3: UML_MOV(block, ireg(a), mem(&m_core->m_r[iv[b]])); guess[a] = m_core->m_r[iv[b]]; exact[a] = false; break;
					case 4: {
						int const mode = BIT(opc, b, c);
						if(mode)
							addr(iv[a], mode == 1 ? 3 : mode == 2 ? 2 : 1);
						break;
					}
					case 5: addr(iv[a], b); break;
					case 6:
						read(b, ireg(c), guess[c], exact[c]);
						UML_MOV(block, mem(a == 1 ? &m_core->m_tmp1 : &m_core->m_tmp2), I0);
						break;
					case 7: UML_MOV(block, ireg(a), mem(&ctx.exv)); guess[a] = ctx.exv; exact[a] = !m_drc_modified[(cur + 1) & 0xffffff]; break;
					case 8: UML_MOV(block, ireg(a), BIT(opc, b, c)); guess[a] = BIT(opc, b, c); exact[a] = true; break;
					case 9:
						if(b < 4)
							UML_MOV(block, ireg(a), mem(xy[b]));
						else {
							UML_DMOV(block, ireg(a), mem(b < 6 ? &m_core->m_a : &m_core->m_b));
							if(b & 1)
								UML_DSHR(block, ireg(a), ireg(a), 24);
							UML_AND(block, ireg(a), ireg(a), 0xffffff);
						}
						break;
					case 10: {
							// unscaled and in the 48-bit range, the limiter changes nothing
							code_label const slow = label++, resume = label++;
							UML_LOAD(block, I0, &m_core->m_mr, 0, SIZE_BYTE, SCALE_x1);
							UML_TEST(block, I0, MR_S0 | MR_S1);
							UML_JMPc(block, COND_NZ, slow);
							UML_DMOV(block, ireg(a), mem(b ? &m_core->m_b : &m_core->m_a));
							UML_DSHL(block, ireg(a), ireg(a), 8);
							UML_DSAR(block, ireg(a), ireg(a), 8);
							UML_DSHL(block, I0, ireg(a), 16);
							UML_DSAR(block, I0, I0, 16);
							UML_DCMP(block, I0, ireg(a));
							UML_JMPc(block, COND_NE, slow);
							UML_DSHR(block, ireg(a), ireg(a), 24);
							UML_AND(block, ireg(a), ireg(a), 0xffffff);
							UML_LABEL(block, resume);
							cold.push_back([&block, this, slow, resume, a, b, ireg] () {
								UML_LABEL(block, slow);
								UML_CALLC(block, b ? drc_limit_b : drc_limit_a, this);
								UML_MOV(block, ireg(a), mem(&m_core->m_drc_val));
								UML_JMP(block, resume);
							});
						}
						break;
					case 11: UML_MOV(block, mem(a == 1 ? &m_core->m_tmp1 : &m_core->m_tmp2), ireg(b)); break;
					case 12: opc = (opc & u[1]) | u[2]; u += 2; break;
					case 15: iv[a] = util::sext(bitswap<7>(opc, 16, 15, 14, 13, 12, 11, 6), 7); break;
					case 16: {
						// R plus an offset, modulo M, with R left as it is
						int const r = iv[b];
						s32 const o = iv[c];
						code_label const slow = label++, resume = label++;
						UML_CMP(block, mem(&m_core->m_drc_mod_on[r]), 0);
						UML_JMPc(block, COND_NE, slow);
						UML_ADD(block, ireg(a), mem(&m_core->m_r[r]), u32(o));
						UML_AND(block, ireg(a), ireg(a), 0xffffff);
						UML_LABEL(block, resume);
						cold.push_back([&block, this, slow, resume, a, r, o, ireg] () {
							UML_LABEL(block, slow);
							UML_MOV(block, mem(&m_core->m_drc_arg0), r);
							UML_MOV(block, mem(&m_core->m_drc_arg1), u32(o));
							UML_CALLC(block, drc_calc_add_r, this);
							UML_MOV(block, ireg(a), mem(&m_core->m_drc_val));
							UML_JMP(block, resume);
						});
						guess[a] = (m_core->m_r[r] + o) & 0xffffff;
						exact[a] = false;
						break;
					}
					case 17:
						UML_ADD(block, ireg(a), ireg(b), ireg(c));
						UML_AND(block, ireg(a), ireg(a), 0xffffff);
						guess[a] = (guess[b] + guess[c]) & 0xffffff;
						exact[a] = exact[b] && exact[c];
						break;
					case 13:
						write(b, ireg(c), a > 4 ? mem(a == 5 ? &m_core->m_tmp1 : &m_core->m_tmp2) : ireg(a), guess[c], exact[c]);
						break;
					case 14: {
						u32 *const src = b == 1 ? &m_core->m_tmp1 : &m_core->m_tmp2;
						if(a < 4) {
							UML_AND(block, I0, mem(src), 0xffffff);
							UML_MOV(block, mem(xy[a]), I0);
						} else {
							UML_DLOAD(block, I0, src, 0, SIZE_DWORD, SCALE_x4);
							UML_DSHL(block, I0, I0, 40);
							UML_DSAR(block, I0, I0, 16);
							UML_DAND(block, mem(a == 4 ? &m_core->m_a : &m_core->m_b), I0, 0xffffffffffffff);
						}
						break;
					}
					}
				}
			};
			for(u32 n = 0; n != DRC_MAX_SEQUENCE; n++) {
				if(n && (m_drcuml->hash_exists(0, cur) || block.maxinst() - block.instruction_count() < DRC_UML_PER_INSN + cold.size() * DRC_UML_PER_COLD)) {
					settle(flags);
					UML_HASHJMP(block, 0, cur, *m_nocode);
					break;
				}
				UML_HASH(block, 0, cur);

				u32 *const op = m_p.direct(cur);
				u32 *const ext = m_p.direct(cur + 1);
				decoded d;
				if(op)
					decode_slow(d, *op);
				// interpreted, then on to wherever it went, its address in I0
				auto interpret = [&block, this] (offs_t pc) {
					UML_MOV(block, mem(&m_core->m_pc), pc);
					UML_CALLC(block, drc_interpret, this);
					UML_LOAD(block, I0, &m_core->m_rep, 0, SIZE_BYTE, SCALE_x1);
					UML_LOAD(block, I1, &m_core->m_wait, 0, SIZE_BYTE, SCALE_x1);
					UML_OR(block, I0, I0, I1);
					UML_LOAD(block, I1, &m_core->m_irq_fast, 0, SIZE_BYTE, SCALE_x1);
					UML_OR(block, I0, I0, I1);
					UML_OR(block, I0, I0, mem(&m_core->m_drc_flush));
					block.append().exit(COND_NZ, EXECUTE_CONTINUE);
					UML_MOV(block, I0, mem(&m_core->m_pc));
					UML_CMP(block, mem(&m_core->m_icount), mem(&m_core->m_drc_icount_floor));
					block.append().exit(COND_LE, EXECUTE_OUT_OF_CYCLES);
				};
				if(!op || (d.ex && !ext)) {
					settle(flags);
					interpret(cur);
					UML_HASHJMP(block, 0, I0, *m_nocode);
					if(op)
						drc_mark_compiled(cur);
					break;
				}
				u32 const opcode = *op;
				u32 const len = d.ex ? 2 : 1;
				offs_t const next = (cur + len) & 0xffffff;
				u8 const props = d.props;
				drc_mark_compiled(cur);
				insn_ctx &ctx = m_drc_ctx[m_drc_ctx_used++];
				ctx.cpu = this;
				ctx.opcode = opcode;
				ctx.exv = d.ex ? (*ext & 0xffffff) : 0;
				// code that changes: compiled as it is now, interpreted when it differs
				if(m_drc_modified[cur]) {
					code_label const changed = label++;
					UML_LOAD(block, I0, op, 0, SIZE_DWORD, SCALE_x4);
					UML_CMP(block, I0, opcode);
					UML_JMPc(block, COND_NE, changed);
					cold.push_back([&block, &settle, interpret, this, changed, cur, f = flags] () mutable {
						UML_LABEL(block, changed);
						settle(f);
						interpret(cur);
						UML_HASHJMP(block, 0, I0, *m_nocode);
					});
				}
				if(d.ex) {
					drc_mark_compiled(cur + 1);
					// an extension word that changes is a variable: read it each time
					if(m_drc_modified[(cur + 1) & 0xffffff]) {
						UML_LOAD(block, I0, ext, 0, SIZE_DWORD, SCALE_x4);
						UML_AND(block, I0, I0, 0xffffff);
						UML_STORE(block, &ctx.exv, 0, I0, SIZE_DWORD, SCALE_x4);
					}
				}

				// the body, then the cycle count and the change of flow; at the end of an
				// active DO loop, loop_end() has set m_core->m_npc first
				// the ALU part, natively, unless a conditional move may skip it
				u32 const native = (props & PROP_SKIP) ? 0 : d.alu;
				auto body = [&] (bool looping, code_label done) {
					if(props & PROP_MR) {
						UML_LOAD(block, I0, &m_core->m_mr, 0, SIZE_BYTE, SCALE_x1);
						UML_AND(block, mem(&m_core->m_drc_mask), I0, 3);
					}
					if((d.first_props & PROP_CCR) && !(native && d.alu_first))
						settle(flags);
					if(d.ipar && !native && (d.ipar_props & PROP_CCR))
						settle(flags);
					if(props & PROP_PC)
						UML_MOV(block, mem(&m_core->m_pc), cur);
					// the interpreter takes a repeated instruction's address from m_core->m_npc
					if((props & (PROP_NPC | PROP_REP)) && !looping)
						UML_MOV(block, mem(&m_core->m_npc), next);
					if(props & PROP_SKIP)
						UML_STORE(block, &m_core->m_skip, 0, 0, SIZE_BYTE, SCALE_x1);
					if(d.pre_native)
						pre(&t_pre_uops[d.pre_native], opcode, ctx);
					else if(d.npar_native)
						pre(&t_npar_uops[d.npar_native], opcode, ctx);
					else if(d.first && !(native && d.alu_first))
						UML_CALLC(block, d.first, &ctx);
					if(native)
						alu(native, opcode);
					else if(d.ipar) {
						code_label const skip = label++;
						if(props & PROP_SKIP) {
							UML_LOAD(block, I0, &m_core->m_skip, 0, SIZE_BYTE, SCALE_x1);
							UML_CMP(block, I0, 0);
							UML_JMPc(block, COND_NE, skip);
						}
						UML_CALLC(block, d.ipar, &ctx);
						UML_LABEL(block, skip);
					}
					if(d.post_native)
						pre(&t_post_uops[d.post_native], opcode, ctx);
					else if(d.post) {
						if(d.post_props & PROP_CCR)
							settle(flags);
						UML_CALLC(block, d.post, &ctx);
					}

					bool const flow = looping || (props & PROP_NPC);
					if(!flow && !(props & (PROP_REP | PROP_WAIT | PROP_MR))) {
						// out of cycles, or something asked for a stop
						UML_SUB(block, mem(&m_core->m_icount), mem(&m_core->m_icount), 1);
						code_label const stop = label++;
						UML_CMP(block, mem(&m_core->m_icount), mem(&m_core->m_drc_icount_floor));
						UML_JMPc(block, COND_LE, stop);
						cold.push_back([&block, &settle, this, stop, next, f = flags] () mutable {
							UML_LABEL(block, stop);
							settle(f);
							UML_MOV(block, mem(&m_core->m_pc), next);
							UML_EXIT(block, EXECUTE_OUT_OF_CYCLES);
						});
						return;
					}
					settle(flags);
					UML_SUB(block, mem(&m_core->m_icount), mem(&m_core->m_icount), 1);

					UML_MOV(block, I0, flow ? mem(&m_core->m_npc) : uml::parameter(u64(next)));
					UML_MOV(block, mem(&m_core->m_pc), I0);
					if(props & (PROP_REP | PROP_WAIT)) {
						// REP and WAIT are the interpreter's
						UML_LOAD(block, I1, &m_core->m_rep, 0, SIZE_BYTE, SCALE_x1);
						UML_LOAD(block, I2, &m_core->m_wait, 0, SIZE_BYTE, SCALE_x1);
						UML_OR(block, I1, I1, I2);
						block.append().exit(COND_NZ, EXECUTE_INTERPRET);
					}
					// a lower interrupt mask: drc_run checks for interrupts
					if(props & PROP_MR) {
						UML_LOAD(block, I1, &m_core->m_mr, 0, SIZE_BYTE, SCALE_x1);
						UML_AND(block, I1, I1, 3);
						UML_CMP(block, I1, mem(&m_core->m_drc_mask));
						block.append().exit(COND_B, EXECUTE_CONTINUE);
					}
					UML_CMP(block, mem(&m_core->m_icount), mem(&m_core->m_drc_icount_floor));
					block.append().exit(COND_LE, EXECUTE_OUT_OF_CYCLES);
					if(flow) {
						UML_CMP(block, I0, next);
						UML_JMPc(block, COND_E, done);
						UML_HASHJMP(block, 0, I0, *m_nocode);
					}
				};

				code_label const done = label++;
				if(m_drc_loop_ends[cur] || (d.ex && m_drc_loop_ends[(cur + 1) & 0xffffff])) {
					// LA names this instruction: the end of a DO loop when LF is set
					code_label const plain = label++;
					code_label const at_end = label++;
					UML_CMP(block, mem(&m_core->m_la), cur);
					UML_JMPc(block, COND_E, at_end);
					if(d.ex) {
						UML_CMP(block, mem(&m_core->m_la), (cur + 1) & 0xffffff);
						UML_JMPc(block, COND_E, at_end);
					}
					UML_JMP(block, plain);
					UML_LABEL(block, at_end);
					UML_LOAD(block, I0, &m_core->m_mr, 0, SIZE_BYTE, SCALE_x1);
					UML_TEST(block, I0, MR_LF);
					UML_JMPc(block, COND_Z, plain);
					UML_MOV(block, mem(&m_core->m_npc), next);
					{
						// another pass: LC down, back to the start; the last pass and FV are loop_end()'s
						code_label const last = label++, resume = label++;
						UML_LOAD(block, I0, &m_core->m_emr, 0, SIZE_BYTE, SCALE_x1);
						UML_TEST(block, I0, EMR_FV);
						UML_JMPc(block, COND_NZ, last);
						UML_CMP(block, mem(&m_core->m_lc), 1);
						UML_JMPc(block, COND_BE, last);
						UML_SUB(block, mem(&m_core->m_lc), mem(&m_core->m_lc), 1);
						UML_AND(block, I0, mem(&m_core->m_sp), 15);
						UML_LOAD(block, I0, m_core->m_stackh.data(), I0, SIZE_DWORD, SCALE_x4);
						UML_MOV(block, mem(&m_core->m_npc), I0);
						UML_LABEL(block, resume);
						cold.push_back([&block, this, last, resume] () {
							UML_LABEL(block, last);
							UML_CALLC(block, drc_loop_end, this);
							UML_JMP(block, resume);
						});
					}
					// computing the flags again on the way out of this path changes nothing
					int const before = flags;
					body(true, done);
					flags = before;
					UML_LABEL(block, plain);
				}
				body(false, done);
				UML_LABEL(block, done);

				cur = next;
				if(n == DRC_MAX_SEQUENCE - 1) {
					settle(flags);
					UML_HASHJMP(block, 0, cur, *m_nocode);
				}
			}
			for(auto &c : cold)
				c();
			block.end();
			return;
		} catch(drcuml_block::abort_compilation &) {
			drc_flush();
		}
	}
}

void dsp563xx_device::drc_fast_irq_after(void *param)
{
	static_cast<dsp563xx_device *>(param)->fast_irq_after();
}

// The words of a fast interrupt, as the interpreter runs them: plain instructions only, through
// their handlers, the interrupt's end checked after each
void dsp563xx_device::drc_compile_fast(offs_t pc)
{
	using namespace uml;

	if(m_drc_ctx_used + 2 > DRC_CONTEXTS)
		drc_flush();

	for(;;) {
		try {
			drcuml_block &block(m_drcuml->begin_block(128));
			offs_t cur = pc;
			UML_HASH(block, 1, pc);
			for(int n = 0; n != 2; n++) {
				u32 *const op = m_p.direct(cur);
				u32 *const ext = m_p.direct(cur + 1);
				decoded d;
				if(op)
					decode_slow(d, *op);
				if(!op || m_drc_modified[cur] || (d.ex && (!ext || m_drc_modified[(cur + 1) & 0xffffff])) ||
				   (d.props & (PROP_NPC | PROP_REP | PROP_WAIT | PROP_MR)) ||
				   m_drc_loop_ends[cur] || (d.ex && m_drc_loop_ends[(cur + 1) & 0xffffff])) {
					UML_EXIT(block, n ? EXECUTE_CONTINUE : EXECUTE_INTERPRET);
					break;
				}
				offs_t const next = (cur + (d.ex ? 2 : 1)) & 0xffffff;
				drc_mark_compiled(cur);
				if(d.ex)
					drc_mark_compiled(cur + 1);
				insn_ctx &ctx = m_drc_ctx[m_drc_ctx_used++];
				ctx.cpu = this;
				ctx.opcode = *op;
				ctx.exv = d.ex ? (*ext & 0xffffff) : 0;
				if(d.props & PROP_PC)
					UML_MOV(block, mem(&m_core->m_pc), cur);
				UML_MOV(block, mem(&m_core->m_npc), next);
				if(d.props & PROP_SKIP)
					UML_STORE(block, &m_core->m_skip, 0, 0, SIZE_BYTE, SCALE_x1);
				if(d.first)
					UML_CALLC(block, d.first, &ctx);
				if(d.ipar) {
					if(d.props & PROP_SKIP) {
						UML_LOAD(block, I0, &m_core->m_skip, 0, SIZE_BYTE, SCALE_x1);
						UML_CMP(block, I0, 0);
						UML_CALLCc(block, COND_E, d.ipar, &ctx);
					} else
						UML_CALLC(block, d.ipar, &ctx);
				}
				if(d.post)
					UML_CALLC(block, d.post, &ctx);
				UML_SUB(block, mem(&m_core->m_icount), mem(&m_core->m_icount), 1);
				UML_MOV(block, mem(&m_core->m_pc), next);
				UML_CALLC(block, drc_fast_irq_after, this);
				if(n) {
					UML_EXIT(block, EXECUTE_CONTINUE);
					break;
				}
				// on to the second word while the interrupt goes on
				UML_LOAD(block, I0, &m_core->m_irq_fast, 0, SIZE_BYTE, SCALE_x1);
				UML_CMP(block, I0, 0);
				block.append().exit(COND_E, EXECUTE_CONTINUE);
				UML_CMP(block, mem(&m_core->m_icount), mem(&m_core->m_drc_icount_floor));
				block.append().exit(COND_LE, EXECUTE_OUT_OF_CYCLES);
				UML_CMP(block, mem(&m_core->m_pc), next);
				block.append().exit(COND_NE, EXECUTE_CONTINUE);
				cur = next;
			}
			block.end();
			return;
		} catch(drcuml_block::abort_compilation &) {
			drc_flush();
		}
	}
}

void dsp563xx_device::drc_run()
{
	bool interpret = false;
	m_drc_running = true;
	while(m_core->m_icount > 0) {
		m_core->m_drc_icount_floor = 0;
		if(m_core->m_drc_flush) {
			drc_flush();
			m_core->m_drc_flush = 0;
		}
		// compiled code leaves interrupts to here
		if((m_core->m_irq_pending[0] || m_core->m_irq_pending[1]) && !m_core->m_rep && !m_core->m_irq_fast && !interpret)
			irq_check();
		if(m_core->m_irq_fast && !interpret && !m_core->m_rep && !m_core->m_wait) {
			switch(m_drcuml->execute(*m_fast_entry)) {
			case EXECUTE_MISSING_FAST:
				drc_compile_fast(m_core->m_pc);
				break;
			case EXECUTE_INTERPRET:
				interpret = true;
				break;
			}
			continue;
		}
		if(interpret || m_core->m_rep || m_core->m_irq_fast || m_core->m_wait) {
			interpret = false;
			bool const more = drc_step();
			if(!more)
				break;
			continue;
		}
		switch(m_drcuml->execute(*m_entry)) {
		case EXECUTE_MISSING_CODE:
			drc_compile(m_core->m_pc);
			break;
		case EXECUTE_INTERPRET:
			interpret = true;
			break;
		}
	}
	m_core->m_drc_icount_floor = 0;
	m_drc_running = false;
}
