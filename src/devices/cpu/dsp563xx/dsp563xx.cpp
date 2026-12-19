// license:BSD-3-Clause
// copyright-holders:Olivier Galibert

// DSP 563xx base emulation

#include "emu.h"
#include "dsp563xx.h"
#include "dsp563xxd.h"

dsp563xx_device::dsp563xx_device(const machine_config &mconfig, device_type type, const char *tag, device_t *owner, u32 clock,
								 address_map_constructor map_p, address_map_constructor map_x, address_map_constructor map_y) :
	cpu_device(mconfig, type, tag, owner, clock),
	m_intc(*this, "intc"),
	m_hi08(*this, "hi08"),
	m_shi(*this, "shi"),
	m_hreq_callback(*this),
	m_miso_callback(*this),
	m_p_config("p", ENDIANNESS_LITTLE, 32, 24, -2, map_p),
	m_x_config("x", ENDIANNESS_LITTLE, 32, 24, -2, map_x),
	m_y_config("y", ENDIANNESS_LITTLE, 32, 24, -2, map_y)
{
}

void dsp563xx_device::add_fastram(int spacenum, offs_t start, offs_t end)
{
	if(start > end || end > 0xffffff)
		throw emu_fatalerror("%s: add_fastram range %x-%x is outside the 24-bit space", tag(), start, end);
	if(started())
		throw emu_fatalerror("%s: add_fastram after start", tag());
	switch(spacenum) {
	case AS_P: m_p.add_fastram(start, end); break;
	case AS_X: m_x.add_fastram(start, end); break;
	case AS_Y: m_y.add_fastram(start, end); break;
	default: throw emu_fatalerror("%s: add_fastram on unknown space %d", tag(), spacenum);
	}
}

