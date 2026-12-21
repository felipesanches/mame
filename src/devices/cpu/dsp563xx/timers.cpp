// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP 563xx triple timer module
//
// The counters of the timer modes (0-2), PWM (7) and watchdog modes (9, 10)
// clocked from CLK/2 or the internal prescaler (DSP56362 user manual,
// chapter 9).  Setting TE clears the counter and its first clock loads TLR.
// It counts up, sets TCF when it reaches TCPR (where TRM makes the next clock
// load TLR in the timer and watchdog modes) and sets TOF when it wraps past
// $ffffff (where TRM loads TLR in PWM mode).  All three timers accept the
// same modes here; on the DSP56362 only timer 0 has a pin, and timers 1 and 2
// accept only mode 0 (DSP56362 UM 9.1, table 9-3).  In PWM mode the TIO pin
// takes the value of INV when the timer is enabled and toggles at each
// compare match and each overflow.  A timer whose events nothing observes (no
// interrupt enabled, TIO unused) is only brought up to date when accessed.
//
// TODO:
// - the other TIO pin uses: GPIO, pulse and toggle output, event counter, the
//   measurement and capture modes, and an external prescaler source
// - the prescaler count register (TPCR) reads as 0

#include "emu.h"
#include "timers.h"

#include "intc.h"

#include <algorithm>

DEFINE_DEVICE_TYPE(DSP563XX_TIMERS, dsp563xx_timers_device, "dsp563xx_timers", "DSP563xx triple timer")

dsp563xx_timers_device::dsp563xx_timers_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock) :
	device_t(mconfig, DSP563XX_TIMERS, tag, owner, clock),
	m_intc(*this, finder_base::DUMMY_TAG),
	m_tio_cb(*this),
	m_vector(0x24)
{
}

void dsp563xx_timers_device::device_start()
{
	for(int i = 0; i != 3; i++)
		m_event[i] = timer_alloc(FUNC(dsp563xx_timers_device::event), this);
	std::fill(m_tio.begin(), m_tio.end(), true);

	save_item(NAME(m_tcsr));
	save_item(NAME(m_tlr));
	save_item(NAME(m_tcpr));
	save_item(NAME(m_count));
	save_item(NAME(m_base));
	save_item(NAME(m_preload));
	save_item(NAME(m_tio));
	save_item(NAME(m_tplr));
}

void dsp563xx_timers_device::device_reset()
{
	m_tplr = 0;
	for(int i = 0; i != 3; i++) {
		m_tcsr[i] = m_tlr[i] = m_tcpr[i] = m_count[i] = 0;
		m_preload[i] = false;
		m_base[i] = machine().time();
		m_event[i]->adjust(attotime::never);
		update_irq(i);
		set_tio(i, true); // a GPIO input after reset, which nothing drives: high, as port D and the HI08 pins
	}
}

void dsp563xx_timers_device::map(address_map &map)
{
	map(0x0*4, 0x0*4+3).r(FUNC(dsp563xx_timers_device::tpcr_r));
	map(0x1*4, 0x1*4+3).rw(FUNC(dsp563xx_timers_device::tplr_r), FUNC(dsp563xx_timers_device::tplr_w));
	map(0x2*4, 0x2*4+3).r(FUNC(dsp563xx_timers_device::tcr_r<2>));
	map(0x3*4, 0x3*4+3).rw(FUNC(dsp563xx_timers_device::tcpr_r<2>), FUNC(dsp563xx_timers_device::tcpr_w<2>));
	map(0x4*4, 0x4*4+3).rw(FUNC(dsp563xx_timers_device::tlr_r<2>), FUNC(dsp563xx_timers_device::tlr_w<2>));
	map(0x5*4, 0x5*4+3).rw(FUNC(dsp563xx_timers_device::tcsr_r<2>), FUNC(dsp563xx_timers_device::tcsr_w<2>));
	map(0x6*4, 0x6*4+3).r(FUNC(dsp563xx_timers_device::tcr_r<1>));
	map(0x7*4, 0x7*4+3).rw(FUNC(dsp563xx_timers_device::tcpr_r<1>), FUNC(dsp563xx_timers_device::tcpr_w<1>));
	map(0x8*4, 0x8*4+3).rw(FUNC(dsp563xx_timers_device::tlr_r<1>), FUNC(dsp563xx_timers_device::tlr_w<1>));
	map(0x9*4, 0x9*4+3).rw(FUNC(dsp563xx_timers_device::tcsr_r<1>), FUNC(dsp563xx_timers_device::tcsr_w<1>));
	map(0xa*4, 0xa*4+3).r(FUNC(dsp563xx_timers_device::tcr_r<0>));
	map(0xb*4, 0xb*4+3).rw(FUNC(dsp563xx_timers_device::tcpr_r<0>), FUNC(dsp563xx_timers_device::tcpr_w<0>));
	map(0xc*4, 0xc*4+3).rw(FUNC(dsp563xx_timers_device::tlr_r<0>), FUNC(dsp563xx_timers_device::tlr_w<0>));
	map(0xd*4, 0xd*4+3).rw(FUNC(dsp563xx_timers_device::tcsr_r<0>), FUNC(dsp563xx_timers_device::tcsr_w<0>));
}

