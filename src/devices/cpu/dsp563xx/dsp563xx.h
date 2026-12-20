// license:BSD-3-Clause
// copyright-holders:Olivier Galibert

// DSP 563xx base emulation

#ifndef MAME_CPU_DSP563XX_DSP563XX_H
#define MAME_CPU_DSP563XX_DSP563XX_H

#pragma once

#include "hi08.h"
#include "shi.h"

#include "cpu/drcuml.h"

#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

enum {
	DSP563XX_PC, DSP563XX_LA, DSP563XX_LC,
	DSP563XX_SR, DSP563XX_EMR, DSP563XX_MR, DSP563XX_CCR, DSP563XX_OMR,
	DSP563XX_SSH, DSP563XX_SSL, DSP563XX_VBA, DSP563XX_EP,
	DSP563XX_A, DSP563XX_B, DSP563XX_A0, DSP563XX_A1, DSP563XX_A2, DSP563XX_B0, DSP563XX_B1, DSP563XX_B2,
	DSP563XX_X0, DSP563XX_X1, DSP563XX_Y0, DSP563XX_Y1, DSP563XX_X, DSP563XX_Y,
	DSP563XX_R0, DSP563XX_R1, DSP563XX_R2, DSP563XX_R3, DSP563XX_R4, DSP563XX_R5, DSP563XX_R6, DSP563XX_R7,
	DSP563XX_N0, DSP563XX_N1, DSP563XX_N2, DSP563XX_N3, DSP563XX_N4, DSP563XX_N5, DSP563XX_N6, DSP563XX_N7,
	DSP563XX_M0, DSP563XX_M1, DSP563XX_M2, DSP563XX_M3, DSP563XX_M4, DSP563XX_M5, DSP563XX_M6, DSP563XX_M7,
	DSP563XX_SP, DSP563XX_SC,
};

class dsp563xx_device : public cpu_device {
public:
	enum {
		AS_P = AS_PROGRAM,
		AS_X = AS_DATA,
		AS_Y = AS_IO,
	};

	void set_hard_omr(u8 mode);

	void hi08_w(offs_t offset, u8 data) { m_hi08->write(offset, data); }
	u8 hi08_r(offs_t offset)            { return m_hi08->read(offset); }

	void ss_w(int state)   { m_shi->ss_w(state); }
	void sck_w(int state)  { m_shi->sck_w(state); }
	void mosi_w(int state) { m_shi->mosi_w(state); }
	auto miso_callback()   { return m_miso_callback.bind(); }
	auto hreq_callback()   { return m_hreq_callback.bind(); }
	auto hi08_hreq_callback() { return m_hi08_hreq_callback.bind(); }
	auto hi08_hrrq_callback() { return m_hi08_hrrq_callback.bind(); }

	// Interrupt request from an on-chip peripheral, by vector offset from VBA
	// ($10-$fe, even); the request stays pending until serviced or withdrawn
	void irq_set(u8 vector, bool state);

protected:
	enum {
		CCR_C = 0x01,
		CCR_V = 0x02,
		CCR_Z = 0x04,
		CCR_N = 0x08,
		CCR_U = 0x10,
		CCR_E = 0x20,
		CCR_L = 0x40,
		CCR_S = 0x80,

		MR_S0 = 0x04,
		MR_S1 = 0x08,
		MR_SC = 0x20,
		MR_DM = 0x40,
		MR_LF = 0x80,

		EMR_FV = 0x01,
		EMR_SA = 0x02,
		EMR_CE = 0x08,
		EMR_SM = 0x10,
		EMR_RM = 0x20,
	};

	static const u16 t_ipar[0x100];
	static const u16 t_move[0x10000];
	static const u16 t_npar[0x100000];

	static const u64 t_move_ex[40];
	static const u64 t_npar_ex[73];

	dsp563xx_device(const machine_config &mconfig, device_type type, const char *tag, device_t *owner, u32 clock,
					address_map_constructor map_p, address_map_constructor map_x, address_map_constructor map_y);

	virtual void device_start() override ATTR_COLD;
	virtual void device_post_load() override ATTR_COLD;
	virtual void device_reset() override ATTR_COLD;

	virtual u32 execute_min_cycles() const noexcept override { return 1; }
	virtual u32 execute_max_cycles() const noexcept override { return 5; }
	virtual void execute_run() override;
	virtual space_config_vector memory_space_config() const override;
	virtual void state_import(const device_state_entry &entry) override;
	virtual void state_export(const device_state_entry &entry) override;
	virtual void state_string_export(const device_state_entry &entry, std::string &str) const override;
	virtual std::unique_ptr<util::disasm_interface> create_disassembler() override;

