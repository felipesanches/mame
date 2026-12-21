// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP 563xx recompiler

#ifndef MAME_CPU_DSP563XX_DSP563XXDRC_H
#define MAME_CPU_DSP563XX_DSP563XXDRC_H

#pragma once

#include "dsp563xx.h"
#include "dsp563xx-native.h"

#include "cpu/drcuml.h"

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
	util::notifier_subscription m_p_subscription;
	memory_passthrough_handler m_p_tap;

	// while compiling a block
	drcuml_block *m_block;
	uml::code_label m_next_label;
	std::vector<cold_path> m_cold;

	// the C functions compiled code calls: param is the recompiler
	static void c_interpret(void *param);
	static void c_interrupt_flow(void *param);
	static void c_loop_end(void *param);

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
	void emit_interpret(offs_t pc);
	void emit_loop_end(const drc_insn &insn);
	void emit_body(const drc_insn &insn, dsp563xx_insn &operands, bool looping, uml::code_label done);
	void emit_cold(const cold_path &cold);
};

#endif // MAME_CPU_DSP563XX_DSP563XXDRC_H
