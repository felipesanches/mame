// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP 563xx Enhanced Synchronous Serial Interface (ESSI)
//
// Slot timing, the SSISR flags and the interrupt requests of the DSP56303
// user manual, chapter 7.  Each slot timer tick is one word on the serial
// line.  The transmitted words of a frame, from the one the frame sync marks
// on, are collected and output together on the sound stream, which runs at
// the frame rate.  Bit order and word alignment within a slot are not
// modelled: the 24-bit transmit register is output whole.
//
// TODO:
// - asynchronous mode (CRB SYN clear) with a separate receive clock
// - on-demand mode (network mode with DC = 0)
// - the serial flags (OF0/OF1, IF0/IF1) and GPIO use of the port pins
// - received words from a sound stream input

#include "emu.h"
#include "essi.h"

#include "intc.h"

#include <algorithm>

DEFINE_DEVICE_TYPE(DSP563XX_ESSI, dsp563xx_essi_device, "dsp563xx_essi", "DSP563xx ESSI")

dsp563xx_essi_device::dsp563xx_essi_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock) :
	device_t(mconfig, DSP563XX_ESSI, tag, owner, clock),
	device_sound_interface(mconfig, *this),
	m_intc(*this, finder_base::DUMMY_TAG),
	m_rx_cb(*this, 0),
	m_stream(nullptr),
	m_slot_timer(nullptr),
	m_sck_clock(0),
	m_vector(0x30)
{
}

void dsp563xx_essi_device::device_start()
{
	m_stream = stream_alloc(0, OUTPUTS, 48000);
	m_slot_timer = timer_alloc(FUNC(dsp563xx_essi_device::slot_tick), this);

	save_item(NAME(m_cra));
	save_item(NAME(m_crb));
	save_item(NAME(m_ssisr));
	save_item(NAME(m_tsma));
	save_item(NAME(m_tsmb));
	save_item(NAME(m_rsma));
	save_item(NAME(m_rsmb));
	save_item(NAME(m_pcr));
	save_item(NAME(m_prr));
	save_item(NAME(m_pdr));
	save_item(NAME(m_tx));
	save_item(NAME(m_rx));
	save_item(NAME(m_tx_written));
	save_item(NAME(m_tsr_written));
	save_item(NAME(m_tue_seen));
	save_item(NAME(m_roe_seen));
	save_item(NAME(m_slot));
	save_item(NAME(m_frame));
	save_item(NAME(m_output));
}

void dsp563xx_essi_device::device_reset()
{
	m_cra = m_crb = m_ssisr = 0;
	// slot masks reset to all slots enabled (7.4.9, 7.4.10)
	m_tsma = m_tsmb = m_rsma = m_rsmb = 0xffff;
	m_pcr = m_prr = m_pdr = 0;
	std::fill(std::begin(m_tx), std::end(m_tx), 0);
	m_rx = 0;
	m_tx_written = 0;
	m_tsr_written = false;
	m_tue_seen = m_roe_seen = false;
	m_slot = 0;
	m_stream->update();
	std::fill(std::begin(m_frame), std::end(m_frame), 0);
	std::fill(std::begin(m_output), std::end(m_output), 0);
	m_slot_timer->adjust(attotime::never);
	update_irqs();
}

void dsp563xx_essi_device::map(address_map &map)
{
	map(0x1*4, 0x1*4+3).rw(FUNC(dsp563xx_essi_device::rsmb_r), FUNC(dsp563xx_essi_device::rsmb_w));
	map(0x2*4, 0x2*4+3).rw(FUNC(dsp563xx_essi_device::rsma_r), FUNC(dsp563xx_essi_device::rsma_w));
	map(0x3*4, 0x3*4+3).rw(FUNC(dsp563xx_essi_device::tsmb_r), FUNC(dsp563xx_essi_device::tsmb_w));
	map(0x4*4, 0x4*4+3).rw(FUNC(dsp563xx_essi_device::tsma_r), FUNC(dsp563xx_essi_device::tsma_w));
	map(0x5*4, 0x5*4+3).rw(FUNC(dsp563xx_essi_device::cra_r), FUNC(dsp563xx_essi_device::cra_w));
	map(0x6*4, 0x6*4+3).rw(FUNC(dsp563xx_essi_device::crb_r), FUNC(dsp563xx_essi_device::crb_w));
	map(0x7*4, 0x7*4+3).r(FUNC(dsp563xx_essi_device::ssisr_r));
	map(0x8*4, 0x8*4+3).r(FUNC(dsp563xx_essi_device::rx_r));
	map(0x9*4, 0x9*4+3).w(FUNC(dsp563xx_essi_device::tsr_w));
	map(0xa*4, 0xa*4+3).w(FUNC(dsp563xx_essi_device::tx_w<2>));
	map(0xb*4, 0xb*4+3).w(FUNC(dsp563xx_essi_device::tx_w<1>));
	map(0xc*4, 0xc*4+3).w(FUNC(dsp563xx_essi_device::tx_w<0>));
	map(0xd*4, 0xd*4+3).rw(FUNC(dsp563xx_essi_device::pdr_r), FUNC(dsp563xx_essi_device::pdr_w));
	map(0xe*4, 0xe*4+3).rw(FUNC(dsp563xx_essi_device::prr_r), FUNC(dsp563xx_essi_device::prr_w));
	map(0xf*4, 0xf*4+3).rw(FUNC(dsp563xx_essi_device::pcr_r), FUNC(dsp563xx_essi_device::pcr_w));
}

