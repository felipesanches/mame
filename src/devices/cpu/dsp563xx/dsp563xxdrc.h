// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP 563xx recompiler

#ifndef MAME_CPU_DSP563XX_DSP563XXDRC_H
#define MAME_CPU_DSP563XX_DSP563XXDRC_H

#pragma once

#include "dsp563xx.h"
#include "dsp563xx-native.h"

#include "cpu/drcuml.h"

#include <array>
#include <memory>
#include <vector>

class dsp563xx_recompiler {
public:
	dsp563xx_recompiler(dsp563xx_device &cpu) ATTR_COLD;
	~dsp563xx_recompiler();

	void run();
	void reset() ATTR_COLD;
	void post_load() ATTR_COLD;

	// the run stops after this instruction, at the next check of the cycle count
	void stop_soon();
	void modulo_changed(int index);
	void loop_address_changed(offs_t address);

private:
	// what compiled code returns to run()
	enum {
		EXECUTE_OUT_OF_CYCLES,
		EXECUTE_MISSING_CODE,
		EXECUTE_INTERPRET,
		EXECUTE_CONTINUE,
		EXECUTE_MISSING_FAST
	};

	// defined in dsp563xxdrc.cpp
	enum lazy_flags : u32;
	struct drc_state;
	enum cold_kind : u8;
	struct cold_path;
	struct drc_insn;

	static constexpr u32 CACHE_SIZE = 32 * 1024 * 1024;
	static constexpr u32 MAX_SEQUENCE = 64;
	// UML room a block keeps for one more instruction and per out-of-line path, with a margin
	static constexpr u32 UML_PER_INSN = 1024;
	static constexpr u32 UML_PER_COLD = 128;
	static constexpr u32 INSNS = 0x10000;

	dsp563xx_device &m_cpu;
	dsp563xx_core_state *m_core;
	drc_state *m_state;
	std::unique_ptr<drcuml_state> m_drcuml;
	uml::code_handle *m_entry, *m_nocode, *m_fast_entry, *m_fast_nocode;
	// the operands of the compiled instructions' handlers, in the cache
	dsp563xx_insn *m_insns;
	u32 m_insns_used;
	// per word of P: compiled, written since it was; per page: writes through X or Y watched
	std::vector<bool> m_compiled, m_modified, m_watched;
	// addresses LA has named
	std::vector<bool> m_loop_ends;
	bool m_running, m_retap, m_tapping;
	// the two regions of host memory compiled code reaches X and Y memory in
	std::array<uintptr_t, 2> m_regions;
	util::notifier_subscription m_p_subscription, m_x_subscription, m_y_subscription;
	memory_passthrough_handler m_p_tap;

	// while compiling a block
	drcuml_block *m_block;
	uml::code_label m_next_label;
	std::vector<cold_path> m_cold;
	lazy_flags m_flags;

	// the C functions compiled code calls: param is the recompiler
	static void c_interpret(void *param);
	static void c_interrupt_flow(void *param);
	static void c_loop_end(void *param);
	// Space: 0 X, 1 Y; Acc: 0 A, 1 B
	template <int Space> static void c_read(void *param);
	template <int Space> static void c_write(void *param);
	static void c_add_r(void *param);
	static void c_calc_add_r(void *param);
	template <int Acc> static void c_limit(void *param);
	static void c_flags_mpy(void *param);
	static void c_flags_add(void *param);
	static void c_flags_rnd(void *param);
	void flags(bool carry);

	void map_changed();
	void tap();
	void code_written(offs_t address, u32 data, bool partial);
	void mark_compiled(offs_t address);
	void flush();
	void decode(drc_insn &insn, offs_t pc, u32 opcode);

	// compiling
	void alloc_handle(uml::code_handle *&handle, const char *name);
	void emit_exit_stub(uml::code_handle &handle, int code);
	uml::code_label new_label() { return m_next_label++; }
	void compile(offs_t pc);
	void compile_fast(offs_t pc);
	void emit_settle_flags(lazy_flags &flags);
	void emit_keep_carry();
	void emit_load24(uml::parameter dst, int reg, int shift);
	void emit_load56(uml::parameter dst, u64 *acc);
	void emit_alu(const dsp563xx_native::alu &alu, u32 opcode);
	void emit_multiply(const dsp563xx_native::alu &alu, u32 opcode);
	void emit_add(const dsp563xx_native::alu &alu);
	void emit_asr(const dsp563xx_native::alu &alu);
	void emit_abs_neg(const dsp563xx_native::alu &alu);
	void emit_round_multiply(const dsp563xx_native::alu &alu, u32 opcode);
	void emit_tfr(const dsp563xx_native::alu &alu);
	void emit_tst(const dsp563xx_native::alu &alu);
	void emit_add_delta(uml::parameter dst, int r, dsp563xx_native::uop_update update);
	void emit_update_r(int r, dsp563xx_native::uop_update update);
	void emit_read(int space, uml::parameter address, offs_t predicted_address, bool address_is_constant);
	void emit_write(int space, uml::parameter address, uml::parameter value, offs_t predicted_address, bool address_is_constant);
	void emit_native_access(int space, bool write, uml::parameter address, uml::parameter value, int region, uml::code_label miss);
	void emit_uops(const dsp563xx_native::uop *u, const drc_insn &insn, dsp563xx_insn &operands);
	void emit_interpret(offs_t pc);
	void emit_loop_end(const drc_insn &insn);
	void emit_body(const drc_insn &insn, dsp563xx_insn &operands, bool looping, uml::code_label done);
	void emit_cold(const cold_path &cold);
	void emit_cold_modulo(const cold_path &cold);
	void emit_cold_access(const cold_path &cold, bool write);
};

#endif // MAME_CPU_DSP563XX_DSP563XXDRC_H