	virtual u32 get_reset_vector() const = 0;

	// IPL (0-2) of a peripheral interrupt vector from IPRC/IPRP, or -1 when disabled
	virtual int irq_level(u8 vector) const;
	// a peripheral interrupt was accepted, for sources whose flag clears on service
	virtual void irq_ack(u8 vector);
	static int ipr_level(u32 ipr, int shift) { u32 v = (ipr >> shift) & 3; return v ? int(v) - 1 : -1; }
	void irq_check();

	u32 iprc_r() { return m_core->m_iprc; }
	void iprc_w(u32 data) { m_core->m_iprc = data & 0xffffff; drc_attention(); }
	u32 iprp_r() { return m_core->m_iprp; }
	void iprp_w(u32 data) { m_core->m_iprp = data & 0xffffff; drc_attention(); }

	// DMA status (family manual 10.5.3.7): no DMA channel is modelled, so all six read as done and
	// idle, as after reset
	u32 dstr_r() { return 0x00003f; }

	// what a handler works on: the recompiler keeps one per compiled instruction
	struct insn_ctx {
		dsp563xx_device *cpu;
		u32 opcode, exv;
	};
	using op_fn = void (*)(void *ctx);
	static const op_fn t_op_ipar[], t_op_pre_move[], t_op_post_move[], t_op_npar[];
	enum : u8 {
		PROP_PC = 0x01,
		PROP_NPC = 0x02,
		PROP_SKIP = 0x04,
		PROP_REP = 0x08,
		PROP_WAIT = 0x10,
		PROP_MR = 0x20,
		PROP_CCR = 0x40
	};
	static const u8 t_op_ipar_props[], t_op_pre_move_props[], t_op_post_move_props[], t_op_npar_props[];
	static const u32 t_op_ipar_alu[], t_op_npar_alu[];
	static const u16 t_op_post_move_native[], t_op_pre_move_native[], t_op_npar_native[];
	static const u32 t_pre_uops[], t_post_uops[], t_npar_uops[];
	template<u16 K> void op_ipar();
	template<u16 K> void op_pre_move(u32 opcode, u32 exv);
	template<u16 K> void op_post_move(u32 opcode, u32 exv);
	template<u16 K> void op_npar(u32 opcode, u32 exv);
	template<u16 K> static void call_ipar(void *ctx) { static_cast<insn_ctx *>(ctx)->cpu->op_ipar<K>(); }
	template<u16 K> static void call_pre_move(void *ctx) { auto &c = *static_cast<insn_ctx *>(ctx); c.cpu->op_pre_move<K>(c.opcode, c.exv); }
	template<u16 K> static void call_post_move(void *ctx) { auto &c = *static_cast<insn_ctx *>(ctx); c.cpu->op_post_move<K>(c.opcode, c.exv); }
	template<u16 K> static void call_npar(void *ctx) { auto &c = *static_cast<insn_ctx *>(ctx); c.cpu->op_npar<K>(c.opcode, c.exv); }

	void unhandled(const char *inst);

	void do_miso(int state);
	void do_hreq(int state);
	void do_hi08_hreq(int state);
	void do_hi08_hrrq(int state);

	optional_device<hi08_device> m_hi08;
	optional_device<dsp5636x_shi_device> m_shi;
	devcb_write_line m_hreq_callback, m_miso_callback;
	devcb_write_line m_hi08_hreq_callback, m_hi08_hrrq_callback;

	address_space_config m_p_config, m_x_config, m_y_config;

	// Accesses plain memory through per-page pointers, everything else
	// (peripherals, taps, unmapped space) through the address space
	class fast_space {
	public:
		void set(address_space &space) ATTR_COLD;

		// the word in plain memory at address, or nullptr
		u32 *direct(offs_t address);

		// writes to a watched page call back first
		void watch(offs_t address, std::function<void (offs_t, u32)> callback);

		// For the recompiler: per region, the word offset of each page of plain memory from the
		// region's base, less the page's first address, or NATIVE_NONE
		static constexpr u32 NATIVE_NONE = 0x80000000;
		static constexpr offs_t NATIVE_PAGES = 1 << 16;
		void native(std::array<uintptr_t, 2> *regions, u32 *const read[2], u32 *const write[2]) ATTR_COLD;
		int native_region(offs_t address);
		int native_write_region(offs_t address);
		// the addresses [lo, hi) around address that are plain memory in one piece, from base
		bool range(offs_t address, bool write, offs_t &lo, offs_t &hi, u32 *&base);
		u32 *native_read(int region) const { return m_nread[region]; }
		u32 *native_write(int region) const { return m_nwrite[region]; }