// TE0, TE1 and TE2 (CRB bits 16, 15 and 14) as a mask of transmitters
u8 dsp563xx_essi_device::tx_enabled() const
{
	return bitswap<3>(m_crb, 14, 15, 16);
}

// Slot length in bits for WL (Table 7-2); reserved codes count as 32
int dsp563xx_essi_device::slot_bits() const
{
	static constexpr u8 SLOT_BITS[8] = { 8, 12, 16, 24, 32, 32, 32, 32 };
	return SLOT_BITS[(m_cra >> 19) & 7];
}

// DC + 1 slots per frame (7.4.1.4)
u32 dsp563xx_essi_device::slots_per_frame() const
{
	return ((m_cra >> 12) & 0x1f) + 1;
}

void dsp563xx_essi_device::reschedule()
{
	bool const run = tx_enabled() || (m_crb & CRB_RE);

	u32 bitclk;
	if(m_crb & CRB_SCKD)
		bitclk = clock() / (2 * ((m_cra & CRA_PSR) ? 1 : 8) * ((m_cra & 0xff) + 1));
	else
		bitclk = m_sck_clock;

	if(!run || !bitclk) {
		m_slot_timer->adjust(attotime::never);
		return;
	}

	u32 const rate = bitclk / (slot_bits() * slots_per_frame());
	if(rate && m_stream->sample_rate() != rate) {
		m_stream->update();
		m_stream->set_sample_rate(rate);
	}

	attotime const period = attotime::from_hz(bitclk) * slot_bits();
	if(m_slot_timer->period() != period)
		m_slot_timer->adjust(period, 0, period);
}

void dsp563xx_essi_device::update_irqs()
{
	bool const tx_exc = (m_crb & CRB_TEIE) && (m_ssisr & SR_TUE) && (m_ssisr & SR_TDE);
	m_intc->set_request(m_vector + V_TX_EXC, tx_exc);
	m_intc->set_request(m_vector + V_TX, !tx_exc && (m_crb & CRB_TIE) && (m_ssisr & SR_TDE));

	bool const rx_exc = (m_crb & CRB_REIE) && (m_ssisr & SR_ROE) && (m_ssisr & SR_RDF);
	m_intc->set_request(m_vector + V_RX_EXC, rx_exc);
	m_intc->set_request(m_vector + V_RX, !rx_exc && (m_crb & CRB_RIE) && (m_ssisr & SR_RDF));
}

// The frame sync starts a new frame: the words of the last one go to the sound output
void dsp563xx_essi_device::end_frame()
{
	m_stream->update();
	std::copy(std::begin(m_frame), std::end(m_frame), std::begin(m_output));
	std::fill(std::begin(m_frame), std::end(m_frame), 0);
}

void dsp563xx_essi_device::sound_stream_update(sound_stream &stream)
{
	for(int i = 0; i != OUTPUTS; i++)
		stream.fill(i, util::sext(m_output[i], 24) / 8'388'608.0);
}

TIMER_CALLBACK_MEMBER(dsp563xx_essi_device::slot_tick)
{
	u32 const n = slots_per_frame();
	// the previous tick was the frame's last slot
	bool const ended = m_slot == n;
	if(m_slot >= n)
		m_slot = 0;
	bool const first = m_slot == 0;
	bool const last = m_slot == n - 1;
	// network mode transfers in every slot the mask enables, normal mode once per frame
	bool const network = m_crb & CRB_MOD;

	if(first)
		end_frame();

	u8 const te = tx_enabled();
	if(te) {
		bool const active = network ? BIT((m_tsmb << 16) | m_tsma, m_slot) : first;
		if(active) {
			if(!m_tsr_written) {
				// underrun: the previous words go out again (7.4.3.5)
				if((m_tx_written & te) != te)
					m_ssisr |= SR_TUE;
				if(m_slot < 2) {
					for(int i = 0; i != 3; i++) {
						if(BIT(te, i))
							m_frame[2*i + m_slot] = m_tx[i];
					}
				}
			}
			m_tx_written = 0;
			m_tsr_written = false;
			m_ssisr |= SR_TDE;
		}
		m_ssisr = (m_ssisr & ~SR_TFS) | (first ? SR_TFS : 0);
		// at the start of the last slot (7.4.2.20)
		if(last && network && (m_crb & CRB_TLIE))
			m_intc->set_request(m_vector + V_TX_LAST, true);
	}

	if(m_crb & CRB_RE) {
		bool const active = network ? BIT((m_rsmb << 16) | m_rsma, m_slot) : first;
		if(active) {
			if(m_ssisr & SR_RDF)
				m_ssisr |= SR_ROE;
			m_rx = m_rx_cb(m_slot) & 0xffffff;
			m_ssisr |= SR_RDF;
		}
		m_ssisr = (m_ssisr & ~SR_RFS) | (first ? SR_RFS : 0);
		// after the last slot ends (7.4.2.21)
		if(ended && network && (m_crb & CRB_RLIE))
			m_intc->set_request(m_vector + V_RX_LAST, true);
	}

	update_irqs();
	m_slot++;
}