void dsp563xx_device::device_start()
{
	m_p.set(space(AS_P));
	m_x.set(space(AS_X));
	m_y.set(space(AS_Y));

	m_decode_cache = std::make_unique<decoded[]>(DECODE_CACHE_SIZE);

	m_irq_level = -1;
	m_irq_vector = 0;

	using namespace std::placeholders;
	state_add(STATE_GENPC,     "GENPC",     m_pc).noshow();
	state_add(STATE_GENPCBASE, "CURPC",     m_pc).noshow();
	state_add(STATE_GENFLAGS,  "GENFLAGS",  m_ccr).formatstr("%8s").noshow();
	state_add(DSP563XX_PC,     "PC",        m_pc).formatstr("%06X");
	state_add(DSP563XX_LA, "LA", m_la).formatstr("%06X");
	state_add(DSP563XX_LC, "LC", m_lc).formatstr("%06X");
	state_add<u32>(DSP563XX_SR, "SR", std::bind(&dsp563xx_device::get_sr, this), std::bind(&dsp563xx_device::set_sr, this, _1)).formatstr("%06X");
	state_add(DSP563XX_EMR, "EMR", m_emr).noshow();
	state_add(DSP563XX_MR, "MR", m_mr).noshow();
	state_add(DSP563XX_CCR, "CCR", m_ccr).noshow();
	state_add(DSP563XX_OMR, "OMR", m_omr).formatstr("%06X");
	state_add<u32>(DSP563XX_SSH, "SSH", std::bind(&dsp563xx_device::get_ssh, this), std::bind(&dsp563xx_device::set_ssh, this, _1)).formatstr("%06X");
	state_add<u32>(DSP563XX_SSL, "SSL", std::bind(&dsp563xx_device::get_ssl, this), std::bind(&dsp563xx_device::set_ssl, this, _1)).formatstr("%06X");
	state_add(DSP563XX_A, "A", m_a).formatstr("%014X");
	state_add(DSP563XX_B, "B", m_b).formatstr("%014X");
	state_add(DSP563XX_A0, "A0", m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_A1, "A1", m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_A2, "A2", m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_B0, "B0", m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_B1, "B1", m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_B2, "B2", m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_X0, "X0", m_x0).formatstr("%06X");
	state_add(DSP563XX_X1, "X1", m_x1).formatstr("%06X");
	state_add(DSP563XX_Y0, "Y0", m_y0).formatstr("%06X");
	state_add(DSP563XX_Y1, "Y1", m_y1).formatstr("%06X");
	state_add(DSP563XX_X, "X", m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_Y, "Y", m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_R0, "R0", m_r[0]).formatstr("%06X");
	state_add(DSP563XX_R1, "R1", m_r[1]).formatstr("%06X");
	state_add(DSP563XX_R2, "R2", m_r[2]).formatstr("%06X");
	state_add(DSP563XX_R3, "R3", m_r[3]).formatstr("%06X");
	state_add(DSP563XX_R4, "R4", m_r[4]).formatstr("%06X");
	state_add(DSP563XX_R5, "R5", m_r[5]).formatstr("%06X");
	state_add(DSP563XX_R6, "R6", m_r[6]).formatstr("%06X");
	state_add(DSP563XX_R7, "R7", m_r[7]).formatstr("%06X");
	state_add(DSP563XX_N0, "N0", m_n[0]).formatstr("%06X");
	state_add(DSP563XX_N1, "N1", m_n[1]).formatstr("%06X");
	state_add(DSP563XX_N2, "N2", m_n[2]).formatstr("%06X");
	state_add(DSP563XX_N3, "N3", m_n[3]).formatstr("%06X");
	state_add(DSP563XX_N4, "N4", m_n[4]).formatstr("%06X");
	state_add(DSP563XX_N5, "N5", m_n[5]).formatstr("%06X");
	state_add(DSP563XX_N6, "N6", m_n[6]).formatstr("%06X");
	state_add(DSP563XX_N7, "N7", m_n[7]).formatstr("%06X");
	state_add(DSP563XX_M0, "M0", m_m[0]).formatstr("%06X");
	state_add(DSP563XX_M1, "M1", m_m[1]).formatstr("%06X");
	state_add(DSP563XX_M2, "M2", m_m[2]).formatstr("%06X");
	state_add(DSP563XX_M3, "M3", m_m[3]).formatstr("%06X");
	state_add(DSP563XX_M4, "M4", m_m[4]).formatstr("%06X");
	state_add(DSP563XX_M5, "M5", m_m[5]).formatstr("%06X");
	state_add(DSP563XX_M6, "M6", m_m[6]).formatstr("%06X");
	state_add(DSP563XX_M7, "M7", m_m[7]).formatstr("%06X");
	state_add(DSP563XX_VBA, "VBA", m_vba).formatstr("%06X");
	state_add(DSP563XX_EP, "EP", m_ep).formatstr("%06X");
	state_add(DSP563XX_SP, "SP", m_sp).formatstr("%02X");
	state_add(DSP563XX_SC, "SC", m_sc).formatstr("%02X");

	save_item(NAME(m_icount));
	save_item(NAME(m_a));
	save_item(NAME(m_b));
	save_item(NAME(m_tmp1));
	save_item(NAME(m_tmp2));
	save_item(NAME(m_stackh));
	save_item(NAME(m_stackl));
	save_item(NAME(m_pc));
	save_item(NAME(m_npc));
	save_item(NAME(m_la));
	save_item(NAME(m_lc));
	save_item(NAME(m_temp_lc));
	save_item(NAME(m_vba));
	save_item(NAME(m_irq_level));
	save_item(NAME(m_irq_vector));
	save_item(NAME(m_irq_ipl));
	save_item(NAME(m_irq_return));
	save_item(NAME(m_irq_address));
	save_item(NAME(m_irq_sp));
	save_item(NAME(m_irq_fast));
	save_item(NAME(m_x0));
	save_item(NAME(m_x1));
	save_item(NAME(m_y0));
	save_item(NAME(m_y1));
	save_item(NAME(m_ep));
	save_item(NAME(m_omr));
	save_item(NAME(m_sp));
	save_item(NAME(m_sz));
	save_item(NAME(m_r));
	save_item(NAME(m_m));
	save_item(NAME(m_n));
	save_item(NAME(m_sc));
	save_item(NAME(m_emr));
	save_item(NAME(m_mr));
	save_item(NAME(m_ccr));
	save_item(NAME(m_rep));
	save_item(NAME(m_wait));

	std::fill(m_stackh.begin(), m_stackh.end(), 0);
	std::fill(m_stackl.begin(), m_stackl.end(), 0);
	std::fill(m_r.begin(), m_r.end(), 0);
	std::fill(m_n.begin(), m_n.end(), 0);
	m_a = 0;
	m_b = 0;
	m_tmp1 = 0;
	m_tmp2 = 0;
	m_x0 = 0;
	m_x1 = 0;
	m_y0 = 0;
	m_y1 = 0;
	m_sz = 0;
	m_ep = 0;
	m_npc = 0;
	m_skip = false;
	m_temp_lc = 0;
	m_temp = 0; // For callimport/callexport use

	set_icountptr(m_icount);
}