		ATTR_FORCE_INLINE u32 read_dword(offs_t address) {
			u32 *const p = m_read[(address & 0xffffff) >> PAGE_BITS];
			return p ? p[address & PAGE_MASK] : read_slow(address);
		}

		ATTR_FORCE_INLINE void write_dword(offs_t address, u32 data) {
			u32 *const p = m_write[(address & 0xffffff) >> PAGE_BITS];
			if(p)
				p[address & PAGE_MASK] = data;
			else
				write_slow(address, data);
		}

	private:
		static constexpr int PAGE_BITS = 8;
		static constexpr offs_t PAGE_MASK = (1 << PAGE_BITS) - 1;
		static constexpr offs_t PAGES = 1 << (24 - PAGE_BITS);

		address_space *m_space;
		memory_access<24, 2, -2, ENDIANNESS_LITTLE>::specific m_access;
		std::unique_ptr<u32 *[]> m_read, m_write;
		std::unique_ptr<bool[]> m_read_slow, m_write_slow, m_watched;
		// per page: bit 0 read, bit 1 write, backed by a memory bank
		std::unique_ptr<u8[]> m_banked;
		bool m_banks_found = false;
		std::function<void (offs_t, u32)> m_watch_callback;
		util::notifier_subscription m_subscription;
		std::array<uintptr_t, 2> *m_regions = nullptr;
		u32 *m_nread[2] = { nullptr, nullptr }, *m_nwrite[2] = { nullptr, nullptr };

		int region_of(u32 const *p);
		void native_page(offs_t page);

		u32 read_slow(offs_t address);
		void write_slow(offs_t address, u32 data);
		void find_banks();
		u32 *map_page(offs_t page, bool write);
		void flush(read_or_write mode);
	};

	fast_space m_p, m_x, m_y;

	// the CPU state, in the recompiler's cache when it runs, so that its code reaches it with short offsets
	struct core_state {
		u64 m_temp;
		u64 m_a, m_b;
		u32 m_tmp1, m_tmp2;
		std::array<u32, 16> m_stackh, m_stackl;
		u32 m_pc, m_la, m_lc, m_temp_lc, m_vba;
		u32 m_x0, m_x1, m_y0, m_y1;
		u32 m_ep;
		u32 m_omr;
		u32 m_sp, m_sz;
		std::array<u32, 8> m_r, m_m, m_n;
		u32 m_npc;
		u8 m_sc, m_emr, m_mr, m_ccr;
		u8 m_ifcc_ccr; // saved CCR for ifcc (restored in post-move)
		bool m_skip;
		u32 m_iprc, m_iprp;
		u64 m_irq_pending[2];
		u64 m_irq_none[2];
		u32 m_irq_none_iprc, m_irq_none_iprp;
		int m_irq_none_mask;
		u32 m_irq_return, m_irq_vector, m_irq_sp;
		u8 m_irq_ipl;
		bool m_irq_fast;
		bool m_rep;
		bool m_wait;
		int m_icount;
		u32 m_drc_flush;
		int m_drc_icount_floor;
		// the last natively computed ALU result whose flags are not in CCR yet
		u64 m_lz_r, m_lz_c, m_lz_l;
		// set by each native operation, cleared once its flags are in CCR: code entered from elsewhere finds it clear
		u32 m_lz_kind;
		// arguments and results of the recompiled code's slow paths
		u32 m_drc_ea, m_drc_val, m_drc_arg0, m_drc_arg1;
		// modulo addressing for the recompiled code: the mask, and M and M+1 shifted into bits 31-8
		std::array<u32, 8> m_drc_mod_mask, m_drc_mod_m8, m_drc_mod_size8, m_drc_mod_on;
		u32 m_drc_spill, m_drc_mask;
	};
	core_state *m_core;
	core_state m_local_core;

	u8 m_hard_omr;

	// first is the pre-move or the non-parallel instruction
	struct decoded {
		u32 opcode;
		bool ex;
		u8 props, first_props, ipar_props, post_props;
		u32 alu;
		u16 post_native, pre_native, npar_native;
		bool alu_first;
		op_fn first, ipar, post;
	};
	static constexpr u32 DECODE_CACHE_SIZE = 0x2000;
	std::unique_ptr<decoded[]> m_decode_cache;

	ATTR_FORCE_INLINE const decoded &decode(u32 opcode) {
		decoded &d = m_decode_cache[(m_core->m_pc ^ (m_core->m_pc >> 12)) & (DECODE_CACHE_SIZE - 1)];
		if(d.opcode != opcode)
			decode_slow(d, opcode);
		return d;
	}
	void decode_slow(decoded &d, u32 opcode);
	void loop_end();
	template<bool Debug> bool step();
	template<bool Debug> void run();

