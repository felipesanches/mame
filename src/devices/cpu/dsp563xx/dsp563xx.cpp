// license:BSD-3-Clause
// copyright-holders:Olivier Galibert

// DSP 563xx base emulation

#include "emu.h"
#include "dsp563xx.h"
#include "dsp563xxd.h"
#include "dsp563xxdrc.h"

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
	m_y_config("y", ENDIANNESS_LITTLE, 32, 24, -2, map_y),
	m_core(&m_local_core)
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

	// before the state is registered: the recompiler moves it into its cache
	if(allow_drc())
		m_drc = std::make_unique<dsp563xx_recompiler>(*this);

	m_decode_cache = std::make_unique<decoded[]>(DECODE_CACHE_SIZE);

	m_core->m_irq_level = -1;
	m_core->m_irq_vector = 0;

	using namespace std::placeholders;
	state_add(STATE_GENPC,     "GENPC",     m_core->m_pc).noshow();
	state_add(STATE_GENPCBASE, "CURPC",     m_core->m_pc).noshow();
	state_add(STATE_GENFLAGS,  "GENFLAGS",  m_core->m_ccr).formatstr("%8s").noshow();
	state_add(DSP563XX_PC,     "PC",        m_core->m_pc).formatstr("%06X");
	state_add(DSP563XX_LA, "LA", m_core->m_la).formatstr("%06X").callimport();
	state_add(DSP563XX_LC, "LC", m_core->m_lc).formatstr("%06X");
	state_add<u32>(DSP563XX_SR, "SR", std::bind(&dsp563xx_device::get_sr, this), std::bind(&dsp563xx_device::set_sr, this, _1)).formatstr("%06X");
	state_add(DSP563XX_EMR, "EMR", m_core->m_emr).noshow();
	state_add(DSP563XX_MR, "MR", m_core->m_mr).noshow();
	state_add(DSP563XX_CCR, "CCR", m_core->m_ccr).noshow();
	state_add(DSP563XX_OMR, "OMR", m_core->m_omr).formatstr("%06X");
	state_add<u32>(DSP563XX_SSH, "SSH", std::bind(&dsp563xx_device::get_ssh, this), std::bind(&dsp563xx_device::set_ssh, this, _1)).formatstr("%06X");
	state_add<u32>(DSP563XX_SSL, "SSL", std::bind(&dsp563xx_device::get_ssl, this), std::bind(&dsp563xx_device::set_ssl, this, _1)).formatstr("%06X");
	state_add(DSP563XX_A, "A", m_core->m_a).formatstr("%014X");
	state_add(DSP563XX_B, "B", m_core->m_b).formatstr("%014X");
	state_add(DSP563XX_A0, "A0", m_core->m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_A1, "A1", m_core->m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_A2, "A2", m_core->m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_B0, "B0", m_core->m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_B1, "B1", m_core->m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_B2, "B2", m_core->m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_X0, "X0", m_core->m_x0).formatstr("%06X");
	state_add(DSP563XX_X1, "X1", m_core->m_x1).formatstr("%06X");
	state_add(DSP563XX_Y0, "Y0", m_core->m_y0).formatstr("%06X");
	state_add(DSP563XX_Y1, "Y1", m_core->m_y1).formatstr("%06X");
	state_add(DSP563XX_X, "X", m_core->m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_Y, "Y", m_core->m_temp).noshow().callimport().callexport();
	state_add(DSP563XX_R0, "R0", m_core->m_r[0]).formatstr("%06X");
	state_add(DSP563XX_R1, "R1", m_core->m_r[1]).formatstr("%06X");
	state_add(DSP563XX_R2, "R2", m_core->m_r[2]).formatstr("%06X");
	state_add(DSP563XX_R3, "R3", m_core->m_r[3]).formatstr("%06X");
	state_add(DSP563XX_R4, "R4", m_core->m_r[4]).formatstr("%06X");
	state_add(DSP563XX_R5, "R5", m_core->m_r[5]).formatstr("%06X");
	state_add(DSP563XX_R6, "R6", m_core->m_r[6]).formatstr("%06X");
	state_add(DSP563XX_R7, "R7", m_core->m_r[7]).formatstr("%06X");
	state_add(DSP563XX_N0, "N0", m_core->m_n[0]).formatstr("%06X");
	state_add(DSP563XX_N1, "N1", m_core->m_n[1]).formatstr("%06X");
	state_add(DSP563XX_N2, "N2", m_core->m_n[2]).formatstr("%06X");
	state_add(DSP563XX_N3, "N3", m_core->m_n[3]).formatstr("%06X");
	state_add(DSP563XX_N4, "N4", m_core->m_n[4]).formatstr("%06X");
	state_add(DSP563XX_N5, "N5", m_core->m_n[5]).formatstr("%06X");
	state_add(DSP563XX_N6, "N6", m_core->m_n[6]).formatstr("%06X");
	state_add(DSP563XX_N7, "N7", m_core->m_n[7]).formatstr("%06X");
	state_add(DSP563XX_M0, "M0", m_core->m_m[0]).formatstr("%06X").callimport();
	state_add(DSP563XX_M1, "M1", m_core->m_m[1]).formatstr("%06X").callimport();
	state_add(DSP563XX_M2, "M2", m_core->m_m[2]).formatstr("%06X").callimport();
	state_add(DSP563XX_M3, "M3", m_core->m_m[3]).formatstr("%06X").callimport();
	state_add(DSP563XX_M4, "M4", m_core->m_m[4]).formatstr("%06X").callimport();
	state_add(DSP563XX_M5, "M5", m_core->m_m[5]).formatstr("%06X").callimport();
	state_add(DSP563XX_M6, "M6", m_core->m_m[6]).formatstr("%06X").callimport();
	state_add(DSP563XX_M7, "M7", m_core->m_m[7]).formatstr("%06X").callimport();
	state_add(DSP563XX_VBA, "VBA", m_core->m_vba).formatstr("%06X");
	state_add(DSP563XX_EP, "EP", m_core->m_ep).formatstr("%06X");
	state_add(DSP563XX_SP, "SP", m_core->m_sp).formatstr("%02X");
	state_add(DSP563XX_SC, "SC", m_core->m_sc).formatstr("%02X");

	save_item(NAME(m_core->m_icount));
	save_item(NAME(m_core->m_a));
	save_item(NAME(m_core->m_b));
	save_item(NAME(m_core->m_tmp1));
	save_item(NAME(m_core->m_tmp2));
	save_item(NAME(m_core->m_stackh));
	save_item(NAME(m_core->m_stackl));
	save_item(NAME(m_core->m_pc));
	save_item(NAME(m_core->m_npc));
	save_item(NAME(m_core->m_la));
	save_item(NAME(m_core->m_lc));
	save_item(NAME(m_core->m_temp_lc));
	save_item(NAME(m_core->m_vba));
	save_item(NAME(m_core->m_irq_level));
	save_item(NAME(m_core->m_irq_vector));
	save_item(NAME(m_core->m_irq_ipl));
	save_item(NAME(m_core->m_irq_return));
	save_item(NAME(m_core->m_irq_address));
	save_item(NAME(m_core->m_irq_sp));
	save_item(NAME(m_core->m_irq_fast));
	save_item(NAME(m_core->m_x0));
	save_item(NAME(m_core->m_x1));
	save_item(NAME(m_core->m_y0));
	save_item(NAME(m_core->m_y1));
	save_item(NAME(m_core->m_ep));
	save_item(NAME(m_core->m_omr));
	save_item(NAME(m_core->m_sp));
	save_item(NAME(m_core->m_sz));
	save_item(NAME(m_core->m_r));
	save_item(NAME(m_core->m_m));
	save_item(NAME(m_core->m_n));
	save_item(NAME(m_core->m_sc));
	save_item(NAME(m_core->m_emr));
	save_item(NAME(m_core->m_mr));
	save_item(NAME(m_core->m_ccr));
	save_item(NAME(m_core->m_rep));
	save_item(NAME(m_core->m_wait));

	std::fill(m_core->m_stackh.begin(), m_core->m_stackh.end(), 0);
	std::fill(m_core->m_stackl.begin(), m_core->m_stackl.end(), 0);
	std::fill(m_core->m_r.begin(), m_core->m_r.end(), 0);
	std::fill(m_core->m_n.begin(), m_core->m_n.end(), 0);
	m_core->m_a = 0;
	m_core->m_b = 0;
	m_core->m_tmp1 = 0;
	m_core->m_tmp2 = 0;
	m_core->m_x0 = 0;
	m_core->m_x1 = 0;
	m_core->m_y0 = 0;
	m_core->m_y1 = 0;
	m_core->m_sz = 0;
	m_core->m_ep = 0;
	m_core->m_npc = 0;
	m_core->m_skip = false;
	m_core->m_temp_lc = 0;
	m_core->m_temp = 0; // For callimport/callexport use

	set_icountptr(m_core->m_icount);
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