attotime dsp563xx_timers_device::tick_period(int i) const
{
	// CLK/2, or the prescaler dividing CLK/2 by PL+1 (external prescaler sources not supported)
	u32 const div = (m_tcsr[i] & TCSR_PCE) ? (m_tplr & 0x1fffff) + 1 : 1;
	return attotime::from_hz(clock()) * (2 * div);
}

bool dsp563xx_timers_device::running(int i) const
{
	if(!(m_tcsr[i] & TCSR_TE))
		return false;
	u32 const m = mode(i);
	return m <= 2 || m == 7 || m == 9 || m == 10;
}

bool dsp563xx_timers_device::observed(int i) const
{
	return (m_tcsr[i] & (TCSR_TOIE | TCSR_TCIE)) || (mode(i) == 7 && !m_tio_cb[i].isunset());
}

// Run the timer for a number of ticks, through every TLR load, compare match and wrap
void dsp563xx_timers_device::advance(int i, u64 ticks, bool callbacks)
{
	bool period_start = false, start_tio = false;
	u64 start_ticks = 0;
	while(ticks) {
		u32 const step = next_event(i);
		if(ticks < step) {
			m_count[i] = (m_count[i] + ticks) & 0xffffff;
			return;
		}
		m_count[i] = (m_count[i] + step) & 0xffffff;
		ticks -= step;
		bool const wrap = !m_count[i] && !m_preload[i];
		count_event(i, callbacks);
		// a reloading PWM with both flags set repeats itself from each wrap: skip whole periods
		if(wrap && mode(i) == 7 && (m_tcsr[i] & TCSR_TRM) && (m_tcsr[i] & TCSR_TOF) && (m_tcsr[i] & TCSR_TCF)) {
			if(period_start) {
				u64 const period = start_ticks - ticks;
				if(BIT(ticks / period, 0) && m_tio[i] != start_tio)
					set_tio(i, start_tio, callbacks);
				ticks %= period;
			}
			period_start = !period_start;
			start_ticks = ticks;
			start_tio = m_tio[i];
		}
	}
}

// Bring the counter up to the current time
void dsp563xx_timers_device::sync(int i, bool callbacks)
{
	attotime const now = machine().time();
	if(running(i) && now > m_base[i]) {
		attotime const period = tick_period(i);
		attotime const elapsed = now - m_base[i];
		// an unobserved timer may go unsynced for longer than 2^32 ticks
		u64 const ticks = elapsed.seconds() < 8
				? u64(elapsed.as_attoseconds() / period.as_attoseconds())
				: u64(elapsed.as_double() / period.as_double());
		advance(i, ticks, callbacks);
		for(u64 left = ticks; left; ) {
			u32 const n = u32(std::min<u64>(left, 0xffffffff));
			m_base[i] += period * n;
			left -= n;
		}
	} else if(!running(i)) {
		m_base[i] = now;
	}
}

// Ticks to the next TLR load, compare match or wrap past $ffffff
u32 dsp563xx_timers_device::next_event(int i) const
{
	if(m_preload[i])
		return 1;
	u32 const to_cmp = (m_tcpr[i] - m_count[i]) & 0xffffff;
	u32 const to_ovf = 0x1000000 - m_count[i];
	return std::min(to_cmp ? to_cmp : 0x1000000, to_ovf);
}

void dsp563xx_timers_device::schedule(int i)
{
	if(!running(i) || !observed(i)) {
		m_event[i]->adjust(attotime::never);
		return;
	}
	m_event[i]->adjust(m_base[i] + tick_period(i) * next_event(i) - machine().time(), i);
}

TIMER_CALLBACK_MEMBER(dsp563xx_timers_device::event)
{
	sync(param);
	update_irq(param);
	schedule(param);
}

