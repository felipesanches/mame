// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP 5636x Enhanced Serial Audio Interface (ESAI)
//
// Slot timing, the SAISR flags and the interrupt requests of the DSP56362
// user manual, chapter 8.  Each slot timer tick is one word on the serial
// lines.  The transmitted words of a frame, from the one the frame sync marks
// on, are collected and output together on the sound stream, which runs at
// the frame rate.  Bit order and word alignment within a slot are not
// modelled: the 24-bit transmit registers are output whole.
//
// TODO:
// - asynchronous receiver clocking (RCCR) when the transmitter is also running
// - on-demand mode (network mode with TDC/RDC = 0)
// - the high frequency clocks (HCKT/HCKR) and the serial flags (OFx/IFx)
// - received words from a sound stream input

#include "emu.h"
#include "esai.h"

#include "intc.h"

#include <algorithm>

DEFINE_DEVICE_TYPE(DSP5636X_ESAI, dsp5636x_esai_device, "dsp5636x_esai", "DSP5636x ESAI")

dsp5636x_esai_device::dsp5636x_esai_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock) :
	device_t(mconfig, DSP5636X_ESAI, tag, owner, clock),
	device_sound_interface(mconfig, *this),
	m_intc(*this, finder_base::DUMMY_TAG),
	m_rx_cb(*this, 0),
	m_stream(nullptr),
	m_slot_timer(nullptr),
	m_sckt_clock(0)
{
}

void dsp5636x_esai_device::device_start()
{
	m_stream = stream_alloc(0, OUTPUTS, 48000);
	m_slot_timer = timer_alloc(FUNC(dsp5636x_esai_device::slot_tick), this);

	save_item(NAME(m_tcr));
	save_item(NAME(m_tccr));
	save_item(NAME(m_rcr));
	save_item(NAME(m_rccr));
	save_item(NAME(m_saicr));
	save_item(NAME(m_saisr));
	save_item(NAME(m_tsma));
	save_item(NAME(m_tsmb));
	save_item(NAME(m_rsma));
	save_item(NAME(m_rsmb));
	save_item(NAME(m_pcrc));
	save_item(NAME(m_prrc));
	save_item(NAME(m_pdrc));
	save_item(NAME(m_tx));
	save_item(NAME(m_rx));
	save_item(NAME(m_tx_written));
	save_item(NAME(m_rx_read));
	save_item(NAME(m_tsr_written));
	save_item(NAME(m_tue_seen));
	save_item(NAME(m_roe_seen));
	save_item(NAME(m_slot));
	save_item(NAME(m_frame));
	save_item(NAME(m_output));
}

void dsp5636x_esai_device::device_reset()
{
	m_tcr = m_tccr = m_rcr = m_rccr = m_saicr = m_saisr = 0;
	// slot masks reset to all slots enabled (8.3.12, 8.3.13)
	m_tsma = m_tsmb = m_rsma = m_rsmb = 0xffff;
	m_pcrc = m_prrc = m_pdrc = 0;
	std::fill(std::begin(m_tx), std::end(m_tx), 0);
	std::fill(std::begin(m_rx), std::end(m_rx), 0);
	m_tx_written = m_rx_read = 0;
	m_tsr_written = false;
	m_tue_seen = m_roe_seen = false;
	m_slot = 0;
	m_stream->update();
	std::fill(std::begin(m_frame), std::end(m_frame), 0);
	std::fill(std::begin(m_output), std::end(m_output), 0);
	m_slot_timer->adjust(attotime::never);
	update_irqs();
}

