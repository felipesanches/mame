// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP 563xx triple timer module

#ifndef MAME_CPU_DSP563XX_TIMERS_H
#define MAME_CPU_DSP563XX_TIMERS_H

#pragma once

class dsp563xx_intc_device;

class dsp563xx_timers_device : public device_t
{
public:
	dsp563xx_timers_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock);

	// X:$ffff82-$ffff8f
	void map(address_map &map) ATTR_COLD;

	template <typename T> void set_intc(T &&tag) { m_intc.set_tag(std::forward<T>(tag)); }

	// first of the six interrupt vectors: $24 on the DSP56303 and DSP56311, $54 on the DSP56362
	void set_vector_base(u8 vector) { m_vector = vector; }

	// the core took an interrupt; a timer one clears its flag
	void interrupt_taken(u8 vector);

	// TIO0-TIO2 output pins, driven in PWM mode only
	template <int N> auto tio_callback() { return m_tio_cb[N].bind(); }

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

	required_device<dsp563xx_intc_device> m_intc;
	devcb_write_line::array<3> m_tio_cb;
	std::array<emu_timer *, 3> m_event;

	std::array<u32, 3> m_tcsr, m_tlr, m_tcpr;
	std::array<u32, 3> m_count;      // counter value at m_base
	std::array<attotime, 3> m_base;  // time of the last count update
	std::array<bool, 3> m_preload;   // the next clock loads TLR
	std::array<bool, 3> m_tio;
	u32 m_tplr;
	u8 m_vector;

	attotime tick_period(int i) const;
	u32 mode(int i) const { return (m_tcsr[i] >> 4) & 15; }
	bool running(int i) const;
	bool observed(int i) const;
	void advance(int i, u64 ticks, bool callbacks);
	void count_event(int i, bool callbacks);
	void sync(int i, bool callbacks = true);
	u32 peek(int i, bool count);
	u32 next_event(int i) const;
	void schedule(int i);
	void update_irq(int i);
	void set_tio(int i, bool state, bool callbacks = true);
	TIMER_CALLBACK_MEMBER(event);

	u32 tpcr_r();
	u32 tplr_r();
	void tplr_w(u32 data);
	template <int I> u32 tcsr_r();
	template <int I> void tcsr_w(u32 data);
	// write-only in the manuals; reads return the value written
	template <int I> u32 tlr_r();
	template <int I> void tlr_w(u32 data);
	template <int I> u32 tcpr_r();
	template <int I> void tcpr_w(u32 data);
	template <int I> u32 tcr_r();
};

DECLARE_DEVICE_TYPE(DSP563XX_TIMERS, dsp563xx_timers_device)

#endif // MAME_CPU_DSP563XX_TIMERS_H
