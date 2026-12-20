// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP 563xx triple timer module
//
// The counters of the timer modes (0-2), PWM (7) and watchdog modes (9, 10)
// clocked from CLK/2 or the internal prescaler (DSP56362 user manual,
// chapter 9).  The counter preloads TLR on the first clock after TE is set,
// counts up, sets TCF when it reaches TCPR (and reloads TLR there in the
// timer modes when TRM is set) and sets TOF when it wraps past $ffffff
// (reloading TLR there in PWM mode when TRM is set).  All three timers accept
// the same modes here; on the DSP56362 only timer 0 has a pin, and timers 1
// and 2 accept only mode 0 (DSP56362 UM 9.1, table 9-3).  In PWM mode the TIO
// pin takes the value of INV when the timer is enabled and toggles at each
// compare match and each overflow.
// A timer whose events nothing observes (no interrupt enabled, TIO unused)
// is only brought up to date when it is accessed.
//
// TODO:
// - the other TIO pin uses: GPIO, pulse and toggle output, event counter, the
//   measurement and capture modes, and an external prescaler source
// - the prescaler count register (TPCR) reads as 0

#include "emu.h"
#include "timers.h"

#include "dsp563xx.h"

#include <algorithm>

DEFINE_DEVICE_TYPE(DSP563XX_TIMERS, dsp563xx_timers_device, "dsp563xx_timers", "DSP563xx triple timer")

dsp563xx_timers_device::dsp563xx_timers_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock) :
	device_t(mconfig, DSP563XX_TIMERS, tag, owner, clock),
	m_cpu(*this, DEVICE_SELF_OWNER),
	m_tio_cb(*this),
	m_duty_cb(*this),
	m_vector(0x54)
{
}

void dsp563xx_timers_device::device_start()
{
	for(int i = 0; i != 3; i++) {
		m_t[i].event = timer_alloc(FUNC(dsp563xx_timers_device::event), this);
		m_t[i].tio = false;
		m_t[i].duty = ~0U;
		save_item(NAME(m_t[i].tcsr), i);
		save_item(NAME(m_t[i].tlr), i);
		save_item(NAME(m_t[i].tcpr), i);
		save_item(NAME(m_t[i].count), i);
		save_item(NAME(m_t[i].preload), i);
		save_item(NAME(m_t[i].base), i);
		save_item(NAME(m_t[i].tio), i);
		save_item(NAME(m_t[i].duty), i);
	}
	save_item(NAME(m_tplr));
}

void dsp563xx_timers_device::device_reset()
{
	m_tplr = 0;
	for(int i = 0; i != 3; i++) {
		m_t[i].tcsr = m_t[i].tlr = m_t[i].tcpr = m_t[i].count = 0;
		m_t[i].preload = false;
		m_t[i].base = machine().time();
		m_t[i].event->adjust(attotime::never);
		update_irq(i);
		set_tio(i, false);
		m_t[i].duty = ~0U;
		update_duty(i);
	}
}

void dsp563xx_timers_device::map(address_map &map)
{
	map(0x0*4, 0x0*4+3).lr32(NAME([] () -> u32 { return 0; }));
	map(0x1*4, 0x1*4+3).lr32(NAME([this] () -> u32 { return m_tplr; })).w(FUNC(dsp563xx_timers_device::tplr_w));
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
	u32 const div = (m_t[i].tcsr & TCSR_PCE) ? (m_tplr & 0x1fffff) + 1 : 1;
	return attotime::from_hz(m_cpu->clock()) * (2 * div);
}

bool dsp563xx_timers_device::running(int i) const
{
	if(!(m_t[i].tcsr & TCSR_TE))
		return false;
	u32 const m = mode(i);
	return m <= 2 || m == 7 || m == 9 || m == 10;
}

bool dsp563xx_timers_device::observed(int i) const
{
	return (m_t[i].tcsr & (TCSR_TOIE | TCSR_TCIE)) || (mode(i) == 7 && !m_tio_cb[i].isunset());
}