void dsp5636x_esai_device::map(address_map &map)
{
	map(0x00*4, 0x00*4+3).w(FUNC(dsp5636x_esai_device::tx_w<0>));
	map(0x01*4, 0x01*4+3).w(FUNC(dsp5636x_esai_device::tx_w<1>));
	map(0x02*4, 0x02*4+3).w(FUNC(dsp5636x_esai_device::tx_w<2>));
	map(0x03*4, 0x03*4+3).w(FUNC(dsp5636x_esai_device::tx_w<3>));
	map(0x04*4, 0x04*4+3).w(FUNC(dsp5636x_esai_device::tx_w<4>));
	map(0x05*4, 0x05*4+3).w(FUNC(dsp5636x_esai_device::tx_w<5>));
	map(0x06*4, 0x06*4+3).w(FUNC(dsp5636x_esai_device::tsr_w));
	map(0x08*4, 0x08*4+3).r(FUNC(dsp5636x_esai_device::rx_r<0>));
	map(0x09*4, 0x09*4+3).r(FUNC(dsp5636x_esai_device::rx_r<1>));
	map(0x0a*4, 0x0a*4+3).r(FUNC(dsp5636x_esai_device::rx_r<2>));
	map(0x0b*4, 0x0b*4+3).r(FUNC(dsp5636x_esai_device::rx_r<3>));
	map(0x13*4, 0x13*4+3).r(FUNC(dsp5636x_esai_device::saisr_r));
	map(0x14*4, 0x14*4+3).rw(FUNC(dsp5636x_esai_device::saicr_r), FUNC(dsp5636x_esai_device::saicr_w));
	map(0x15*4, 0x15*4+3).rw(FUNC(dsp5636x_esai_device::tcr_r), FUNC(dsp5636x_esai_device::tcr_w));
	map(0x16*4, 0x16*4+3).rw(FUNC(dsp5636x_esai_device::tccr_r), FUNC(dsp5636x_esai_device::tccr_w));
	map(0x17*4, 0x17*4+3).rw(FUNC(dsp5636x_esai_device::rcr_r), FUNC(dsp5636x_esai_device::rcr_w));
	map(0x18*4, 0x18*4+3).rw(FUNC(dsp5636x_esai_device::rccr_r), FUNC(dsp5636x_esai_device::rccr_w));
	map(0x19*4, 0x19*4+3).rw(FUNC(dsp5636x_esai_device::tsma_r), FUNC(dsp5636x_esai_device::tsma_w));
	map(0x1a*4, 0x1a*4+3).rw(FUNC(dsp5636x_esai_device::tsmb_r), FUNC(dsp5636x_esai_device::tsmb_w));
	map(0x1b*4, 0x1b*4+3).rw(FUNC(dsp5636x_esai_device::rsma_r), FUNC(dsp5636x_esai_device::rsma_w));
	map(0x1c*4, 0x1c*4+3).rw(FUNC(dsp5636x_esai_device::rsmb_r), FUNC(dsp5636x_esai_device::rsmb_w));
	map(0x1d*4, 0x1d*4+3).rw(FUNC(dsp5636x_esai_device::pdrc_r), FUNC(dsp5636x_esai_device::pdrc_w));
	map(0x1e*4, 0x1e*4+3).rw(FUNC(dsp5636x_esai_device::prrc_r), FUNC(dsp5636x_esai_device::prrc_w));
	map(0x1f*4, 0x1f*4+3).rw(FUNC(dsp5636x_esai_device::pcrc_r), FUNC(dsp5636x_esai_device::pcrc_w));
}

// Slot length in bits for TSWS/RSWS (Table 8-7); reserved codes count as 32
constexpr int dsp5636x_esai_device::slot_bits(u32 cr)
{
	switch((cr >> 10) & 0x1f) {
	case 0x00:
		return 8;
	case 0x04: case 0x01:
		return 12;
	case 0x08: case 0x05: case 0x02:
		return 16;
	case 0x0c: case 0x09: case 0x06: case 0x03:
		return 20;
	case 0x10: case 0x0d: case 0x0a: case 0x07: case 0x1e:
		return 24;
	default:
		return 32;
	}
}

u32 dsp5636x_esai_device::slots_per_frame() const
{
	bool const tx = (m_tcr & 0x3f) || BIT(m_saicr, 6);
	return (((tx ? m_tccr : m_rccr) >> 9) & 0x1f) + 1;
}

void dsp5636x_esai_device::reschedule()
{
	// the transmitter clocks both sections in synchronous mode (SAICR SYN)
	bool const tx = (m_tcr & 0x3f) || BIT(m_saicr, 6);
	bool const rx = m_rcr & 0x0f;
	u32 const cr = tx ? m_tcr : m_rcr;
	u32 const ccr = tx ? m_tccr : m_rccr;

	u32 bitclk;
	if(ccr & CCR_CKD)
		bitclk = clock() / (2 * ((ccr & CCR_PSR) ? 1 : 8) * ((ccr & 0xff) + 1) * (((ccr >> 14) & 0xf) + 1));
	else
		bitclk = m_sckt_clock;

	if(!(tx || rx) || !bitclk) {
		m_slot_timer->adjust(attotime::never);
		return;
	}

	u32 const rate = bitclk / (slot_bits(cr) * slots_per_frame());
	if(rate && m_stream->sample_rate() != rate) {
		m_stream->update();
		m_stream->set_sample_rate(rate);
	}

	attotime const period = attotime::from_hz(bitclk) * slot_bits(cr);
	if(m_slot_timer->period() != period)
		m_slot_timer->adjust(period, 0, period);
}