void dsp563xx_device::device_post_load()
{
	if(m_drc)
		m_drc->post_load();
}

void dsp563xx_device::device_reset()
{
	for(int i = 0; i != 8; i++)
		set_m(i, 0xffffff);
	m_core->m_omr = 0x000300 | m_hard_omr;
	m_core->m_emr = 0xc0;
	m_core->m_mr = 0x03;
	m_core->m_ccr = 0x00;
	m_core->m_sp = 0;
	m_core->m_sc = 0;
	m_core->m_la = 0;
	m_core->m_lc = 0;
	m_core->m_vba = 0;
	m_core->m_irq_ipl = 0;
	m_core->m_irq_return = m_core->m_irq_address = m_core->m_irq_sp = 0;
	m_core->m_irq_fast = false;
	m_core->m_pc = get_reset_vector();
	m_core->m_rep = false;
	m_core->m_wait = false;
	if(m_drc)
		m_drc->reset();
}

void dsp563xx_device::set_interrupt(int level, u8 vector)
{
	// compiled code only looks for interrupts when it returns
	if(m_drc && level > m_core->m_irq_level)
		m_drc->stop_soon();
	m_core->m_irq_level = level;
	m_core->m_irq_vector = vector;
}

void dsp563xx_device::drc_modulo_changed(int index)
{
	m_drc->modulo_changed(index);
}