void dsp563xx_timers_device::count_event(int i, bool callbacks)
{
	bool const pwm = mode(i) == 7;
	if(m_preload[i]) {
		m_preload[i] = false;
		m_count[i] = m_tlr[i];
	} else if(m_count[i] == 0) {
		m_tcsr[i] |= TCSR_TOF;
		if(pwm) {
			set_tio(i, !m_tio[i], callbacks);
			// PWM reloads on overflow
			if(m_tcsr[i] & TCSR_TRM)
				m_count[i] = m_tlr[i];
		}
	}
	if(m_count[i] == m_tcpr[i]) {
		m_tcsr[i] |= TCSR_TCF;
		if(pwm)
			set_tio(i, !m_tio[i], callbacks);
		// the timer and watchdog modes reload on compare: the next clock loads TLR
		else if(m_tcsr[i] & TCSR_TRM)
			m_preload[i] = true;
	}
}

void dsp563xx_timers_device::update_irq(int i)
{
	u32 const tcsr = m_tcsr[i];
	m_intc->set_request(m_vector + 4*i, (tcsr & TCSR_TCIE) && (tcsr & TCSR_TCF));
	m_intc->set_request(m_vector + 2 + 4*i, (tcsr & TCSR_TOIE) && (tcsr & TCSR_TOF));
}

void dsp563xx_timers_device::set_tio(int i, bool state, bool callbacks)
{
	if(m_tio[i] != state) {
		m_tio[i] = state;
		if(callbacks)
			m_tio_cb[i](state ? 1 : 0);
	}
}

// What a program read of TCSR or TCR would see, for the debugger: the timer and TIO are left alone
u32 dsp563xx_timers_device::peek(int i, bool count)
{
	u32 const tcsr = m_tcsr[i], cnt = m_count[i];
	attotime const base = m_base[i];
	bool const preload = m_preload[i], tio = m_tio[i];
	sync(i, false);
	u32 const result = count ? m_count[i] : m_tcsr[i];
	m_tcsr[i] = tcsr;
	m_count[i] = cnt;
	m_base[i] = base;
	m_preload[i] = preload;
	m_tio[i] = tio;
	return result;
}

// TCF and TOF clear when their interrupt is serviced
void dsp563xx_timers_device::interrupt_taken(u8 vector)
{
	int const i = (vector - m_vector) >> 2;
	if(vector < m_vector || i > 2)
		return;
	m_tcsr[i] &= (vector & 2) ? ~TCSR_TOF : ~TCSR_TCF;
	update_irq(i);
}

u32 dsp563xx_timers_device::tpcr_r()
{
	return 0;
}

u32 dsp563xx_timers_device::tplr_r()
{
	return m_tplr;
}

void dsp563xx_timers_device::tplr_w(u32 data)
{
	for(int i = 0; i != 3; i++)
		sync(i);
	m_tplr = data & 0x7fffff;
	for(int i = 0; i != 3; i++)
		schedule(i);
}

template <int I>
u32 dsp563xx_timers_device::tcsr_r()
{
	if(machine().side_effects_disabled())
		return peek(I, false);
	sync(I);
	return m_tcsr[I];
}

template <int I>
void dsp563xx_timers_device::tcsr_w(u32 data)
{
	sync(I);
	bool const was_on = m_tcsr[I] & TCSR_TE;
	// TOF and TCF are cleared by writing ones
	u32 const flags = (m_tcsr[I] & (TCSR_TOF | TCSR_TCF)) & ~data;
	m_tcsr[I] = (data & 0x00abf7) | flags;
	if(!(m_tcsr[I] & TCSR_TE)) {
		m_tcsr[I] &= ~(TCSR_TOF | TCSR_TCF);
		m_preload[I] = false;
	} else if(!was_on) {
		// setting TE clears the counter, and the first clock loads TLR
		m_count[I] = 0;
		m_preload[I] = true;
		m_base[I] = machine().time();
		if(mode(I) == 7)
			set_tio(I, m_tcsr[I] & TCSR_INV);
	}
	update_irq(I);
	schedule(I);
}

template <int I>
u32 dsp563xx_timers_device::tlr_r()
{
	return m_tlr[I];
}

template <int I>
void dsp563xx_timers_device::tlr_w(u32 data)
{
	sync(I);
	m_tlr[I] = data & 0xffffff;
	// a watchdog reloads on each TLR write, unless a load is pending anyway
	if(running(I) && (mode(I) == 9 || mode(I) == 10) && !m_preload[I])
		m_count[I] = m_tlr[I];
	schedule(I);
}

template <int I>
u32 dsp563xx_timers_device::tcpr_r()
{
	return m_tcpr[I];
}

template <int I>
void dsp563xx_timers_device::tcpr_w(u32 data)
{
	sync(I);
	m_tcpr[I] = data & 0xffffff;
	schedule(I);
}

// a debugger read sees the count a program read would, and leaves the timer alone
template <int I>
u32 dsp563xx_timers_device::tcr_r()
{
	if(machine().side_effects_disabled())
		return peek(I, true);
	sync(I);
	return m_count[I];
}