void dsp563xx_device::set_hard_omr(u8 mode)
{
	m_hard_omr = mode;
}

void dsp563xx_device::do_miso(int state)
{
	m_miso_callback(state);
}

void dsp563xx_device::do_hreq(int state)
{
	m_hreq_callback(state);
}

void dsp563xx_device::device_reset()
{
	std::fill(m_m.begin(), m_m.end(), 0xffffff);
	m_omr = 0x000300 | m_hard_omr;
	m_emr = 0xc0;
	m_mr = 0x03;
	m_ccr = 0x00;
	m_sp = 0;
	m_sc = 0;
	m_la = 0;
	m_lc = 0;
	m_vba = 0;
	m_irq_ipl = 0;
	m_irq_return = m_irq_address = m_irq_sp = 0;
	m_irq_fast = false;
	m_pc = get_reset_vector();
	m_rep = false;
	m_wait = false;
}

void dsp563xx_device::unhandled(const char *inst)
{
	logerror("Unhandled instruction %s\n", inst);
}

void dsp563xx_device::execute_set_input(int inputnum, int state)
{
	if(inputnum == INPUT_LINE_NMI)
		m_intc->set_input(dsp563xx_intc_device::INPUT_NMI, state == ASSERT_LINE);
	else if(inputnum >= IRQA_LINE && inputnum <= IRQD_LINE)
		m_intc->set_input(dsp563xx_intc_device::INPUT_IRQA + inputnum - IRQA_LINE, state == ASSERT_LINE);
	else
		logerror("input line %d does not exist\n", inputnum);
}

// The two words at the vector run as a fast interrupt (family manual 2.3.2.5)
void dsp563xx_device::take_interrupt()
{
	m_irq_return = m_pc;
	m_irq_address = (m_vba + m_irq_vector) & 0xffffff;
	m_irq_sp = m_sp;
	m_irq_ipl = m_irq_level;
	m_irq_fast = true;
	m_wait = false;
	m_pc = m_irq_address;
	m_intc->interrupt_taken(m_irq_vector);
}

// After each instruction of a fast interrupt
void dsp563xx_device::interrupt_flow()
{
	if(m_sp != m_irq_sp) {
		// A JSR among the two vector words forms a long interrupt: it stacks the interrupted
		// PC, clears LF, S1:S0 and SA, and raises the mask above the interrupt's IPL
		set_ssh(m_irq_return);
		m_mr = (m_mr & ~(MR_LF | MR_S1 | MR_S0 | 3)) | std::min(m_irq_ipl + 1, 3);
		m_emr &= ~EMR_SA;
		m_irq_fast = false;
	} else if(m_pc == m_irq_address + 2) {
		m_pc = m_irq_return;
		m_irq_fast = false;
	} else if(m_pc != m_irq_address + 1) {
		// a change of flow without a JSR, not allowed in a fast interrupt
		m_irq_fast = false;
	}
}