void dsp563xx_device::drc_loop_address_changed(offs_t address)
{
	m_drc->loop_address_changed(address);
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
	m_core->m_irq_return = m_core->m_pc;
	m_core->m_irq_address = (m_core->m_vba + m_core->m_irq_vector) & 0xffffff;
	m_core->m_irq_sp = m_core->m_sp;
	m_core->m_irq_ipl = m_core->m_irq_level;
	m_core->m_irq_fast = true;
	m_core->m_wait = false;
	m_core->m_pc = m_core->m_irq_address;
	m_intc->interrupt_taken(m_core->m_irq_vector);
}

// After each instruction of a fast interrupt
void dsp563xx_device::interrupt_flow()
{
	if(m_core->m_sp != m_core->m_irq_sp) {
		// A JSR among the two vector words forms a long interrupt: it stacks the interrupted
		// PC, clears LF, S1:S0 and SA, and raises the mask above the interrupt's IPL
		set_ssh(m_core->m_irq_return);
		m_core->m_mr = (m_core->m_mr & ~(MR_LF | MR_S1 | MR_S0 | 3)) | std::min(m_core->m_irq_ipl + 1, 3);
		m_core->m_emr &= ~EMR_SA;
		m_core->m_irq_fast = false;
	} else if(m_core->m_pc == m_core->m_irq_address + 2) {
		m_core->m_pc = m_core->m_irq_return;
		m_core->m_irq_fast = false;
	} else if(m_core->m_pc != m_core->m_irq_address + 1) {
		// a change of flow without a JSR, not allowed in a fast interrupt
		m_core->m_irq_fast = false;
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
	m_watched = std::make_unique<bool[]>(PAGES);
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
		if(m_regions) {
			for(int i = 0; i != 2; i++)
				std::fill_n(m_nread[i], PAGES, NATIVE_NONE);
		}
	}
	if(u32(mode) & u32(read_or_write::WRITE)) {
		std::fill_n(m_write.get(), PAGES, nullptr);
		std::copy_n(m_watched.get(), PAGES, m_write_slow.get());
		if(m_regions) {
			for(int i = 0; i != 2; i++)
				std::fill_n(m_nwrite[i], PAGES, NATIVE_NONE);
		}
	}
}

