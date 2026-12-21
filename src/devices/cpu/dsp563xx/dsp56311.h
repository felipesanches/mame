// license:BSD-3-Clause
// copyright-holders:Olivier Galibert

// DSP 56311

#ifndef MAME_CPU_DSP563XX_DSP56311_H
#define MAME_CPU_DSP563XX_DSP56311_H

#pragma once

#include "dsp563xx.h"
#include "essi.h"
#include "timers.h"

class dsp56311_device : public dsp563xx_device, public device_mixer_interface {
public:
	dsp56311_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock);

	// sound outputs: ESSI0's 0-5, ESSI1's 6-11, as dsp563xx_essi_device numbers them
	template <int N> void set_essi_sck_clock(u32 clock) { m_essi[N].lookup()->set_sck_clock(clock); }
	template <int N> auto essi_rx_callback() { return m_essi[N].lookup()->rx_callback(); }
	template <int N> auto tio_callback() { return m_timers.lookup()->tio_callback<N>(); }

protected:
	virtual void device_start() override ATTR_COLD;
	virtual void device_reset() override ATTR_COLD;
	virtual const tiny_rom_entry *device_rom_region() const override ATTR_COLD;
	virtual void device_add_mconfig(machine_config &config) override ATTR_COLD;

	virtual u32 get_reset_vector() const override;

	void interrupt_taken(u8 vector);

	void p_map(address_map &map);
	void x_map(address_map &map);
	void y_map(address_map &map);

	required_device_array<dsp563xx_essi_device, 2> m_essi;
	required_device<dsp563xx_timers_device> m_timers;
};

DECLARE_DEVICE_TYPE(DSP56311, dsp56311_device)

#endif