void dsp563xx_fast_space::set(address_space &space)
{
	m_space = &space;
	space.specific(m_access);
	m_read = std::make_unique<u32 *[]>(PAGES);
	m_write = std::make_unique<u32 *[]>(PAGES);
	m_read_slow = std::make_unique<bool[]>(PAGES);
	m_write_slow = std::make_unique<bool[]>(PAGES);
	m_fast = std::make_unique<bool[]>(PAGES);
	for(auto const &[start, end] : m_fastram) {
		for(offs_t p = (start + PAGE_MASK) >> PAGE_BITS; p < (end + 1) >> PAGE_BITS; p++)
			m_fast[p] = true;
	}
	m_subscription = space.add_change_notifier([this] (read_or_write mode) { flush(mode); });
}

void dsp563xx_fast_space::flush(read_or_write mode)
{
	if(u32(mode) & u32(read_or_write::READ)) {
		std::fill_n(m_read.get(), PAGES, nullptr);
		std::fill_n(m_read_slow.get(), PAGES, false);
	}
	if(u32(mode) & u32(read_or_write::WRITE)) {
		std::fill_n(m_write.get(), PAGES, nullptr);
		std::fill_n(m_write_slow.get(), PAGES, false);
	}
}

// A declared page is direct only while every word in it is memory, contiguous: a tap
// or a watchpoint makes it go through the address space
u32 *dsp563xx_fast_space::map_page(offs_t page, bool write)
{
	if(!m_fast[page])
		return nullptr;
	offs_t const base = page << PAGE_BITS;
	u32 *const p = static_cast<u32 *>(write ? m_space->get_write_ptr(base) : m_space->get_read_ptr(base));
	if(!p)
		return nullptr;
	for(offs_t i = 1; i <= PAGE_MASK; i++) {
		if(static_cast<u32 *>(write ? m_space->get_write_ptr(base + i) : m_space->get_read_ptr(base + i)) != p + i)
			return nullptr;
	}
	return p;
}

u32 dsp563xx_fast_space::read_slow(offs_t address)
{
	offs_t const page = (address & 0xffffff) >> PAGE_BITS;
	if(!m_read_slow[page]) {
		u32 *const p = map_page(page, false);
		if(p) {
			m_read[page] = p;
			return p[address & PAGE_MASK];
		}
		m_read_slow[page] = true;
	}
	return m_access.read_dword(address);
}

void dsp563xx_fast_space::write_slow(offs_t address, u32 data)
{
	offs_t const page = (address & 0xffffff) >> PAGE_BITS;
	if(!m_write_slow[page]) {
		u32 *const p = map_page(page, true);
		if(p) {
			m_write[page] = p;
			p[address & PAGE_MASK] = data;
			return;
		}
		m_write_slow[page] = true;
	}
	m_access.write_dword(address, data);
}

// Whether the opcode has an extension word, and the functions to run: first is the pre-move or the
// non-parallel instruction
struct dsp563xx_device::decoded {
	u32 opcode = ~0U;
	bool ex = false;
	op_fn first = nullptr, ipar = nullptr, post = nullptr;
};

dsp563xx_device::~dsp563xx_device()
{
}

inline ATTR_FORCE_INLINE const dsp563xx_device::decoded &dsp563xx_device::decode(u32 opcode)
{
	decoded &d = m_decode_cache[(m_pc ^ (m_pc >> 12)) & (DECODE_CACHE_SIZE - 1)];
	if(d.opcode != opcode)
		decode_slow(d, opcode);
	return d;
}