	// recompiler
	enum {
		EXECUTE_OUT_OF_CYCLES = 0,
		EXECUTE_MISSING_CODE = 1,
		EXECUTE_INTERPRET = 4,
		EXECUTE_CONTINUE = 5,
		EXECUTE_MISSING_FAST = 6
	};
	static constexpr u32 DRC_CACHE_SIZE = 32 * 1024 * 1024;
	static constexpr u32 DRC_MAX_SEQUENCE = 64;
	// UML room a block keeps for one more instruction and per out-of-line path (seen: 181 and 35)
	static constexpr u32 DRC_UML_PER_INSN = 1024;
	static constexpr u32 DRC_UML_PER_COLD = 128;
	static constexpr u32 DRC_CONTEXTS = 0x10000;
	std::unique_ptr<drcuml_state> m_drcuml;
	uml::code_handle *m_entry, *m_nocode, *m_out_of_cycles, *m_interp, *m_flush_exit, *m_fast_entry, *m_fast_nocode;
	insn_ctx *m_drc_ctx;
	std::vector<bool> m_drc_compiled, m_drc_modified, m_drc_watched, m_drc_loop_ends;
	u32 m_drc_ctx_used;
	bool m_drc_running, m_drc_retap, m_drc_tapping;
	std::array<uintptr_t, 2> m_drc_regions;
	util::notifier_subscription m_drc_p_subscription, m_drc_x_subscription, m_drc_y_subscription;
	memory_passthrough_handler m_drc_p_tap;

	void drc_modulo(int index) {
		m_core->m_drc_mod_mask[index] = calc_modulo_mask(m_core->m_m[index]);
		m_core->m_drc_mod_m8[index] = m_core->m_m[index] << 8;
		m_core->m_drc_mod_size8[index] = (m_core->m_m[index] + 1) << 8;
		m_core->m_drc_mod_on[index] = (m_core->m_m[index] & 0xffff) != 0xffff;
	}
	void drc_map_changed();
	void drc_tap();
	void drc_init() ATTR_COLD;
	void drc_flush();
	void drc_compile(offs_t pc);
	void drc_compile_fast(offs_t pc);
	void fast_irq_after();
	void drc_run();
	bool drc_step();
	void drc_code_written(offs_t address, u32 data);
	void drc_new_loop_end(offs_t address);
	// the run stops after this instruction, at the next check of the cycle count
	void drc_attention() {
		if(m_drc_running)
			m_core->m_drc_icount_floor = m_core->m_icount;
	}
	void drc_mark_compiled(offs_t address);
	static void drc_interpret(void *param);
	static void drc_fast_irq_after(void *param);
	static void drc_loop_end(void *param);
	static void drc_flags_mpy(void *param);
	static void drc_read_x(void *param);
	static void drc_read_y(void *param);
	static void drc_write_x(void *param);
	static void drc_write_y(void *param);
	static void drc_add_r(void *param);
	static void drc_calc_add_r(void *param);
	static void drc_limit_a(void *param);
	static void drc_limit_b(void *param);
	static void drc_flags_add(void *param);
	static void drc_flags_rnd(void *param);
	void drc_flags(bool carry);