// ticks to the next TLR load, compare match or wrap past $ffffff
u32 dsp563xx_timers_device::next_event(timer const &t)
{
	if(t.preload)
		return 1;
	u32 const to_cmp = ((t.tcpr - t.count) & 0xffffff) ? ((t.tcpr - t.count) & 0xffffff) : 0x1000000;
	u32 const to_ovf = 0x1000000 - t.count;
	return std::min(to_cmp, to_ovf);
}

void dsp563xx_timers_device::advance(int i, timer &t, u64 ticks, bool callbacks)
{
	bool period_start = false, start_tio = false, reloaded = false;
	u64 start_ticks = 0, reload_ticks = 0;
	u32 reload_tcsr = 0;
	while(ticks) {
		u32 const step = next_event(t);
		if(ticks < step) {
			t.count = (t.count + ticks) & 0xffffff;
			return;
		}
		bool const load = t.preload;
		t.count = (t.count + step) & 0xffffff;
		ticks -= step;
		bool const wrap = !load && !t.count;
		if(count_event(t) && callbacks)
			m_tio_cb[i](t.tio ? 1 : 0);
		// a reloading PWM with both flags set repeats itself from each wrap: skip whole periods
		if(wrap && timer_mode(t) == 7 && (t.tcsr & TCSR_TRM) && (t.tcsr & TCSR_TOF) && (t.tcsr & TCSR_TCF)) {
			if(period_start) {
				u64 const period = start_ticks - ticks;
				if(BIT(ticks / period, 0) && t.tio != start_tio)
					t.tio = !t.tio;
				ticks %= period;
			}
			period_start = !period_start;
			start_ticks = ticks;
			start_tio = t.tio;
		}
		// so does a reloading timer or watchdog from each TLR load once its flags stop changing
		if(load && timer_mode(t) != 7 && (t.tcsr & TCSR_TRM)) {
			if(reloaded && t.tcsr == reload_tcsr)
				ticks %= reload_ticks - ticks;
			reloaded = true;
			reload_ticks = ticks;
			reload_tcsr = t.tcsr;
		}
	}
}

// bring the counter up to the current time
void dsp563xx_timers_device::sync(int i, timer &t, bool callbacks)
{
	attotime const now = machine().time();
	if(!running(i)) {
		t.base = now;
		return;
	}
	if(now <= t.base)
		return;
	attotime const period = tick_period(i);
	attotime const elapsed = now - t.base;
	u64 const ticks = elapsed.seconds() < 8
			? u64(elapsed.as_attoseconds() / period.as_attoseconds())
			: u64(elapsed.as_double() / period.as_double());
	advance(i, t, ticks, callbacks);
	for(u64 left = ticks; left; ) {
		u32 const n = u32(std::min<u64>(left, 0xffffffff));
		t.base += period * n;
		left -= n;
	}
}

void dsp563xx_timers_device::schedule(int i)
{
	timer &t = m_t[i];
	if(!running(i) || !observed(i))
		t.event->adjust(attotime::never);
	else
		t.event->adjust(t.base + tick_period(i) * next_event(t) - machine().time(), i);
	update_duty(i);
}

TIMER_CALLBACK_MEMBER(dsp563xx_timers_device::event)
{
	sync(param);
	update_irq(param);
	schedule(param);
}

// the TLR load, compare match or wrap at the current count; returns whether TIO changed
bool dsp563xx_timers_device::count_event(timer &t)
{
	bool const load = t.preload;
	if(load) {
		t.preload = false;
		t.count = t.tlr;
	}
	bool const pwm = timer_mode(t) == 7;
	bool const tio = t.tio;
	if(!load && t.count == 0) {
		t.tcsr |= TCSR_TOF;
		if(pwm) {
			t.tio = !t.tio;
			// PWM reloads on overflow
			if(t.tcsr & TCSR_TRM)
				t.count = t.tlr;
		}
	}
	if(t.count == t.tcpr) {
		t.tcsr |= TCSR_TCF;
		if(pwm)
			t.tio = !t.tio;
		// the timer and watchdog modes reload on compare: the next clock loads TLR
		if(!pwm && (t.tcsr & TCSR_TRM))
			t.preload = true;
	}
	return t.tio != tio;
}

