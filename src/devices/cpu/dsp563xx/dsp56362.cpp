// license:BSD-3-Clause
// copyright-holders:Olivier Galibert

// DSP 56362

#include "emu.h"
#include "dsp56362.h"

ROM_START( dsp56362 )
	ROM_REGION32_LE( 0xc0*4, "boot", 0 )
	ROM_LOAD( "boot-362.bin", 0, 0xc0*4, CRC(8b0b6440) SHA1(e0280b84cd1bd6e6fcca567b5ec3b90e2a55ddeb) )
ROM_END

dsp56362_device::dsp56362_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock) :
	dsp563xx_device(mconfig, DSP56362, tag, owner, clock,
					address_map_constructor(FUNC(dsp56362_device::p_map), this),
					address_map_constructor(FUNC(dsp56362_device::x_map), this),
					address_map_constructor(FUNC(dsp56362_device::y_map), this)),
	m_esai(*this, "esai"),
	m_timers(*this, "timers"),
	m_portd_in(*this, 0),
	m_portd_out(*this),
	m_pcrd(0),
	m_prrd(0),
	m_pdrd(0)
{
}

void dsp56362_device::device_start()
{
	dsp563xx_device::device_start();

	save_item(NAME(m_pcrd));
	save_item(NAME(m_prrd));
	save_item(NAME(m_pdrd));
}

// IPRP: ESAI ESL1:0, SHI SHL1:0, HDI08 HDL1:0, DAX DAL1:0, timers TAL1:0
int dsp56362_device::irq_level(u8 vector) const
{
	if(vector == m_hi08->host_command_vector())
		return ipr_level(m_core->m_iprp, 4);
	if(vector >= 0x28 && vector <= 0x2e)
		return ipr_level(m_core->m_iprp, 6);
	if(vector >= 0x30 && vector <= 0x3e)
		return ipr_level(m_core->m_iprp, 0);
	if(vector >= 0x40 && vector <= 0x4e)
		return ipr_level(m_core->m_iprp, 2);
	if(vector >= 0x54 && vector <= 0x5e)
		return ipr_level(m_core->m_iprp, 8);
	if(vector >= 0x60 && vector <= 0x66)
		return ipr_level(m_core->m_iprp, 4);
	return -1;
}

void dsp56362_device::irq_ack(u8 vector)
{
	if(vector >= 0x54 && vector <= 0x5e)
		m_timers->irq_ack(vector);
	m_hi08->irq_ack(vector);
}

u32 dsp56362_device::get_reset_vector() const
{
	return (m_core->m_omr & 15) == 0 ? 0xc00000 : (m_core->m_omr & 15) == 8 ? 0x008000 : 0xff0000;
}

void dsp56362_device::device_reset()
{
	dsp563xx_device::device_reset();

	m_pcrd = m_prrd = m_pdrd = 0;
	portd_update();
}

// Port D: the DAX pins ACI (PD0) and ADO (PD1) as GPIO.  A pin is an output when its PRRD bit is set and its
// PCRD bit clear, an input when only its PCRD bit is set (DSP56362 UM table 10-6).  The DAX is not emulated.
// Pins not driven are passed to the output callback as 1.
u32 dsp56362_device::pdrd_r()
{
	u8 const out = m_prrd & ~m_pcrd & 3;
	u8 const in = m_pcrd & ~m_prrd & 3;
	return (m_pdrd & out) | (in ? m_portd_in() & in : 0);
}

void dsp56362_device::pdrd_w(u32 data)
{
	m_pdrd = data & 3;
	portd_update();
}

void dsp56362_device::prrd_w(u32 data)
{
	m_prrd = data & 3;
	portd_update();
}

void dsp56362_device::pcrd_w(u32 data)
{
	m_pcrd = data & 3;
	portd_update();
}

void dsp56362_device::portd_update()
{
	u8 const out = m_prrd & ~m_pcrd & 3;
	m_portd_out((m_pdrd & out) | (~out & 3));
}

const tiny_rom_entry *dsp56362_device::device_rom_region() const
{
	return ROM_NAME(dsp56362);
}

void dsp56362_device::device_add_mconfig(machine_config &config)
{
	DSP5636X_ESAI(config, m_esai);
	DSP563XX_TIMERS(config, m_timers);
	HI08(config, m_hi08);
	m_hi08->hreq_callback().set(FUNC(dsp56362_device::do_hi08_hreq));
	m_hi08->hrrq_callback().set(FUNC(dsp56362_device::do_hi08_hrrq));
	DSP5636X_SHI(config, m_shi);
	m_shi->miso_callback().set(FUNC(dsp56362_device::do_miso));
	m_shi->hreq_callback().set(FUNC(dsp56362_device::do_hreq));
}


void dsp56362_device::p_map(address_map &map)
{
	map(0x000000, 0x0015ff).ram();
	map(0xff0000, 0xff00bf).rom().region("boot", 0);
}

void dsp56362_device::x_map(address_map &map)
{
	map(0x000000, 0x0015ff).ram();
	map(0xffff82, 0xffff8f).m(m_timers, FUNC(dsp563xx_timers_device::map));
	map(0xffff90, 0xffff94).m(m_shi, FUNC(dsp5636x_shi_device::map));
	map(0xffffa0, 0xffffbf).m(m_esai, FUNC(dsp5636x_esai_device::map));
	map(0xffffc2, 0xffffc7).m(m_hi08, FUNC(hi08_device::map));
	map(0xffffd5, 0xffffd5).rw(FUNC(dsp56362_device::pdrd_r), FUNC(dsp56362_device::pdrd_w));
	map(0xffffd6, 0xffffd6).rw(FUNC(dsp56362_device::prrd_r), FUNC(dsp56362_device::prrd_w));
	map(0xffffd7, 0xffffd7).rw(FUNC(dsp56362_device::pcrd_r), FUNC(dsp56362_device::pcrd_w));
	map(0xfffff4, 0xfffff4).r(FUNC(dsp56362_device::dstr_r));
	map(0xfffffe, 0xfffffe).rw(FUNC(dsp56362_device::iprp_r), FUNC(dsp56362_device::iprp_w));
	map(0xffffff, 0xffffff).rw(FUNC(dsp56362_device::iprc_r), FUNC(dsp56362_device::iprc_w));
}

void dsp56362_device::y_map(address_map &map)
{
	map(0x000000, 0x0015ff).ram();
}

DEFINE_DEVICE_TYPE(DSP56362, dsp56362_device, "dsp56362", "Motorola DSP56362")