// The handlers of an opcode: its move, non-parallel instruction and ALU operation
void dsp563xx_device::decode_keys(u32 opcode, u16 &kmove, u16 &knpar, u16 &kipar)
{
	kmove = t_move[opcode >> 8];
	// 12-bit ALU space (0x200000-0x2000ff): ipar wins over move-nop
	if (kmove && (opcode & 0xffff00) == 0x200000 && t_ipar[opcode & 0xff])
		kmove = 0;
	knpar = kmove || opcode >= 0x100000 ? 0 : t_npar[opcode];
	// an opcode no instruction matches is ILLEGAL (its interrupt is not modelled): nothing runs, not even the
	// ALU byte of a parallel word whose move field is undefined
	kipar = !kmove && (opcode & 0xffff00) != 0x200000 ? 0 : t_ipar[opcode & 0xff];
}

bool dsp563xx_device::has_ex(u16 kmove, u16 knpar)
{
	return BIT(t_move_ex[kmove >> 6], kmove & 0x3f) || BIT(t_npar_ex[knpar >> 6], knpar & 0x3f);
}

void dsp563xx_device::decode_slow(decoded &d, u32 opcode)
{
	u16 kmove, knpar, kipar;
	decode_keys(opcode, kmove, knpar, kipar);
	d.opcode = opcode;
	d.ex = has_ex(kmove, knpar);
	d.first = kmove ? t_op_pre_move[kmove] : t_op_npar[knpar];
	d.ipar = t_op_ipar[kipar];
	d.post = t_op_post_move[kmove];
}

void dsp563xx_device::execute_run()
{
	if(machine().debug_flags & DEBUG_FLAG_ENABLED)
		run<true>();
	else
		run<false>();
}

// At the end of a DO loop iteration: back to its start, or out of the loop after its last pass
void dsp563xx_device::loop_end()
{
	if(m_lc != 1 || (m_emr & EMR_FV)) {
		m_lc = m_lc ? m_lc-1 : 0xffff;
		m_npc = get_ssh();
	} else {
		// LF and FV are the only SR bits restored at the end of a loop
		m_mr = (m_mr & ~MR_LF) | ((get_ssl() >> 8) & MR_LF);
		m_emr = (m_emr & ~EMR_FV) | ((get_ssl() >> 16) & EMR_FV);
		dec_sp();
		set_la(get_ssh());
		set_lc(get_ssl());
		dec_sp();
	}
}

// One instruction, or false when waiting for an interrupt
template<bool Debug> inline ATTR_FORCE_INLINE bool dsp563xx_device::step()
{
	// the interrupt mask I1:I0 lets IPLs at or above it through
	if(m_irq_level >= (m_mr & 3) && !m_rep && !m_irq_fast)
		take_interrupt();
	if(m_wait) {
		debugger_wait_hook();
		m_icount = 0;
		return false;
	}
	if(Debug)
		debugger_instruction_hook(m_pc);
	u32 const opcode = m_p.read_dword(m_pc) & 0xffffff;
	bool loop = (m_mr & MR_LF) && m_pc == m_la;
	const decoded &dec = decode(opcode);
	op_fn const first = dec.first;
	op_fn const ipar = dec.ipar;
	op_fn const post = dec.post;
	bool const ex = dec.ex;
	u32 exv;
	if(ex) {
		exv = m_p.read_dword(m_pc+1) & 0xffffff;
		loop = loop || ((m_mr & MR_LF) && m_pc+1 == m_la);
	} else
		exv = 0;
	if(m_rep) {
		if(m_lc != 1)
			m_lc = m_lc ? m_lc-1 : 0xffff;
		else {
			m_lc = m_temp_lc;
			m_rep = false;
		}
	}
	// The last pass of a repeated instruction carries on as normal, so
	// a repeated instruction at LA still ends its DO loop iteration
	if(!m_rep) {
		m_npc = (m_pc + (ex ? 2 : 1)) & 0xffffff;
		if(loop)
			loop_end();
	}
	m_skip = false;
	if(first)
		(this->*first)(opcode, exv);
	if(ipar && !m_skip)
		(this->*ipar)(opcode, exv);
	if(post)
		(this->*post)(opcode, exv);
	m_icount --;
	m_pc = m_npc;
	if(m_irq_fast && !m_rep)
		interrupt_flow();
	return true;
}