void dsp5636x_esai_device::update_irqs()
{
	bool const tx_exc = (m_tcr & CR_EIE) && (m_saisr & SR_TUE) && (m_saisr & SR_TDE);
	m_intc->set_request(V_TX_EXC, tx_exc);
	m_intc->set_request(V_TX, !tx_exc && (m_tcr & CR_IE) && (m_saisr & SR_TDE));
	m_intc->set_request(V_TX_EVEN, (m_tcr & CR_EDIE) && (m_saisr & SR_TEDE));

	bool const rx_exc = (m_rcr & CR_EIE) && (m_saisr & SR_ROE) && (m_saisr & SR_RDF);
	m_intc->set_request(V_RX_EXC, rx_exc);
	m_intc->set_request(V_RX, !rx_exc && (m_rcr & CR_IE) && (m_saisr & SR_RDF));
	m_intc->set_request(V_RX_EVEN, (m_rcr & CR_EDIE) && (m_saisr & SR_REDF));
}

// The frame sync starts a new frame: the words of the last one go to the sound output
void dsp5636x_esai_device::end_frame()
{
	m_stream->update();
	std::copy(std::begin(m_frame), std::end(m_frame), std::begin(m_output));
	std::fill(std::begin(m_frame), std::end(m_frame), 0);
}

void dsp5636x_esai_device::sound_stream_update(sound_stream &stream)
{
	for(int i = 0; i != OUTPUTS; i++)
		stream.fill(i, util::sext(m_output[i], 24) / 8'388'608.0);
}

TIMER_CALLBACK_MEMBER(dsp5636x_esai_device::slot_tick)
{
	u32 const n = slots_per_frame();
	// the previous tick was the frame's last slot
	bool const ended = m_slot == n;
	if(m_slot >= n)
		m_slot = 0;
	bool const first = m_slot == 0;
	bool const last = m_slot == n - 1;
	bool const even = !(m_slot & 1);

	if(first)
		end_frame();

	u8 const te = m_tcr & 0x3f;
	if(te && !(m_tcr & CR_PR)) {
		// network mode transfers in every slot the mask enables, normal mode once per frame
		bool const network = (m_tcr & CR_MOD) == 0x100;
		bool const active = network ? BIT((m_tsmb << 16) | m_tsma, m_slot) : first;
		if(active) {
			if(!m_tsr_written) {
				// underrun: the previous words go out again (8.3.6.11)
				if((m_tx_written & te) != te)
					m_saisr |= SR_TUE;
				if(m_slot < 2) {
					for(int i = 0; i != 6; i++) {
						if(BIT(te, i))
							m_frame[2*i + m_slot] = m_tx[i];
					}
				}
			}
			m_tx_written = 0;
			m_tsr_written = false;
			m_saisr = (m_saisr & ~(SR_TEDE | SR_TODE)) | SR_TDE | (even ? SR_TEDE : SR_TODE);
		}
		m_saisr = (m_saisr & ~SR_TFS) | (first ? SR_TFS : 0);
		if(last && network && (m_tcr & CR_LIE))
			m_intc->set_request(V_TX_LAST, true);
	}

	u8 const re = m_rcr & 0x0f;
	if(re && !(m_rcr & CR_PR)) {
		bool const network = (m_rcr & CR_MOD) == 0x100;
		bool const active = network ? BIT((m_rsmb << 16) | m_rsma, m_slot) : first;
		if(active) {
			if(m_saisr & SR_RDF)
				m_saisr |= SR_ROE;
			for(int i = 0; i != 4; i++) {
				if(BIT(re, i))
					m_rx[i] = m_rx_cb(i * 32 + m_slot) & 0xffffff;
			}
			m_rx_read = 0;
			m_saisr = (m_saisr & ~(SR_REDF | SR_RODF)) | SR_RDF | (even ? SR_REDF : SR_RODF);
		}
		m_saisr = (m_saisr & ~SR_RFS) | (first ? SR_RFS : 0);
		// after the last slot ends (8.3.4.16)
		if(ended && network && (m_rcr & CR_LIE))
			m_intc->set_request(V_RX_LAST, true);
	}

	update_irqs();
	m_slot++;
}

// The last slot interrupts are requested once per frame and clear when serviced
void dsp5636x_esai_device::interrupt_taken(u8 vector)
{
	if(vector == V_TX_LAST || vector == V_RX_LAST)
		m_intc->set_request(vector, false);
}

u32 dsp5636x_esai_device::saisr_r()
{
	if(!machine().side_effects_disabled()) {
		if(m_saisr & SR_TUE)
			m_tue_seen = true;
		if(m_saisr & SR_ROE)
			m_roe_seen = true;
	}
	return m_saisr;
}

void dsp5636x_esai_device::saicr_w(u32 data)
{
	m_saicr = data & 0x1c7;
	reschedule();
}