	inline void set_a(u64 v) { m_core->m_a = v & 0xffffffffffffff; }
	inline void set_ah(u32 v) { set_a(u64(util::sext(v, 24)) << 24); }
	inline void set_af(u8 v) { m_core->m_a = (u64(util::sext(v, 8)) << 40) & 0xffffffffffffff; }
	inline void set_a2(u8 v) { m_core->m_a = (m_core->m_a & 0x00ffffffffffff) | (u64(v) << 48); }
	inline u64 tfr56(u32 v24) const { u64 se = util::sext(v24, 24); return (se << 24) & 0xffffffffffffff; } // tfr 24bit->acc (a1 field + sign byte, a0=0)
	inline void set_a1(u32 v) { m_core->m_a = (m_core->m_a & 0xff000000ffffff) | (u64(v & 0xffffff) << 24); }
	inline void set_a0(u32 v) { m_core->m_a = (m_core->m_a & 0xffffffff000000) | u64(v & 0xffffff); }
	inline void set_a10(u64 v) { set_a(util::sext(v, 48)); }
	inline void set_al(u64 v) { set_a(util::sext(v, 48)); }
	inline void set_b(u64 v) { m_core->m_b = v & 0xffffffffffffff; }
	inline void set_bh(u32 v) { set_b(u64(util::sext(v, 24)) << 24); }
	inline void set_bf(u64 v) { m_core->m_b = (u64(util::sext(v, 8)) << 40) & 0xffffffffffffff; }
	inline void set_b2(u8 v) { m_core->m_b = (m_core->m_b & 0x00ffffffffffff) | (u64(v) << 48); }
	inline void set_b1(u32 v) { m_core->m_b = (m_core->m_b & 0xff000000ffffff) | (u64(v & 0xffffff) << 24); }
	inline void set_b0(u32 v) { m_core->m_b = (m_core->m_b & 0xffffffff000000) | u64(v & 0xffffff); }
	inline void set_b10(u64 v) { set_b(util::sext(v, 48)); }
	inline void set_bl(u64 v) { set_b(util::sext(v, 48)); }
	inline void set_ab(u64 v) { set_ah(v >> 24); set_bh(v); }
	inline void set_ba(u64 v) { set_bh(v >> 24); set_ah(v); }
	inline void set_x0(u32 v) { m_core->m_x0 = v & 0xffffff; }
	inline void set_x0f(u8 v) { m_core->m_x0 = u32(v) << 16; }
	inline void set_x1(u32 v) { m_core->m_x1 = v & 0xffffff; }
	inline void set_x1f(u8 v) { m_core->m_x1 = u32(v) << 16; }
	inline void set_y0(u32 v) { m_core->m_y0 = v & 0xffffff; }
	inline void set_y0f(u8 v) { m_core->m_y0 = u32(v) << 16; }
	inline void set_y1(u32 v) { m_core->m_y1 = v & 0xffffff; }
	inline void set_y1f(u8 v) { m_core->m_y1 = u32(v) << 16; }
	inline void set_x(u64 v) { m_core->m_x1 = v >> 24; m_core->m_x0 = v & 0xffffff; }
	inline void set_y(u64 v) { m_core->m_y1 = v >> 24; m_core->m_y0 = v & 0xffffff; }
	inline void set_r(int index, u32 v) { m_core->m_r[index] = v & 0xffffff; }
	inline void set_n(int index, u32 v) { m_core->m_n[index] = v & 0xffffff; }
	inline void set_m(int index, u32 v) {
		m_core->m_m[index] = v & 0xffffff;
		if(m_drcuml)
			drc_modulo(index);
	}
	inline void set_ep(u32 v) { m_core->m_ep = v; }
	inline void set_la(u32 v) {
		m_core->m_la = v;
		if(m_drcuml && !m_drc_loop_ends[v & 0xffffff])
			drc_new_loop_end(v);
	}
	inline void set_lc(u32 v) { m_core->m_lc = v & 0xffffff; }
	inline void set_omr(u32 v) { m_core->m_omr = v; }
	inline void set_sc(u32 v) { m_core->m_sc = v; }
	inline void set_sp(u32 v) { m_core->m_sp = v; }
	inline void set_sr(u32 v) { m_core->m_emr = (v >> 16) & 0xff; m_core->m_mr = (v >> 8) & 0xff; m_core->m_ccr = v; }
	inline void set_ssh(u32 v) { m_core->m_stackh[m_core->m_sp & 15] = v; }
	inline void set_ssl(u32 v) { m_core->m_stackl[m_core->m_sp & 15] = v; }
	inline void set_sz(u32 v) { m_core->m_sz = v; }
	inline void set_vba(u32 v) { m_core->m_vba = v; }
	inline void set_ccr(u8 v) { m_core->m_ccr = v; }
	inline void set_mr(u8 v) { m_core->m_mr = v; }
	inline void set_emr(u8 v) { m_core->m_emr = v & 0xfb; }
	inline void set_com(u8 v) { m_core->m_omr = (m_core->m_omr & 0xffff00) | v; }
	inline void set_eom(u8 v) { m_core->m_omr = (m_core->m_omr & 0xff00ff) | (v << 8); }
	inline void set_scs(u8 v) { m_core->m_omr = (m_core->m_omr & 0x00ffff) | (v << 16); }

	// Accumulator reads to the X and Y data buses go through the data
	// shifter/limiter: scaled per S1/S0, then saturated to 48 bits, which
	// sets L
	ATTR_FORCE_INLINE s64 shift_limit(u64 v) {
		s64 r = util::sext(v, 56);
		if(m_core->m_mr & MR_S1)
			r *= 2;
		else if(m_core->m_mr & MR_S0)
			r >>= 1;
		if(r > 0x7fffffffffffLL) {
			m_core->m_ccr |= CCR_L;
			r = 0x7fffffffffffLL;
		} else if(r < -0x800000000000LL) {
			m_core->m_ccr |= CCR_L;
			r = -0x800000000000LL;
		}
		return r;
	}