// the share of the next two counter periods TIO spends high
void dsp563xx_timers_device::update_duty(int i)
{
	if(m_duty_cb[i].isunset())
		return;
	timer t = m_t[i];
	u32 duty = t.tio ? 0x10000 : 0;
	if(running(i) && mode(i) == 7) {
		u64 const period = ((t.tcsr & TCSR_TRM) && t.tlr) ? 0x1000000 - t.tlr : 0x1000000;
		u64 left = 2 * period, high = 0;
		while(left) {
			u32 const step = next_event(t);
			if(left < step) {
				if(t.tio)
					high += left;
				break;
			}
			if(t.tio)
				high += step;
			t.count = (t.count + step) & 0xffffff;
			left -= step;
			count_event(t);
		}
		duty = high * 0x10000 / (2 * period);
	}
	if(duty != m_t[i].duty) {
		m_t[i].duty = duty;
		m_duty_cb[i](duty);
	}
}

void dsp563xx_timers_device::update_irq(int i)
{
	u32 const tcsr = m_t[i].tcsr;
	m_cpu->irq_set(m_vector + 4*i, (tcsr & TCSR_TCIE) && (tcsr & TCSR_TCF));
	m_cpu->irq_set(m_vector + 2 + 4*i, (tcsr & TCSR_TOIE) && (tcsr & TCSR_TOF));
}

void dsp563xx_timers_device::set_tio(int i, bool state)
{
	if(m_t[i].tio != state) {
		m_t[i].tio = state;
		m_tio_cb[i](state ? 1 : 0);
	}
}

void dsp563xx_timers_device::irq_ack(u8 vector)
{
	int const i = (vector - m_vector) >> 2;
	if(i < 0 || i > 2)
		return;
	m_t[i].tcsr &= (vector & 2) ? ~TCSR_TOF : ~TCSR_TCF;
	update_irq(i);
}

template<int I> u32 dsp563xx_timers_device::tcsr_r()
{
	if(machine().side_effects_disabled()) {
		timer t = m_t[I];
		sync(I, t, false);
		return t.tcsr;
	}
	sync(I);
	return m_t[I].tcsr;
}

template<int I> void dsp563xx_timers_device::tcsr_w(u32 data)
{
	timer &t = m_t[I];
	sync(I);
	bool const was_on = t.tcsr & TCSR_TE;
	// TOF and TCF are cleared by writing ones
	u32 const flags = (t.tcsr & (TCSR_TOF | TCSR_TCF)) & ~data;
	t.tcsr = (data & 0x00abf7) | flags;
	if(!(t.tcsr & TCSR_TE))
		t.tcsr &= ~(TCSR_TOF | TCSR_TCF);
	else if(!was_on) {
		// setting TE clears the counter, and the first clock loads TLR
		t.count = 0;
		t.preload = true;
		t.base = machine().time();
		if(mode(I) == 7)
			set_tio(I, t.tcsr & TCSR_INV);
	}
	update_irq(I);
	schedule(I);
}

template<int I> void dsp563xx_timers_device::tlr_w(u32 data)
{
	sync(I);
	m_t[I].tlr = data & 0xffffff;
	// a watchdog reloads on each TLR write, unless a load is pending anyway
	if(running(I) && (mode(I) == 9 || mode(I) == 10) && !m_t[I].preload)
		m_t[I].count = m_t[I].tlr;
	schedule(I);
}

template<int I> void dsp563xx_timers_device::tcpr_w(u32 data)
{
	sync(I);
	m_t[I].tcpr = data & 0xffffff;
	schedule(I);
}

template<int I> u32 dsp563xx_timers_device::tcr_r()
{
	if(machine().side_effects_disabled()) {
		timer t = m_t[I];
		sync(I, t, false);
		return t.count;
	}
	sync(I);
	return m_t[I].count;
}

void dsp563xx_timers_device::tplr_w(u32 data)
{
	for(int i = 0; i != 3; i++)
		sync(i);
	m_tplr = data & 0x7fffff;
	for(int i = 0; i != 3; i++)
		schedule(i);
}