template<bool Debug> void dsp563xx_device::run()
{
	while(m_icount > 0) {
		if(!step<Debug>())
			break;
	}
}

device_memory_interface::space_config_vector dsp563xx_device::memory_space_config() const
{
	return space_config_vector {
		std::make_pair(AS_P, &m_p_config),
		std::make_pair(AS_X, &m_x_config),
		std::make_pair(AS_Y, &m_y_config)
	};

}

void dsp563xx_device::state_import(const device_state_entry &entry)
{
	switch(entry.index()) {
	case DSP563XX_A0: set_a0(m_temp); break;
	case DSP563XX_A1: set_a1(m_temp); break;
	case DSP563XX_A2: set_a2(m_temp); break;
	case DSP563XX_B0: set_b0(m_temp); break;
	case DSP563XX_B1: set_b1(m_temp); break;
	case DSP563XX_B2: set_b2(m_temp); break;
	case DSP563XX_X: set_x(m_temp); break;
	case DSP563XX_Y: set_y(m_temp); break;
	default:
		logerror("Unhandled state import %d\n", entry.index());
	}
}

void dsp563xx_device::state_export(const device_state_entry &entry)
{
	switch(entry.index()) {
	case DSP563XX_A0: m_temp = get_a0(); break;
	case DSP563XX_A1: m_temp = get_a1(); break;
	case DSP563XX_A2: m_temp = get_a2(); break;
	case DSP563XX_B0: m_temp = get_b0(); break;
	case DSP563XX_B1: m_temp = get_b1(); break;
	case DSP563XX_B2: m_temp = get_b2(); break;
	case DSP563XX_X: m_temp = get_x(); break;
	case DSP563XX_Y: m_temp = get_y(); break;
	default:
		logerror("Unhandled state export %d\n", entry.index());
	}
}

void dsp563xx_device::state_string_export(const device_state_entry &entry, std::string &str) const
{
	switch(entry.index()) {
	case STATE_GENFLAGS:
		str = string_format("%c%c%c%c%c%c%c%c",
							(m_ccr & CCR_S) ? 'S' : '-',
							(m_ccr & CCR_L) ? 'L' : '-',
							(m_ccr & CCR_E) ? 'E' : '-',
							(m_ccr & CCR_U) ? 'U' : '-',
							(m_ccr & CCR_N) ? 'N' : '-',
							(m_ccr & CCR_Z) ? 'Z' : '-',
							(m_ccr & CCR_V) ? 'V' : '-',
							(m_ccr & CCR_C) ? 'C' : '-');
		break;
	}
}

std::unique_ptr<util::disasm_interface> dsp563xx_device::create_disassembler()
{
	return std::make_unique<dsp563xx_disassembler>();
}

// Compute E, U, N flags from a 56-bit result value (bits 0..55),
// matching the reference sr_e_update / sr_u_update / sr_n_update.
// Clears E/U/N first, then sets them.
void dsp563xx_device::update_eun56(u64 v)
{
	m_ccr &= ~(CCR_E|CCR_U|CCR_N);

	int s0 = (m_mr & MR_S0) ? 1 : 0;
	int s1 = (m_mr & MR_S1) ? 1 : 0;

	// N: sign bit (bit 55)
	if(BIT(v, 55))
		m_ccr |= CCR_N;

	// U: unnormalized - top two bits of the integer portion equal
	int sOffset = s0 - s1;
	int msb = 47 + sOffset;
	int lsb = 46 + sOffset;
	if(BIT(v, msb) == BIT(v, lsb))
		m_ccr |= CCR_U;

	// E: extension - integer portion neither all-0 nor all-1
	int lowBit = 1 + s0 - s1;
	u32 mask = 0x3ff & ~((1u << lowBit) - 1u);
	u32 d2 = (u32)(v >> 46);
	u32 m2 = d2 & mask;
	if(m2 != mask && m2 != 0)
		m_ccr |= CCR_E;
}