// The last slot interrupts are requested once per frame and clear when serviced
void dsp563xx_essi_device::interrupt_taken(u8 vector)
{
	if(vector == m_vector + V_TX_LAST || vector == m_vector + V_RX_LAST)
		m_intc->set_request(vector, false);
}

u32 dsp563xx_essi_device::ssisr_r()
{
	if(!machine().side_effects_disabled()) {
		if(m_ssisr & SR_TUE)
			m_tue_seen = true;
		if(m_ssisr & SR_ROE)
			m_roe_seen = true;
	}
	return m_ssisr;
}

u32 dsp563xx_essi_device::cra_r()
{
	return m_cra;
}

void dsp563xx_essi_device::cra_w(u32 data)
{
	m_cra = data & 0x7df8ff;
	reschedule();
}

u32 dsp563xx_essi_device::crb_r()
{
	return m_crb;
}

void dsp563xx_essi_device::crb_w(u32 data)
{
	m_crb = data & 0xffffff;
	if(!tx_enabled()) {
		m_ssisr &= ~(SR_TFS | SR_TUE | SR_TDE);
		m_tx_written = 0;
		m_tue_seen = false;
		// the transmit lines are tri-stated
		m_stream->update();
		std::fill(std::begin(m_frame), std::end(m_frame), 0);
		std::fill(std::begin(m_output), std::end(m_output), 0);
	}
	if(!(m_crb & CRB_RE)) {
		m_ssisr &= ~(SR_RFS | SR_ROE | SR_RDF);
		m_roe_seen = false;
	}
	if(!(m_crb & CRB_TLIE))
		m_intc->set_request(m_vector + V_TX_LAST, false);
	if(!(m_crb & CRB_RLIE))
		m_intc->set_request(m_vector + V_RX_LAST, false);
	reschedule();
	update_irqs();
}

template <int N>
void dsp563xx_essi_device::tx_w(u32 data)
{
	m_tx[N] = data & 0xffffff;
	m_tx_written |= 1 << N;
	u8 const te = tx_enabled();
	if((m_tx_written & te) == te) {
		m_ssisr &= ~SR_TDE;
		if(m_tue_seen) {
			m_ssisr &= ~SR_TUE;
			m_tue_seen = false;
		}
	}
	update_irqs();
}

void dsp563xx_essi_device::tsr_w(u32 data)
{
	// the next slot is tri-stated instead of transmitted
	m_tsr_written = true;
	m_ssisr &= ~SR_TDE;
	if(m_tue_seen) {
		m_ssisr &= ~SR_TUE;
		m_tue_seen = false;
	}
	update_irqs();
}

u32 dsp563xx_essi_device::rx_r()
{
	if(!machine().side_effects_disabled()) {
		m_ssisr &= ~SR_RDF;
		if(m_roe_seen) {
			m_ssisr &= ~SR_ROE;
			m_roe_seen = false;
		}
		update_irqs();
	}
	return m_rx;
}

u32 dsp563xx_essi_device::tsma_r() { return m_tsma; }
void dsp563xx_essi_device::tsma_w(u32 data) { m_tsma = data & 0xffff; }
u32 dsp563xx_essi_device::tsmb_r() { return m_tsmb; }
void dsp563xx_essi_device::tsmb_w(u32 data) { m_tsmb = data & 0xffff; }
u32 dsp563xx_essi_device::rsma_r() { return m_rsma; }
void dsp563xx_essi_device::rsma_w(u32 data) { m_rsma = data & 0xffff; }
u32 dsp563xx_essi_device::rsmb_r() { return m_rsmb; }
void dsp563xx_essi_device::rsmb_w(u32 data) { m_rsmb = data & 0xffff; }
u32 dsp563xx_essi_device::pcr_r() { return m_pcr; }
void dsp563xx_essi_device::pcr_w(u32 data) { m_pcr = data & 0x3f; }
u32 dsp563xx_essi_device::prr_r() { return m_prr; }
void dsp563xx_essi_device::prr_w(u32 data) { m_prr = data & 0x3f; }
u32 dsp563xx_essi_device::pdr_r() { return m_pdr; }
void dsp563xx_essi_device::pdr_w(u32 data) { m_pdr = data & 0x3f; }