	inline u64 get_a() const { return m_core->m_a; }
	inline u32 get_ah() { return (shift_limit(m_core->m_a) >> 24) & 0xffffff; }
	inline u32 get_a2() const { return m_core->m_a >> 48; }
	inline u32 get_a1() const { return (m_core->m_a >> 24) & 0xffffff; }
	inline u32 get_a0() const { return m_core->m_a & 0xffffff; }
	inline u64 get_a10() const { return m_core->m_a & 0xffffffffffff; }
	inline u64 get_al() { return shift_limit(m_core->m_a) & 0xffffffffffff; }
	inline u64 get_b() const { return m_core->m_b; }
	inline u32 get_bh() { return (shift_limit(m_core->m_b) >> 24) & 0xffffff; }
	inline u32 get_b2() const { return m_core->m_b >> 48; }
	inline u32 get_b1() const { return (m_core->m_b >> 24) & 0xffffff; }
	inline u32 get_b0() const { return m_core->m_b & 0xffffff; }
	inline u64 get_b10() const { return m_core->m_b & 0xffffffffffff; }
	inline u64 get_bl() { return shift_limit(m_core->m_b) & 0xffffffffffff; }
	inline u64 get_ab() { return u64(get_ah()) << 24 | get_bh(); }
	inline u64 get_ba() { return u64(get_bh()) << 24 | get_ah(); }
	inline u32 get_x0() const { return m_core->m_x0; }
	inline u32 get_x1() const { return m_core->m_x1; }
	inline u64 get_x() const { return u64(m_core->m_x1) << 24 | m_core->m_x0; }
	inline u32 get_y0() const { return m_core->m_y0; }
	inline u32 get_y1() const { return m_core->m_y1; }
	inline u64 get_y() const { return u64(m_core->m_y1) << 24 | m_core->m_y0; }
	inline u32 get_r(int index) const { return m_core->m_r[index]; }
	inline u32 get_n(int index) const { return m_core->m_n[index]; }
	inline u32 get_m(int index) const { return m_core->m_m[index]; }
	inline u32 get_ep() const { return m_core->m_ep; }
	inline u32 get_la() const { return m_core->m_la; }
	inline u32 get_lc() const { return m_core->m_lc; }
	inline u32 get_omr() const { return m_core->m_omr; }
	inline u32 get_sc() const { return m_core->m_sc; }
	inline u32 get_sp() const { return m_core->m_sp; }
	inline u32 get_sr() const { return (m_core->m_emr << 16) | (m_core->m_mr << 8) | m_core->m_ccr; }
	inline u32 get_ssh() const { return m_core->m_stackh[m_core->m_sp & 15]; }
	inline u32 get_ssl() const { return m_core->m_stackl[m_core->m_sp & 15]; }
	inline u32 get_sz() const { return m_core->m_sz; }
	inline u32 get_vba() const { return m_core->m_vba; }
	inline u8 get_mr() const { return m_core->m_mr; }
	inline u8 get_ccr() const { return m_core->m_ccr; }
	inline u8 get_com() const { return m_core->m_omr; }
	inline u8 get_eom() const { return m_core->m_omr >> 8; }
	inline u8 get_scs() const { return m_core->m_omr >> 16; }

	inline bool test_cc() const { return (m_core->m_ccr & CCR_C) == 0; }
	inline bool test_ge() const { return (m_core->m_ccr & (CCR_N|CCR_V)) == 0 || (m_core->m_ccr & (CCR_N|CCR_V)) == (CCR_N|CCR_V); }
	inline bool test_ne() const { return (m_core->m_ccr & CCR_Z) == 0; }
	inline bool test_pl() const { return (m_core->m_ccr & CCR_N) == 0; }
	inline bool test_nn() const { return (m_core->m_ccr & CCR_Z) == 0 && (m_core->m_ccr & (CCR_U|CCR_E)) != 0; }
	inline bool test_ec() const { return (m_core->m_ccr & CCR_E) == 0; }
	inline bool test_lc() const { return (m_core->m_ccr & CCR_L) == 0; }
	inline bool test_gt() const { return (m_core->m_ccr & CCR_Z) == 0 && ((m_core->m_ccr & (CCR_N|CCR_V)) == 0 || (m_core->m_ccr & (CCR_N|CCR_V)) == (CCR_N|CCR_V)); }
	inline bool test_cs() const { return (m_core->m_ccr & CCR_C) == CCR_C; }
	inline bool test_lt() const { return (m_core->m_ccr & (CCR_N|CCR_V)) == CCR_V || (m_core->m_ccr & (CCR_N|CCR_V)) == CCR_N; }
	inline bool test_eq() const { return (m_core->m_ccr & CCR_Z) == CCR_Z; }
	inline bool test_mi() const { return (m_core->m_ccr & CCR_N) == CCR_N; }
	inline bool test_nr() const { return (m_core->m_ccr & CCR_Z) == CCR_Z || (m_core->m_ccr & (CCR_U|CCR_E)) == 0; }
	inline bool test_es() const { return (m_core->m_ccr & CCR_E) == CCR_E; }
	inline bool test_ls() const { return (m_core->m_ccr & CCR_L) == CCR_L; }
	inline bool test_le() const { return (m_core->m_ccr & CCR_Z) == CCR_Z || (m_core->m_ccr & (CCR_N|CCR_V)) == CCR_V || (m_core->m_ccr & (CCR_N|CCR_V)) == CCR_N; }