u64 dsp563xx_device::do_add56(u64 v1, u64 v2)
{
	m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V|CCR_C);

	s64 r = util::sext(v2, 56) + v1;

	update_eun56(r);
	if(!(r & 0xffffffffffffff))
		m_ccr |= CCR_Z;
	if(BIT(r, 56) != BIT(r, 55))
		m_ccr |= CCR_L|CCR_V;
	if(BIT(v2 + (v1 & 0xffffffffffffff), 56))
		m_ccr |= CCR_C;

	return r;
}

// ADC: D = D + S + C, where C is the carry flag (read before the op) added
// at the accumulator LSB.  Same flag model as do_add56.
u64 dsp563xx_device::do_adc56(u64 v1, u64 v2)
{
	u64 cin = (m_ccr & CCR_C) ? 1 : 0;

	m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V|CCR_C);

	s64 r = ((s64)v2 - ((s64)(v2 >> 55) << 56)) + (s64)(v1 + cin);

	u64 umask = (u64)r & 0xffffffffffffff;
	update_eun56(umask);
	if(!umask)
		m_ccr |= CCR_Z;
	if(BIT(r, 56) != BIT(r, 55))
		m_ccr |= CCR_L|CCR_V;
	if(BIT(v2 + (v1 & 0xffffffffffffff) + cin, 56))
		m_ccr |= CCR_C;

	return umask;
}

// SBC: D = D - S - C, where C is the borrow left by the previous operation
// (DSP56300 Family Manual, SBC).  Same flag model as do_sub56.
u64 dsp563xx_device::do_sbc56(u64 v1, u64 v2)
{
	u64 bin = (m_ccr & CCR_C) ? 1 : 0;

	m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V|CCR_C);

	s64 r = ((s64)v2 - ((s64)(v2 >> 55) << 56)) - (s64)(v1 + bin);

	u64 umask = (u64)r & 0xffffffffffffff;
	update_eun56(umask);
	if(!umask)
		m_ccr |= CCR_Z;
	if(BIT(r, 56) != BIT(r, 55))
		m_ccr |= CCR_L|CCR_V;
	if(BIT(v2 - (v1 & 0xffffffffffffff) - bin, 56))
		m_ccr |= CCR_C;

	return umask;
}

u64 dsp563xx_device::do_sub56(u64 v1, u64 v2)
{
	m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V|CCR_C);

	s64 r = util::sext(v2, 56) - v1;

	update_eun56(r);
	if(!(r & 0xffffffffffffff))
		m_ccr |= CCR_Z;
	if(BIT(r, 56) != BIT(r, 55))
		m_ccr |= CCR_L|CCR_V;
	if(BIT(v2 - (v1 & 0xffffffffffffff), 56))
		m_ccr |= CCR_C;

	return r;
}

u64 dsp563xx_device::do_rnd56(u64 v)
{
	u64 r = 0x800000;
	if(m_mr & MR_S1)
		r >>= 1;
	else if(m_mr & MR_S0)
		r <<= 1;
	v = (v + r) & 0xffffffffffffff;
	u64 mask = (r << 1) - 1;
	if(!(m_emr & EMR_RM)) {
		if(!(v & mask))
			v &= ~(r << 1);
	}
	v &= ~mask;
	m_ccr &= ~(CCR_N|CCR_Z|CCR_V|CCR_E|CCR_U);
	if(BIT(v, 55))
		m_ccr |= CCR_N;
	if(!v)
		m_ccr |= CCR_Z;
	if(BIT(v, 47, 9) != 0 && BIT(v, 47, 9) != 0x1ff)
		m_ccr |= CCR_E;
	if(BIT(v, 47) == BIT(v, 46))
		m_ccr |= CCR_U;
	return v;
}