void dsp5636x_esai_device::tcr_w(u32 data)
{
	m_tcr = data & 0xfbffff;
	if((m_tcr & CR_PR) || !(m_tcr & 0x3f)) {
		// the transmit lines are tri-stated
		m_stream->update();
		std::fill(std::begin(m_frame), std::end(m_frame), 0);
		std::fill(std::begin(m_output), std::end(m_output), 0);
	}
	if(m_tcr & CR_PR) {
		m_saisr &= ~(SR_TFS | SR_TUE | SR_TDE | SR_TEDE | SR_TODE);
		m_tx_written = 0;
		m_tue_seen = false;
	}
	if(!(m_tcr & CR_LIE))
		m_intc->set_request(V_TX_LAST, false);
	reschedule();
	update_irqs();
}

void dsp5636x_esai_device::tccr_w(u32 data)
{
	m_tccr = data & 0xffffff;
	reschedule();
}

void dsp5636x_esai_device::rcr_w(u32 data)
{
	m_rcr = data & 0xf9ffcf;
	if(m_rcr & CR_PR) {
		m_saisr &= ~(SR_RFS | SR_ROE | SR_RDF | SR_REDF | SR_RODF);
		m_rx_read = 0;
		m_roe_seen = false;
	}
	if(!(m_rcr & CR_LIE))
		m_intc->set_request(V_RX_LAST, false);
	reschedule();
	update_irqs();
}

void dsp5636x_esai_device::rccr_w(u32 data)
{
	m_rccr = data & 0xffffff;
	reschedule();
}

template <int N>
void dsp5636x_esai_device::tx_w(u32 data)
{
	m_tx[N] = data & 0xffffff;
	m_tx_written |= 1 << N;
	u8 const te = m_tcr & 0x3f;
	if((m_tx_written & te) == te) {
		m_saisr &= ~(SR_TDE | SR_TEDE | SR_TODE);
		if(m_tue_seen) {
			m_saisr &= ~SR_TUE;
			m_tue_seen = false;
		}
	}
	update_irqs();
}

void dsp5636x_esai_device::tsr_w(u32 data)
{
	// the next slot is tri-stated instead of transmitted
	m_tsr_written = true;
	m_saisr &= ~(SR_TDE | SR_TEDE | SR_TODE);
	if(m_tue_seen) {
		m_saisr &= ~SR_TUE;
		m_tue_seen = false;
	}
	update_irqs();
}

template <int N>
u32 dsp5636x_esai_device::rx_r()
{
	if(!machine().side_effects_disabled()) {
		m_rx_read |= 1 << N;
		u8 const re = m_rcr & 0x0f;
		if((m_rx_read & re) == re) {
			m_saisr &= ~(SR_RDF | SR_REDF | SR_RODF);
			// ROE clears on reading SAISR with it set, then the receive data
			if(m_roe_seen) {
				m_saisr &= ~SR_ROE;
				m_roe_seen = false;
			}
			update_irqs();
		}
	}
	return m_rx[N];
}

u32 dsp5636x_esai_device::saicr_r() { return m_saicr; }
u32 dsp5636x_esai_device::tcr_r() { return m_tcr; }
u32 dsp5636x_esai_device::tccr_r() { return m_tccr; }
u32 dsp5636x_esai_device::rcr_r() { return m_rcr; }
u32 dsp5636x_esai_device::rccr_r() { return m_rccr; }
u32 dsp5636x_esai_device::tsma_r() { return m_tsma; }
void dsp5636x_esai_device::tsma_w(u32 data) { m_tsma = data & 0xffff; }
u32 dsp5636x_esai_device::tsmb_r() { return m_tsmb; }
void dsp5636x_esai_device::tsmb_w(u32 data) { m_tsmb = data & 0xffff; }
u32 dsp5636x_esai_device::rsma_r() { return m_rsma; }
void dsp5636x_esai_device::rsma_w(u32 data) { m_rsma = data & 0xffff; }
u32 dsp5636x_esai_device::rsmb_r() { return m_rsmb; }
void dsp5636x_esai_device::rsmb_w(u32 data) { m_rsmb = data & 0xffff; }
u32 dsp5636x_esai_device::pcrc_r() { return m_pcrc; }
void dsp5636x_esai_device::pcrc_w(u32 data) { m_pcrc = data & 0xfff; }
u32 dsp5636x_esai_device::prrc_r() { return m_prrc; }
void dsp5636x_esai_device::prrc_w(u32 data) { m_prrc = data & 0xfff; }
u32 dsp5636x_esai_device::pdrc_r() { return m_pdrc; }
void dsp5636x_esai_device::pdrc_w(u32 data) { m_pdrc = data & 0xfff; }
