// license:BSD-3-Clause
// copyright-holders:Olivier Galibert

// DSP 56303

#include "emu.h"
#include "dsp56303.h"

ROM_START( dsp56303 )
	ROM_REGION32_LE( 0xc0*4, "boot", 0 )
	ROM_LOAD( "boot-303.bin", 0, 0xc0*4, CRC(331218e3) SHA1(a1728cfaf31919f619a6c4d579f198c5a4bb9e44))
ROM_END

dsp56303_device::dsp56303_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock) :
	dsp56303_device(mconfig, DSP56303, tag, owner, clock,
					address_map_constructor(FUNC(dsp56303_device::p_map), this),
					address_map_constructor(FUNC(dsp56303_device::x_map), this),
					address_map_constructor(FUNC(dsp56303_device::y_map), this))
{
}

dsp56303_device::dsp56303_device(const machine_config &mconfig, device_type type, const char *tag, device_t *owner, u32 clock,
								 address_map_constructor map_p, address_map_constructor map_x, address_map_constructor map_y) :
	dsp563xx_device(mconfig, type, tag, owner, clock, map_p, map_x, map_y),
	m_essi(*this, "essi%u", 0U),
	m_timers(*this, "timers")
{
}

void dsp56303_device::device_start()
{
	dsp563xx_device::device_start();
}

// IPRP: HI08 HPL1:0, ESSI0 S0L1:0, ESSI1 S1L1:0, SCI SCL1:0, timers TOL1:0
int dsp56303_device::irq_level(u8 vector) const
{
	if(vector == m_hi08->host_command_vector())
		return ipr_level(m_core->m_iprp, 0);
	if(vector >= 0x24 && vector <= 0x2e)
		return ipr_level(m_core->m_iprp, 8);
	if(vector >= 0x30 && vector <= 0x3a)
		return ipr_level(m_core->m_iprp, 2);
	if(vector >= 0x40 && vector <= 0x4a)
		return ipr_level(m_core->m_iprp, 4);
	if(vector >= 0x50 && vector <= 0x58)
		return ipr_level(m_core->m_iprp, 6);
	if(vector >= 0x60 && vector <= 0x64)
		return ipr_level(m_core->m_iprp, 0);
	return -1;
}

void dsp56303_device::irq_ack(u8 vector)
{
	if(vector >= 0x24 && vector <= 0x2e)
		m_timers->irq_ack(vector);
	m_hi08->irq_ack(vector);
}

u32 dsp56303_device::get_reset_vector() const
{
	return (m_core->m_omr & 15) == 0 ? 0xc00000 : (m_core->m_omr & 15) == 8 ? 0x008000 : 0xff0000;
}

void dsp56303_device::device_reset()
{
	dsp563xx_device::device_reset();
}

void dsp56303_device::device_add_mconfig(machine_config &config)
{
	DSP563XX_ESSI(config, m_essi[0]);
	m_essi[0]->set_vector_base(0x30);
	DSP563XX_ESSI(config, m_essi[1]);
	m_essi[1]->set_vector_base(0x40);
	DSP563XX_TIMERS(config, m_timers);
	m_timers->set_vector_base(0x24);
	HI08(config, m_hi08);
	m_hi08->hreq_callback().set(FUNC(dsp56303_device::do_hi08_hreq));
	m_hi08->hrrq_callback().set(FUNC(dsp56303_device::do_hi08_hrrq));
}

const tiny_rom_entry *dsp56303_device::device_rom_region() const
{
	return ROM_NAME(dsp56303);
}


void dsp56303_device::p_map(address_map &map)
{
	map(0x000000, 0x000fff).ram();
	map(0xff0000, 0xff00bf).rom().region("boot", 0);
}

void dsp56303_device::x_map(address_map &map)
{
	map(0x000000, 0x0007ff).ram();
	x_peripherals(map);
}

void dsp56303_device::x_peripherals(address_map &map)
{
	map(0xffff82, 0xffff8f).m(m_timers, FUNC(dsp563xx_timers_device::map));
	map(0xffffa0, 0xffffaf).m(m_essi[1], FUNC(dsp563xx_essi_device::map));
	map(0xffffb0, 0xffffbf).m(m_essi[0], FUNC(dsp563xx_essi_device::map));
	map(0xffffc2, 0xffffc7).m(m_hi08, FUNC(hi08_device::map));
	map(0xfffff4, 0xfffff4).r(FUNC(dsp56303_device::dstr_r));
	map(0xfffffe, 0xfffffe).rw(FUNC(dsp56303_device::iprp_r), FUNC(dsp56303_device::iprp_w));
	map(0xffffff, 0xffffff).rw(FUNC(dsp56303_device::iprc_r), FUNC(dsp56303_device::iprc_w));
}

void dsp56303_device::y_map(address_map &map)
{
	map(0x000000, 0x0007ff).ram();
}

DEFINE_DEVICE_TYPE(DSP56303, dsp56303_device, "dsp56303", "Motorola DSP56303")
