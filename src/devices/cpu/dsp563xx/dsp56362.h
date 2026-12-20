// license:BSD-3-Clause
// copyright-holders:Olivier Galibert

// DSP 56362

#ifndef MAME_CPU_DSP563XX_DSP56362_H
#define MAME_CPU_DSP563XX_DSP56362_H

#pragma once

#include "dsp563xx.h"
#include "esai.h"
#include "timers.h"

class dsp56362_device : public dsp563xx_device {
public:
	dsp56362_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock);

	void set_esai_sckt_clock(u32 clock) { m_esai.lookup()->set_sckt_clock(clock); }
	auto esai_tx_callback() { return m_esai.lookup()->tx_callback(); }
	auto esai_rx_callback() { return m_esai.lookup()->rx_callback(); }
	template<int N> auto tio_callback() { return m_timers.lookup()->tio_callback<N>(); }
	template<int N> auto tio_duty_callback() { return m_timers.lookup()->tio_duty_callback<N>(); }
	auto portd_in_callback() { return m_portd_in.bind(); }
	auto portd_out_callback() { return m_portd_out.bind(); }

protected:
	virtual void device_start() override ATTR_COLD;
	virtual void device_reset() override ATTR_COLD;
	virtual const tiny_rom_entry *device_rom_region() const override ATTR_COLD;
	virtual void device_add_mconfig(machine_config &config) override ATTR_COLD;

	virtual u32 get_reset_vector() const override;
	virtual int irq_level(u8 vector) const override;
	virtual void irq_ack(u8 vector) override;

	void p_map(address_map &map);
	void x_map(address_map &map);
	void y_map(address_map &map);

private:
	required_device<dsp5636x_esai_device> m_esai;
	required_device<dsp563xx_timers_device> m_timers;
	devcb_read8 m_portd_in;
	devcb_write8 m_portd_out;
	u32 m_pcrd, m_prrd, m_pdrd;

	u32 pdrd_r();
	void pdrd_w(u32 data);
	u32 prrd_r() { return m_prrd; }
	void prrd_w(u32 data);
	u32 pcrd_r() { return m_pcrd; }
	void pcrd_w(u32 data);
	void portd_update();
};

DECLARE_DEVICE_TYPE(DSP56362, dsp56362_device)

#endif
