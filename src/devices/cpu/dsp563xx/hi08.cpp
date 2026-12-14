// license:BSD-3-Clause
// copyright-holders:Olivier Galibert

// DSP 563xx HI08 host interface

#include "emu.h"
#include "hi08.h"

#include "intc.h"

#define LOG_HOST (1U << 1) // host-side register and data accesses
#define LOG_DSP  (1U << 2) // DSP-side register and data accesses

#define VERBOSE (0)
#include "logmacro.h"

DEFINE_DEVICE_TYPE(HI08, hi08_device, "hi08", "DSP563xx HI08 host interface")

hi08_device::hi08_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock) :
	device_t(mconfig, HI08, tag, owner, clock),
	m_intc(*this, finder_base::DUMMY_TAG),
	m_hreq(1),
	m_hrrq(1),
	m_hreq_cb(*this),
	m_hrrq_cb(*this)
{
}

void hi08_device::device_start()
{
	save_item(NAME(m_hcr));
	save_item(NAME(m_hpcr));
	save_item(NAME(m_hbar));
	save_item(NAME(m_hrx));
	save_item(NAME(m_htx));
	save_item(NAME(m_tx));
	save_item(NAME(m_icr));
	save_item(NAME(m_cvr));
	save_item(NAME(m_isr));
	save_item(NAME(m_ivr));
	save_item(NAME(m_hreq));
	save_item(NAME(m_hrrq));
}

void hi08_device::device_reset()
{
	m_hcr = 0;
	m_hpcr = 0;
	m_hbar = 0x80;
	m_hrx = 0;
	m_htx = 0;
	m_tx = 0;
	m_icr = 0;
	m_cvr = 0x32;
	m_isr = ISR_TRDY | ISR_TXDE;
	m_ivr = 15;
	update_hreq();
}

void hi08_device::update_hreq()
{
	// ICR TREQ/RREQ enable requests for TXDE/RXDF; HDRQ splits them over two pins
	bool const txreq = (m_icr & ICR_TREQ) && (m_isr & ISR_TXDE);
	bool const rxreq = (m_icr & ICR_RREQ) && (m_isr & ISR_RXDF);
	bool const dual = m_icr & ICR_HDRQ;
	bool const req = dual ? txreq : (txreq || rxreq);
	bool const rreq = dual && rxreq;

	if(txreq || rxreq)
		m_isr |= ISR_HREQ;
	else
		m_isr &= ~ISR_HREQ;

	// the pins only drive when HEN and HREN are set; otherwise they are GPIO, here left pulled high
	bool const enabled = (m_hpcr & (HPCR_HEN | HPCR_HREN)) == (HPCR_HEN | HPCR_HREN);
	bool const high = m_hpcr & HPCR_HRP;
	int const hreq = enabled ? (req == high) : 1;
	int const hrrq = (enabled && dual) ? (rreq == high) : 1;

	if(hreq != m_hreq) {
		m_hreq = hreq;
		m_hreq_cb(hreq);
	}
	if(hrrq != m_hrrq) {
		m_hrrq = hrrq;
		m_hrrq_cb(hrrq);
	}

	update_irqs();
}

// DSP-side requests (6.5.3.1-6.5.3.3): HRDF while HRIE, HTDE while HTIE, HCP while HCIE at the CVR vector
void hi08_device::update_irqs()
{
	m_intc->set_request(V_RX, (m_hcr & HCR_HRIE) && !(m_isr & ISR_TXDE));
	m_intc->set_request(V_TX, (m_hcr & HCR_HTIE) && !(m_isr & ISR_RXDF));
	m_intc->set_host_command((m_cvr & 0x7f) << 1, (m_hcr & HCR_HCIE) && (m_cvr & CVR_HC));
}

// HC is cleared when the DSP takes the host command interrupt (6.6.2.2)
void hi08_device::interrupt_taken(u8 vector)
{
	if((m_cvr & CVR_HC) && (m_hcr & HCR_HCIE) && vector == (m_cvr & 0x7f) << 1) {
		m_cvr &= ~CVR_HC;
		update_irqs();
	}
}

TIMER_CALLBACK_MEMBER(hi08_device::icr_cvr_w)
{
	u8 const data = param;
	if(param & 0x100) {
		m_cvr = data;
		LOGMASKED(LOG_HOST, "host write cvr %02x\n", m_cvr);
		update_irqs();
	} else {
		m_icr = data & 0xbf;
		LOGMASKED(LOG_HOST, "host write icr %02x\n", m_icr);
		update_hreq();
	}
}

TIMER_CALLBACK_MEMBER(hi08_device::host_tx)
{
	m_hrx = param;
	LOGMASKED(LOG_HOST, "received %06x\n", m_hrx);
	// TRDY = TXDE & !HRDF: the word is in HRX, so both are now false
	m_isr &= ~(ISR_TXDE | ISR_TRDY);
	update_hreq();
	// the host polls TXDE next: run in step for a while, so that the DSP has read the word by then
	machine().scheduler().perfect_quantum(attotime::from_usec(20));
}