	// non-extended mode: a 6-bit counter whose four LSBs address the stack, so an overflow reads $10 and
	// an underflow $3f; the stack error exception and the stack extension are not modelled
	inline void inc_sp() { m_core->m_sp = (m_core->m_sp + 1) & 0x3f; }
	inline void dec_sp() { m_core->m_sp = (m_core->m_sp - 1) & 0x3f; }

	inline s32 i3224(u32 v) const { return (s32)(v & 0x7fffff) - (v & 0x800000 ? 0x1000000 : 0); }

	ATTR_FORCE_INLINE u32 calc_modulo_mask(u32 m) const {
		m |= m >> 1;
		m |= m >> 2;
		m |= m >> 4;
		m |= m >> 8;
		return m;
	}

	inline u32 bitreverse24(u32 x) const {
		x = (((x & 0xaaaaaaaa) >> 1) | ((x & 0x55555555) << 1));
		x = (((x & 0xcccccccc) >> 2) | ((x & 0x33333333) << 2));
		x = (((x & 0xf0f0f0f0) >> 4) | ((x & 0x0f0f0f0f) << 4));
		return ((x & 0xff0000) >> 16) | (x & 0x00ff00) | ((x & 0x0000ff) << 16);
	}

	// delta is the signed 24-bit offset: the generated code passes +n for
	// (Rn)+Nn / (Rn)+ and -n for (Rn)-Nn / (Rn)-, so its sign is the direction.
	ATTR_FORCE_INLINE u32 calc_add_r(int reg, s32 delta) {
		if((m_core->m_m[reg] & 0xffff) == 0xffff)
			return (m_core->m_r[reg] + delta) & 0xffffff;
		return calc_add_r_mode(reg, delta);
	}
	u32 calc_add_r_mode(int reg, s32 delta) {
		u32 r = m_core->m_r[reg];
		u32 mode = m_core->m_m[reg];
		u32 t = mode & 0xffff;
		bool add = delta >= 0;
		u32 n = (add ? (u32)delta : (u32)(-delta)) & 0xffffff;

		if(t == 0xffff) {
			return (r + delta) & 0xffffff;
		}
		if(t == 0) {
			// bit-reverse mode: operate in the bit-reversed domain
			u32 br = bitreverse24(r);
			u32 bn = bitreverse24(n);
			u32 res = add ? br + bn : br - bn;
			return bitreverse24(res & 0xffffff);
		}
		if(t <= 0x7fff) {
			// modulo mode
			u32 mask = calc_modulo_mask(mode);
			u32 mod = mode + 1;
			u32 lower = r & ~mask;
			u32 upper = lower + mod - 1;
			r = (r + delta) & 0xffffff;
			u32 mod2 = (n & mask) ? mod : 0;
			if(i3224(r) < i3224(lower))
				r = (r + mod2) & 0xffffff;
			if(i3224(r) > i3224(upper))
				r = (r - mod2) & 0xffffff;
			return r;
		}
		// multiple-wrap-around mode
		u32 mask = t & 0x3fff;
		u32 temp = r & mask;
		u32 fixed = r ^ temp;
		temp = (temp + (delta & 0xffffff)) & mask;
		return (fixed | temp) & 0xffffff;
	}

	inline void add_r(int reg, s32 delta) { m_core->m_r[reg] = calc_add_r(reg, delta); }

	inline u64 do_add56(u64 v1, u64 v2) {
		m_core->m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V|CCR_C);

		s64 r = util::sext(v2, 56) + v1;

		update_eun56(r);
		u32 const v = BIT(r, 56) ^ BIT(r, 55);
		m_core->m_ccr |= (u32(!(r & 0xffffffffffffff)) << 2) | (v << 6) | (v << 1) | u32(BIT(v2 + (v1 & 0xffffffffffffff), 56));

