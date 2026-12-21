// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP563xx interrupt controller
//
// Holds IPR-C and IPR-P and the pending requests, and tells the core the
// highest one (DSP56300 family manual 2.3.2.6): the highest IPL wins, and
// within an IPL the chip's fixed order.  The core compares it with the SR
// interrupt mask, takes it and calls interrupt_taken().
//
// Not handled: the level-3 exceptions other than NMI (stack error, illegal
// instruction, debug request, trap) and the DMA channel interrupts.

#include "emu.h"
#include "intc.h"

#include "dsp563xx.h"

#include <algorithm>

DEFINE_DEVICE_TYPE(DSP563XX_INTC, dsp563xx_intc_device, "dsp563xx_intc", "DSP563xx interrupt controller")

dsp563xx_intc_device::dsp563xx_intc_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock) :
	device_t(mconfig, DSP563XX_INTC, tag, owner, clock),
	m_cpu(*this, finder_base::DUMMY_TAG),
	m_ack_cb(*this),
	m_sources(nullptr),
	m_source_count(0),
	m_inputs(0)
{
}

void dsp563xx_intc_device::device_start()
{
	std::fill(m_index.begin(), m_index.end(), NO_SOURCE);
	m_hc_index = -1;
	for(int i = 0; i != 4; i++)
		m_index[(0x10 >> 1) + i] = i;
	for(int i = 0; i != m_source_count; i++) {
		if(m_sources[i].vector == HOST_COMMAND)
			m_hc_index = FIRST_SOURCE + i;
		else
			m_index[m_sources[i].vector >> 1] = FIRST_SOURCE + i;
	}

	m_pending = 0;
	m_iprc = m_iprp = 0;
	m_hc_vector = 0;
	m_nmi = false;

	save_item(NAME(m_pending));
	save_item(NAME(m_iprc));
	save_item(NAME(m_iprp));
	save_item(NAME(m_hc_vector));
	save_item(NAME(m_inputs));
	save_item(NAME(m_nmi));
}

void dsp563xx_intc_device::device_reset()
{
	m_iprc = m_iprp = 0;
	m_pending = 0;
	m_nmi = false;
	update();
}

// The IPL of a pending bit, or -1 when its source is disabled
int dsp563xx_intc_device::level(int index) const
{
	u32 const field = index < FIRST_SOURCE ? (m_iprc >> (3 * index)) & 3 : (m_iprp >> m_sources[index - FIRST_SOURCE].iprp_shift) & 3;
	return int(field) - 1;
}

void dsp563xx_intc_device::update()
{
	int best_level = -1;
	u8 best_vector = 0;
	if(m_nmi) {
		best_level = 3;
		best_vector = 0x0a;
	} else {
		for(int i = 0; i != FIRST_SOURCE + m_source_count; i++) {
			if(!BIT(m_pending, i))
				continue;
			int const l = level(i);
			if(l > best_level) {
				best_level = l;
				best_vector = i < FIRST_SOURCE ? 0x10 + 2 * i : i == m_hc_index ? m_hc_vector : m_sources[i - FIRST_SOURCE].vector;
			}
		}
	}
	m_cpu->set_interrupt(best_level, best_vector);
}

void dsp563xx_intc_device::set_request(u8 vector, bool state)
{
	u8 const index = m_index[(vector >> 1) & 0x7f];
	if(index == NO_SOURCE || index < FIRST_SOURCE) {
		logerror("request on vector %02x, which has no peripheral source\n", vector);
		return;
	}
	if(BIT(m_pending, index) == state)
		return;
	m_pending ^= u64(1) << index;
	update();
}

// HCP with HCIE, at the vector in the HI08's CVR
void dsp563xx_intc_device::set_host_command(u8 vector, bool state)
{
	if(m_hc_index < 0)
		return;
	m_hc_vector = vector;
	if(state)
		m_pending |= u64(1) << m_hc_index;
	else
		m_pending &= ~(u64(1) << m_hc_index);
	update();
}

// IRQA-IRQD are level-sensitive, or edge-triggered when their IPR-C mode bit is set; NMI is edge-triggered.
// The edge latch of a disabled IRQ (IPL field 00) stays reset (family manual 2.3.2.1).
void dsp563xx_intc_device::set_input(int input, int state)
{
	if(BIT(m_inputs, input) == bool(state))
		return;
	m_inputs ^= 1 << input;
	if(input == INPUT_NMI) {
		if(state)
			m_nmi = true;
	} else if(!BIT(m_iprc, 3 * input + 2)) {
		if(state)
			m_pending |= 1 << input;
		else
			m_pending &= ~(1 << input);
	} else if(state && level(input) >= 0) {
		m_pending |= 1 << input;
	}
	update();
}

void dsp563xx_intc_device::interrupt_taken(u8 vector)
{
	if(vector == 0x0a) {
		m_nmi = false;
	} else if(vector >= 0x10 && vector <= 0x16) {
		int const input = (vector - 0x10) >> 1;
		if(BIT(m_iprc, 3 * input + 2))
			m_pending &= ~(1 << input);
	}
	m_ack_cb(vector);
	update();
}

u32 dsp563xx_intc_device::iprc_r()
{
	return m_iprc;
}

void dsp563xx_intc_device::iprc_w(u32 data)
{
	m_iprc = data & 0xffffff;
	for(int i = 0; i != 4; i++) {
		if(!BIT(m_iprc, 3 * i + 2)) {
			if(BIT(m_inputs, i))
				m_pending |= 1 << i;
			else
				m_pending &= ~(1 << i);
		} else if(level(i) < 0) {
			m_pending &= ~(1 << i);
		}
	}
	update();
}

u32 dsp563xx_intc_device::iprp_r()
{
	return m_iprp;
}

void dsp563xx_intc_device::iprp_w(u32 data)
{
	m_iprp = data & 0xffffff;
	update();
}