TIMER_CALLBACK_MEMBER(hi08_device::host_rx)
{
	m_isr &= ~ISR_RXDF;
	update_hreq();
	// the host polls RXDF next: run in step for a while, so that the DSP has sent the next word by then
	machine().scheduler().perfect_quantum(attotime::from_usec(20));
}

void hi08_device::write(offs_t offset, u8 data)
{
	switch(offset) {
	case 0:
	case 1:
	machine().scheduler().synchronize(timer_expired_delegate(FUNC(hi08_device::icr_cvr_w), this), (offset << 8) | data);
	break;
	case 2:
	logerror("host rejected write isr %02x (%s)\n", data, machine().describe_context());
	break;
	case 3:
	m_ivr = data;
	LOGMASKED(LOG_HOST, "host write ivr %02x (%s)\n", m_ivr, machine().describe_context());
	break;
	case 4:
	logerror("host rejected write unused %02x (%s)\n", data, machine().describe_context());
	break;
	case 5:
	if(m_icr & ICR_HLEND)
		m_tx = (m_tx & 0xffff00) | data;
	else
		m_tx = (m_tx & 0x00ffff) | (data << 16);
	break;
	case 6:
	m_tx = (m_tx & 0xff00ff) | (data << 8);
	break;
	case 7:
	if(m_icr & ICR_HLEND)
		m_tx = (m_tx & 0x00ffff) | (data << 16);
	else
		m_tx = (m_tx & 0xffff00) | data;
	machine().scheduler().synchronize(timer_expired_delegate(FUNC(hi08_device::host_tx), this), m_tx);
	break;
	}
}

u8 hi08_device::read(offs_t offset)
{
	switch(offset) {
	case 0:
	return m_icr;
	case 1:
	return m_cvr;
	case 2:
	return m_isr;
	case 3:
	return m_ivr;
	case 4:
	return 0x00;
	case 5:
	return m_htx >> (m_icr & ICR_HLEND ? 0 : 16);
	case 6:
	return m_htx >> 8;
	case 7:
	{
		// Reading the trigger byte (offset 7) consumes the word the DSP
		// queued via HTX: clear RXDF so the DSP sees HTDE asserted again.
		u8 const result = m_htx >> (m_icr & ICR_HLEND ? 16 : 0);
		if (!machine().side_effects_disabled())
			machine().scheduler().synchronize(timer_expired_delegate(FUNC(hi08_device::host_rx), this));
		return result;
	}
	}
	return 0;
}

void hi08_device::map(address_map &map)
{
	map(0*4, 0*4+3).rw(FUNC(hi08_device::hcr_r), FUNC(hi08_device::hcr_w));
	map(1*4, 1*4+3).r(FUNC(hi08_device::hsr_r));
	map(2*4, 2*4+3).rw(FUNC(hi08_device::hpcr_r), FUNC(hi08_device::hpcr_w));
	map(3*4, 3*4+3).rw(FUNC(hi08_device::hbar_r), FUNC(hi08_device::hbar_w));
	map(4*4, 4*4+3).r(FUNC(hi08_device::hrx_r));
	map(5*4, 5*4+3).w(FUNC(hi08_device::htx_w));
}

void hi08_device::hcr_w(u32 data)
{
	m_hcr = data & 0x1f;
	LOGMASKED(LOG_DSP, "hcr_w %02x (%s)\n", m_hcr, machine().describe_context());
	update_irqs();
}

u32 hi08_device::hcr_r()
{
	return m_hcr;
}

u32 hi08_device::hsr_r()
{
	u16 hsr = 0;
	if(!(m_isr & ISR_TXDE))
	hsr |= HSR_HRDF;
	if(!(m_isr & ISR_RXDF))
	hsr |= HSR_HTDE;
	if(m_cvr & CVR_HC)
	hsr |= HSR_HCP;
	hsr |= m_icr & (ICR_HF1 | ICR_HF0);
	return hsr;
}

void hi08_device::hpcr_w(u32 data)
{
	m_hpcr = data & 0xff7f;
	LOGMASKED(LOG_DSP, "hpcr_w %04x (%s)\n", m_hpcr, machine().describe_context());
	update_hreq();
}

u32 hi08_device::hpcr_r()
{
	return m_hpcr;
}

void hi08_device::hbar_w(u32 data)
{
	m_hbar = data;
	LOGMASKED(LOG_DSP, "hbar_w %02x (%s)\n", m_hbar, machine().describe_context());
}

u32 hi08_device::hbar_r()
{
	return m_hbar;
}

u32 hi08_device::hrx_r()
{
	if(!machine().side_effects_disabled()) {
		LOGMASKED(LOG_DSP, "hrx_r %06x (%s)\n", m_hrx, machine().describe_context());
		m_isr |= ISR_TXDE | ISR_TRDY;
		update_hreq();
		machine().scheduler().synchronize();
	}
	return m_hrx;
}

void hi08_device::htx_w(u32 data)
{
	LOGMASKED(LOG_DSP, "htx_w %06x (%s)\n", data, machine().describe_context());
	m_htx = data & 0xffffff;
	// The DSP has loaded HTX with a word for the host; expose it on the
	// host-side RX bus and assert HRDF/clear HTDE via ISR_RXDF.
	m_isr |= ISR_RXDF;
	update_hreq();
	machine().scheduler().synchronize();
}
