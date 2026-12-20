// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP 563xx triple timer module

#ifndef MAME_CPU_DSP563XX_TIMERS_H
#define MAME_CPU_DSP563XX_TIMERS_H

#pragma once

class dsp563xx_device;

class dsp563xx_timers_device : public device_t
{
public:
	dsp563xx_timers_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock = 0);

	// X:$ffff82-$ffff8f
	void map(address_map &map) ATTR_COLD;

	// first of the six interrupt vectors: $54 on the DSP56362, $24 on the DSP56303
	void set_vector_base(u8 vector) { m_vector = vector; }

	// the DSP serviced one of the timer interrupts
	void irq_ack(u8 vector);

	// TIO0-TIO2 output pins (driven in PWM mode only)
	template<int N> auto tio_callback() { return m_tio_cb[N].bind(); }

	// share of the time TIO0-TIO2 are high in PWM mode, $10000 for always, updated when the program changes it
	template<int N> auto tio_duty_callback() { return m_duty_cb[N].bind(); }

protected:
	virtual void device_start() override ATTR_COLD;
	virtual void device_reset() override ATTR_COLD;

private:
	enum {
		TCSR_TE   = 1 << 0,
		TCSR_TOIE = 1 << 1,
		TCSR_TCIE = 1 << 2,
		TCSR_INV  = 1 << 8,
		TCSR_TRM  = 1 << 9,
		TCSR_PCE  = 1 << 15,
		TCSR_TOF  = 1 << 20,
		TCSR_TCF  = 1 << 21,
	};

	struct timer {
		u32 tcsr, tlr, tcpr;
		u32 count;          // counter value at base
		bool preload;       // the next clock loads TLR
		bool tio;           // TIO pin level
		u32 duty;           // last duty reported
		attotime base;      // time of the last update
		emu_timer *event;
	};

	required_device<dsp563xx_device> m_cpu;
	devcb_write_line::array<3> m_tio_cb;
	devcb_write32::array<3> m_duty_cb;
	timer m_t[3];
	u32 m_tplr;
	u8 m_vector;

	attotime tick_period(int i) const;
	bool running(int i) const;
	u32 mode(int i) const { return timer_mode(m_t[i]); }
	bool observed(int i) const;
	static u32 timer_mode(timer const &t) { return (t.tcsr >> 4) & 15; }
	static u32 next_event(timer const &t);
	static bool count_event(timer &t);
	void update_duty(int i);
	void advance(int i, timer &t, u64 ticks, bool callbacks);
	void sync(int i, timer &t, bool callbacks);
	void sync(int i) { sync(i, m_t[i], true); }
	void schedule(int i);
	void update_irq(int i);
	void set_tio(int i, bool state);
	TIMER_CALLBACK_MEMBER(event);

	template<int I> u32 tcsr_r();
	template<int I> void tcsr_w(u32 data);
	// write-only in the manuals; reads return the value written
	template<int I> u32 tlr_r() { return m_t[I].tlr; }
	template<int I> void tlr_w(u32 data);
	template<int I> u32 tcpr_r() { return m_t[I].tcpr; }
	template<int I> void tcpr_w(u32 data);
	template<int I> u32 tcr_r();
	void tplr_w(u32 data);
};

DECLARE_DEVICE_TYPE(DSP563XX_TIMERS, dsp563xx_timers_device)

#endif // MAME_CPU_DSP563XX_TIMERS_H