void dsp563xx_fast_space::native(std::array<uintptr_t, 2> *regions, u32 *const read[2], u32 *const write[2])
{
	m_regions = regions;
	for(int i = 0; i != 2; i++) {
		m_nread[i] = read[i];
		m_nwrite[i] = write[i];
	}
	for(offs_t page = 0; page != PAGES; page++)
		native_page(page);
}

// The region a page of host memory is in, from its base up to REGION_SPAN: a new region starts 4 GB
// below the first page in it
int dsp563xx_fast_space::region_of(u32 const *p)
{
	uintptr_t const a = reinterpret_cast<uintptr_t>(p);
	for(int i = 0; i != 2; i++) {
		if((*m_regions)[i] && u64(a) - (*m_regions)[i] < REGION_SPAN - (PAGE_MASK + 1) * 4)
			return i;
	}
	for(int i = 0; i != 2; i++) {
		if(!(*m_regions)[i]) {
			(*m_regions)[i] = u64(a) >= (u64(1) << 32) ? uintptr_t(u64(a) - (u64(1) << 32)) : REGION_LOW_BASE;
			return i;
		}
	}
	return -1;
}

void dsp563xx_fast_space::native_entry(offs_t page, u32 const *p, u32 *const table[2])
{
	if(!p)
		return;
	int const i = region_of(p);
	if(i >= 0)
		table[i][page] = u32((reinterpret_cast<uintptr_t>(p) - (*m_regions)[i]) / 4) - (page << PAGE_BITS);
}

void dsp563xx_fast_space::native_page(offs_t page)
{
	if(!m_regions)
		return;
	for(int i = 0; i != 2; i++) {
		m_nread[i][page] = NATIVE_NONE;
		m_nwrite[i][page] = NATIVE_NONE;
	}
	native_entry(page, m_read[page], m_nread);
	native_entry(page, m_write[page], m_nwrite);
}

int dsp563xx_fast_space::native_region(offs_t address)
{
	u32 const *const p = direct(address);
	return p ? region_of(p) : -1;
}

int dsp563xx_fast_space::native_write_region(offs_t address)
{
	offs_t const page = (address & 0xffffff) >> PAGE_BITS;
	if(!m_write[page] && !m_write_slow[page]) {
		m_write[page] = map_page(page, true);
		m_write_slow[page] = !m_write[page];
		native_page(page);
	}
	return m_write[page] ? region_of(m_write[page]) : -1;
}

u32 *dsp563xx_fast_space::range_page(offs_t page, bool write)
{
	offs_t const a = page << PAGE_BITS;
	if(write) {
		native_write_region(a);
		return m_write[page];
	}
	return direct(a) ? m_read[page] : nullptr;
}

bool dsp563xx_fast_space::range(offs_t address, bool write, offs_t &lo, offs_t &hi, u32 *&base)
{
	offs_t const page = (address & 0xffffff) >> PAGE_BITS;
	u32 *const p = range_page(page, write);
	if(!p)
		return false;
	// pages one block of host memory holds, compared as addresses: p - n may be outside any block
	uintptr_t const a = reinterpret_cast<uintptr_t>(p);
	uintptr_t const page_size = (PAGE_MASK + 1) * sizeof(u32);
	offs_t first = page, last = page;
	while(first && page - first < 64 && reinterpret_cast<uintptr_t>(range_page(first - 1, write)) == a - (page - first + 1) * page_size)
		first--;
	while(last != PAGES - 1 && last - page < 64 && reinterpret_cast<uintptr_t>(range_page(last + 1, write)) == a + (last + 1 - page) * page_size)
		last++;
	lo = first << PAGE_BITS;
	hi = (last + 1) << PAGE_BITS;
	base = p - ((page - first) << PAGE_BITS);
	return true;
}