void dsp563xx_device::do_mpy56(s64 r)
{
	u64 res = (u64)r & 0xffffffffffffff;

	m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V);

	update_eun56(res);
	if(!res)
		m_ccr |= CCR_Z;
	if(BIT(r, 56) != BIT(res, 55))
		m_ccr |= CCR_L|CCR_V;
}

u64 dsp563xx_device::do_asl56(u8 n, u64 v)
{
	m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V|CCR_C);

	u64 r = (n < 56) ? ((v << n) & 0xffffffffffffff) : 0;

	update_eun56(r);
	if(!r)
		m_ccr |= CCR_Z;
	if(n != 0) {
		u64 smask = (n < 56) ? 0xffffffffffffff ^ ((1ULL << (56-n)) - 1) : 0xffffffffffffff;
		u64 vm = v & 0xffffffffffffff;
		if((vm & smask) != (BIT(r, 55) ? smask : 0))
			m_ccr |= CCR_L|CCR_V;
	}
	if(n != 0 && n <= 56 && BIT(v, 56-n))
		m_ccr |= CCR_C;

	return r;
}

u64 dsp563xx_device::do_asr56(u8 n, u64 v)
{
	m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V|CCR_C);

	s64 sv = util::sext(v, BIT(m_emr, 1) ? 40 : 56);
	if(n != 0 && BIT(sv, std::min(n - 1, 63)))
		m_ccr |= CCR_C;
	u64 r = (sv >> std::min<int>(n, 63)) & 0xffffffffffffff;

	update_eun56(r);
	if(!r)
		m_ccr |= CCR_Z;

	return r;
}

u32 dsp563xx_device::do_lsl24(u8 n, u32 v)
{
	m_ccr &= ~(CCR_N|CCR_Z|CCR_V|CCR_C);
	u32 res = (n >= 24) ? 0 : ((v << n) & 0xffffff);
	if(BIT(res, 23))
		m_ccr |= CCR_N;
	if(!res)
		m_ccr |= CCR_Z;
	if(n != 0 && n <= 24 && BIT(v, 24-n))
		m_ccr |= CCR_C;

	return res;
}

u32 dsp563xx_device::do_lsr24(u8 n, u32 v)
{
	m_ccr &= ~(CCR_N|CCR_Z|CCR_V|CCR_C);
	u32 res = (n >= 24) ? 0 : (v >> n);
	if(BIT(res, 23))
		m_ccr |= CCR_N;
	if(!res)
		m_ccr |= CCR_Z;
	if(n != 0 && n <= 24 && BIT(v, n-1))
		m_ccr |= CCR_C;

	return res;
}

u32 dsp563xx_device::do_rol24(u32 v)
{
	bool old_c = (m_ccr & CCR_C) != 0;
	m_ccr &= ~(CCR_N|CCR_Z|CCR_V|CCR_C);
	u32 res = (((u32)v << 1) | (old_c ? 1 : 0)) & 0xffffff;
	if(BIT(res, 23))
		m_ccr |= CCR_N;
	if(!res)
		m_ccr |= CCR_Z;
	if(BIT(v, 23))
		m_ccr |= CCR_C;

	return res;
}

u32 dsp563xx_device::do_ror24(u32 v)
{
	bool old_c = (m_ccr & CCR_C) != 0;
	m_ccr &= ~(CCR_N|CCR_Z|CCR_V|CCR_C);
	u32 res = (v >> 1) | ((old_c ? 1 : 0) << 23);
	if(BIT(res, 23))
		m_ccr |= CCR_N;
	if(!res)
		m_ccr |= CCR_Z;
	if(BIT(v, 0))
		m_ccr |= CCR_C;

	return res;
}

void dsp563xx_device::do_tst56(u64 v)
{
	m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V);

	update_eun56(v);
	if(!v)
		m_ccr |= CCR_Z;
}