		return r;
	}
	u64 do_adc56(u64 v1, u64 v2);
	inline u64 do_sub56(u64 v1, u64 v2) {
		m_core->m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V|CCR_C);

		s64 r = util::sext(v2, 56) - v1;

		update_eun56(r);
		u32 const v = BIT(r, 56) ^ BIT(r, 55);
		m_core->m_ccr |= (u32(!(r & 0xffffffffffffff)) << 2) | (v << 6) | (v << 1) | u32(BIT(v2 - (v1 & 0xffffffffffffff), 56));

		return r;
	}
	u64 do_sbc56(u64 v1, u64 v2);

	// computed without branches: the flags follow the data, which branches predict badly
	ATTR_FORCE_INLINE void update_eun56(u64 v) {
		int const s = BIT(m_core->m_mr, 2) - BIT(m_core->m_mr, 3);

		// N: sign bit (bit 55)
		u32 const n = BIT(v, 55);

		// U: unnormalized - top two bits of the integer portion equal
		u32 const u = ~((v >> (47 + s)) ^ (v >> (46 + s))) & 1;

		// E: extension - integer portion neither all-0 nor all-1
		u32 const mask = 0x3ff & ~((1u << (1 + s)) - 1u);
		u32 const m2 = u32(v >> 46) & mask;
		u32 const e = (m2 - 1u) < (mask - 1u);

		m_core->m_ccr = (m_core->m_ccr & ~(CCR_E|CCR_U|CCR_N)) | (e << 5) | (u << 4) | (n << 3);
	}
	ATTR_FORCE_INLINE void do_mpy56(s64 r) {
		u64 res = (u64)r & 0xffffffffffffff;

		m_core->m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V);

		update_eun56(res);
		u32 const v = BIT(r, 56) ^ BIT(res, 55);
		m_core->m_ccr |= (u32(!res) << 2) | (v << 6) | (v << 1);
	}
	inline u64 do_rnd56(u64 v) {
		u64 r = 0x800000;
		if(m_core->m_mr & MR_S1)
			r >>= 1;
		else if(m_core->m_mr & MR_S0)
			r <<= 1;
		v = (v + r) & 0xffffffffffffff;
		u64 mask = (r << 1) - 1;
		if(!(m_core->m_emr & EMR_RM))
			v &= ~((r << 1) & -u64(!(v & mask)));
		v &= ~mask;
		u32 const e9 = BIT(v, 47, 9);
		m_core->m_ccr = (m_core->m_ccr & ~(CCR_N|CCR_Z|CCR_V|CCR_E|CCR_U))
				| (u32(BIT(v, 55)) << 3) | (u32(!v) << 2) | (u32(e9 - 1 < 0x1fe) << 5) | ((~u32(BIT(v, 47) ^ BIT(v, 46)) & 1) << 4);
		return v;
	}
	inline u64 do_asl56(u8 n, u64 v) {
		m_core->m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V|CCR_C);

		u64 const vm = v & 0xffffffffffffff;
		u64 r = (n < 56) ? ((v << n) & 0xffffffffffffff) : 0;

		update_eun56(r);
		m_core->m_ccr |= u32(!r) << 2;
		if(n != 0) {
			// bit 55 changes during the shift unless the top n + 1 bits are all the same
			u64 const smask = (n < 56) ? 0xffffffffffffff ^ ((1ULL << (56-n)) - 1) : 0xffffffffffffff;
			u32 const ov = (vm & smask) != (smask & -u64(BIT(r, 55)));
			m_core->m_ccr |= (ov << 6) | (ov << 1);
		}
		if(n != 0 && n <= 56)
			m_core->m_ccr |= u32(BIT(v, 56-n));

		return r;
	}
	inline u64 do_asr56(u8 n, u64 v) {
		m_core->m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V|CCR_C);

		s64 sv = util::sext(v, BIT(m_core->m_emr, 1) ? 40 : 56);
		if(n != 0)
			m_core->m_ccr |= u32(BIT(sv, std::min(n - 1, 63)));
		u64 r = (sv >> std::min<int>(n, 63)) & 0xffffffffffffff;

		update_eun56(r);
		m_core->m_ccr |= u32(!r) << 2;

		return r;
	}
	u32 do_lsl24(u8 n, u32 v);
	u32 do_lsr24(u8 n, u32 v);
	u32 do_rol24(u32 v);
	u32 do_ror24(u32 v);
	inline void do_tst56(u64 v) {
		m_core->m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V);

		update_eun56(v);
		m_core->m_ccr |= u32(!v) << 2;
	}
};

#endif
