// license:BSD-3-Clause
// copyright-holders:Olivier Galibert

// DSP 56303

#ifndef MAME_CPU_DSP563XX_DSP56303_H
#define MAME_CPU_DSP563XX_DSP56303_H

#pragma once

#include "dsp563xx.h"
#include "essi.h"
#include "timers.h"

class dsp56303_device : public dsp563xx_device {
public:
	dsp56303_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock);

	template<int N> void set_essi_sck_clock(u32 clock) { m_essi[N].lookup()->set_sck_clock(clock); }
	template<int N> auto essi_tx_callback() { return m_essi[N].lookup()->tx_callback(); }
	template<int N> auto essi_rx_callback() { return m_essi[N].lookup()->rx_callback(); }
	template<int N> auto tio_callback() { return m_timers.lookup()->tio_callback<N>(); }
	template<int N> auto tio_duty_callback() { return m_timers.lookup()->tio_duty_callback<N>(); }

protected:
	dsp56303_device(const machine_config &mconfig, device_type type, const char *tag, device_t *owner, u32 clock,
					address_map_constructor map_p, address_map_constructor map_x, address_map_constructor map_y);

	virtual void device_start() override ATTR_COLD;
	virtual void device_reset() override ATTR_COLD;
	virtual const tiny_rom_entry *device_rom_region() const override ATTR_COLD;
	virtual void device_add_mconfig(machine_config &config) override ATTR_COLD;

	virtual u32 get_reset_vector() const override;
	virtual int irq_level(u8 vector) const override;
	virtual void irq_ack(u8 vector) override;

	void p_map(address_map &map);
	void x_map(address_map &map);
	void x_peripherals(address_map &map) ATTR_COLD;
	void y_map(address_map &map);

private:
	required_device_array<dsp563xx_essi_device, 2> m_essi;
	required_device<dsp563xx_timers_device> m_timers;
};

DECLARE_DEVICE_TYPE(DSP56303, dsp56303_device)

#endif
