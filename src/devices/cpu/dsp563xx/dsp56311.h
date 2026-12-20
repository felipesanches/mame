// license:BSD-3-Clause
// copyright-holders:Olivier Galibert

// DSP 56311

#ifndef MAME_CPU_DSP563XX_DSP56311_H
#define MAME_CPU_DSP563XX_DSP56311_H

#pragma once

#include "dsp56303.h"

// the DSP56303's peripherals and interrupts, with more memory; the EFCOP is not modelled
class dsp56311_device : public dsp56303_device {
public:
	dsp56311_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock);

protected:
	virtual const tiny_rom_entry *device_rom_region() const override ATTR_COLD;

	void p_map(address_map &map) ATTR_COLD;
	void x_map(address_map &map) ATTR_COLD;
	void y_map(address_map &map) ATTR_COLD;
};

DECLARE_DEVICE_TYPE(DSP56311, dsp56311_device)

#endif