void dsp563xx_fast_space::watch(offs_t address)
{
	offs_t const page = (address & 0xffffff) >> PAGE_BITS;
	m_watched[page] = true;
	m_write[page] = nullptr;
	m_write_slow[page] = true;
	native_page(page);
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

u32 *dsp563xx_fast_space::direct(offs_t address)
{
	offs_t const page = (address & 0xffffff) >> PAGE_BITS;
	if(!m_read[page] && !m_read_slow[page]) {
		m_read[page] = map_page(page, false);
		m_read_slow[page] = !m_read[page];
		native_page(page);
	}
	return m_read[page] ? m_read[page] + (address & PAGE_MASK) : nullptr;
}

u32 dsp563xx_fast_space::read_slow(offs_t address)
{
	offs_t const page = (address & 0xffffff) >> PAGE_BITS;
	if(!m_read_slow[page]) {
		u32 *const p = map_page(page, false);
		if(p) {
			m_read[page] = p;
			native_page(page);
			return p[address & PAGE_MASK];
		}
		m_read_slow[page] = true;
	}
	return m_access.read_dword(address);
}

void dsp563xx_fast_space::write_slow(offs_t address, u32 data)
{
	offs_t const page = (address & 0xffffff) >> PAGE_BITS;
	if(m_watched[page])
		m_watch_callback(address, data);
	if(!m_write_slow[page]) {
		u32 *const p = map_page(page, true);
		if(p) {
			m_write[page] = p;
			native_page(page);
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
	decoded &d = m_decode_cache[(m_core->m_pc ^ (m_core->m_pc >> 12)) & (DECODE_CACHE_SIZE - 1)];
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
	else if(m_drc)
		m_drc->run();
	else
		run<false>();
}

// At the end of a DO loop iteration: back to its start, or out of the loop after its last pass
void dsp563xx_device::loop_end()
{
	if(m_core->m_lc != 1 || (m_core->m_emr & EMR_FV)) {
		m_core->m_lc = m_core->m_lc ? m_core->m_lc-1 : 0xffff;
		m_core->m_npc = get_ssh();
	} else {
		// LF and FV are the only SR bits restored at the end of a loop
		m_core->m_mr = (m_core->m_mr & ~MR_LF) | ((get_ssl() >> 8) & MR_LF);
		m_core->m_emr = (m_core->m_emr & ~EMR_FV) | ((get_ssl() >> 16) & EMR_FV);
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
	if(m_core->m_irq_level >= (m_core->m_mr & 3) && !m_core->m_rep && !m_core->m_irq_fast)
		take_interrupt();
	if(m_core->m_wait) {
		debugger_wait_hook();
		m_core->m_icount = 0;
		return false;
	}
	if(Debug)
		debugger_instruction_hook(m_core->m_pc);
	u32 const opcode = m_p.read_dword(m_core->m_pc) & 0xffffff;
	bool loop = (m_core->m_mr & MR_LF) && m_core->m_pc == m_core->m_la;
	const decoded &dec = decode(opcode);
	op_fn const first = dec.first;
	op_fn const ipar = dec.ipar;
	op_fn const post = dec.post;
	bool const ex = dec.ex;
	u32 exv;
	if(ex) {
		exv = m_p.read_dword(m_core->m_pc+1) & 0xffffff;
		loop = loop || ((m_core->m_mr & MR_LF) && m_core->m_pc+1 == m_core->m_la);
	} else
		exv = 0;
	if(m_core->m_rep) {
		if(m_core->m_lc != 1)
			m_core->m_lc = m_core->m_lc ? m_core->m_lc-1 : 0xffff;
		else {
			m_core->m_lc = m_core->m_temp_lc;
			m_core->m_rep = false;
		}
	}
	// The last pass of a repeated instruction carries on as normal, so
	// a repeated instruction at LA still ends its DO loop iteration
	if(!m_core->m_rep) {
		m_core->m_npc = (m_core->m_pc + (ex ? 2 : 1)) & 0xffffff;
		if(loop)
			loop_end();
	}
	m_core->m_skip = false;
	if(first)
		(this->*first)(opcode, exv);
	if(ipar && !m_core->m_skip)
		(this->*ipar)(opcode, exv);
	if(post)
		(this->*post)(opcode, exv);
	m_core->m_icount --;
	m_core->m_pc = m_core->m_npc;
	if(m_core->m_irq_fast && !m_core->m_rep)
		interrupt_flow();
	return true;
}

template<bool Debug> void dsp563xx_device::run()
{
	while(m_core->m_icount > 0) {
		if(!step<Debug>())
			break;
	}
}

bool dsp563xx_device::interpret_one()
{
	return step<false>();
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
	case DSP563XX_A0: set_a0(m_core->m_temp); break;
	case DSP563XX_A1: set_a1(m_core->m_temp); break;
	case DSP563XX_A2: set_a2(m_core->m_temp); break;
	case DSP563XX_B0: set_b0(m_core->m_temp); break;
	case DSP563XX_B1: set_b1(m_core->m_temp); break;
	case DSP563XX_B2: set_b2(m_core->m_temp); break;
	case DSP563XX_X: set_x(m_core->m_temp); break;
	case DSP563XX_Y: set_y(m_core->m_temp); break;
	case DSP563XX_LA: set_la(m_core->m_la); break;
	case DSP563XX_M0: case DSP563XX_M1: case DSP563XX_M2: case DSP563XX_M3:
	case DSP563XX_M4: case DSP563XX_M5: case DSP563XX_M6: case DSP563XX_M7:
		set_m(entry.index() - DSP563XX_M0, m_core->m_m[entry.index() - DSP563XX_M0]);
		break;
	default:
		logerror("Unhandled state import %d\n", entry.index());
	}
}

void dsp563xx_device::state_export(const device_state_entry &entry)
{
	switch(entry.index()) {
	case DSP563XX_A0: m_core->m_temp = get_a0(); break;
	case DSP563XX_A1: m_core->m_temp = get_a1(); break;
	case DSP563XX_A2: m_core->m_temp = get_a2(); break;
	case DSP563XX_B0: m_core->m_temp = get_b0(); break;
	case DSP563XX_B1: m_core->m_temp = get_b1(); break;
	case DSP563XX_B2: m_core->m_temp = get_b2(); break;
	case DSP563XX_X: m_core->m_temp = get_x(); break;
	case DSP563XX_Y: m_core->m_temp = get_y(); break;
	default:
		logerror("Unhandled state export %d\n", entry.index());
	}
}

void dsp563xx_device::state_string_export(const device_state_entry &entry, std::string &str) const
{
	switch(entry.index()) {
	case STATE_GENFLAGS:
		str = string_format("%c%c%c%c%c%c%c%c",
							(m_core->m_ccr & CCR_S) ? 'S' : '-',
							(m_core->m_ccr & CCR_L) ? 'L' : '-',
							(m_core->m_ccr & CCR_E) ? 'E' : '-',
							(m_core->m_ccr & CCR_U) ? 'U' : '-',
							(m_core->m_ccr & CCR_N) ? 'N' : '-',
							(m_core->m_ccr & CCR_Z) ? 'Z' : '-',
							(m_core->m_ccr & CCR_V) ? 'V' : '-',
							(m_core->m_ccr & CCR_C) ? 'C' : '-');
		break;
	}
}

std::unique_ptr<util::disasm_interface> dsp563xx_device::create_disassembler()
{
	return std::make_unique<dsp563xx_disassembler>();
}

// ADC: D = D + S + C, where C is the carry flag (read before the op) added
// at the accumulator LSB.  Same flag model as do_add56.
u64 dsp563xx_device::do_adc56(u64 v1, u64 v2)
{
	u64 cin = (m_core->m_ccr & CCR_C) ? 1 : 0;

	m_core->m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V|CCR_C);

	s64 r = ((s64)v2 - ((s64)(v2 >> 55) << 56)) + (s64)(v1 + cin);

	u64 umask = (u64)r & 0xffffffffffffff;
	update_eun56(umask);
	if(!umask)
		m_core->m_ccr |= CCR_Z;
	if(BIT(r, 56) != BIT(r, 55))
		m_core->m_ccr |= CCR_L|CCR_V;
	if(BIT(v2 + (v1 & 0xffffffffffffff) + cin, 56))
		m_core->m_ccr |= CCR_C;

	return umask;
}

// SBC: D = D - S - C, where C is the borrow left by the previous operation
// (DSP56300 Family Manual, SBC).  Same flag model as do_sub56.
u64 dsp563xx_device::do_sbc56(u64 v1, u64 v2)
{
	u64 bin = (m_core->m_ccr & CCR_C) ? 1 : 0;

	m_core->m_ccr &= ~(CCR_E|CCR_U|CCR_N|CCR_Z|CCR_V|CCR_C);

	s64 r = ((s64)v2 - ((s64)(v2 >> 55) << 56)) - (s64)(v1 + bin);

	u64 umask = (u64)r & 0xffffffffffffff;
	update_eun56(umask);
	if(!umask)
		m_core->m_ccr |= CCR_Z;
	if(BIT(r, 56) != BIT(r, 55))
		m_core->m_ccr |= CCR_L|CCR_V;
	if(BIT(v2 - (v1 & 0xffffffffffffff) - bin, 56))
		m_core->m_ccr |= CCR_C;

	return umask;
}

u32 dsp563xx_device::do_lsl24(u8 n, u32 v)
{
	m_core->m_ccr &= ~(CCR_N|CCR_Z|CCR_V|CCR_C);
	u32 res = (n >= 24) ? 0 : ((v << n) & 0xffffff);
	if(BIT(res, 23))
		m_core->m_ccr |= CCR_N;
	if(!res)
		m_core->m_ccr |= CCR_Z;
	if(n != 0 && n <= 24 && BIT(v, 24-n))
		m_core->m_ccr |= CCR_C;

	return res;
}

u32 dsp563xx_device::do_lsr24(u8 n, u32 v)
{
	m_core->m_ccr &= ~(CCR_N|CCR_Z|CCR_V|CCR_C);
	u32 res = (n >= 24) ? 0 : (v >> n);
	if(BIT(res, 23))
		m_core->m_ccr |= CCR_N;
	if(!res)
		m_core->m_ccr |= CCR_Z;
	if(n != 0 && n <= 24 && BIT(v, n-1))
		m_core->m_ccr |= CCR_C;

	return res;
}

u32 dsp563xx_device::do_rol24(u32 v)
{
	bool old_c = (m_core->m_ccr & CCR_C) != 0;
	m_core->m_ccr &= ~(CCR_N|CCR_Z|CCR_V|CCR_C);
	u32 res = (((u32)v << 1) | (old_c ? 1 : 0)) & 0xffffff;
	if(BIT(res, 23))
		m_core->m_ccr |= CCR_N;
	if(!res)
		m_core->m_ccr |= CCR_Z;
	if(BIT(v, 23))
		m_core->m_ccr |= CCR_C;

	return res;
}

u32 dsp563xx_device::do_ror24(u32 v)
{
	bool old_c = (m_core->m_ccr & CCR_C) != 0;
	m_core->m_ccr &= ~(CCR_N|CCR_Z|CCR_V|CCR_C);
	u32 res = (v >> 1) | ((old_c ? 1 : 0) << 23);
	if(BIT(res, 23))
		m_core->m_ccr |= CCR_N;
	if(!res)
		m_core->m_ccr |= CCR_Z;
	if(BIT(v, 0))
		m_core->m_ccr |= CCR_C;

	return res;
}
