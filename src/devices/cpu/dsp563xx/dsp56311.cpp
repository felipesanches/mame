// license:BSD-3-Clause
// copyright-holders:Olivier Galibert

// DSP 56311

#include "emu.h"
#include "dsp56311.h"

ROM_START( dsp56311 )
	ROM_REGION32_LE( 0xc0*4, "boot", 0 )
	ROM_LOAD( "boot-311.bin", 0, 0xc0*4, CRC(0bf4780e) SHA1(09a704dfb8be9e5863cb0523994ce5b4fb225801) )
ROM_END

dsp56311_device::dsp56311_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock) :
	dsp563xx_device(mconfig, DSP56311, tag, owner, clock,
					address_map_constructor(FUNC(dsp56311_device::p_map), this),
					address_map_constructor(FUNC(dsp56311_device::x_map), this),
					address_map_constructor(FUNC(dsp56311_device::y_map), this)),
	device_mixer_interface(mconfig, *this),
	m_essi(*this, "essi%u", 0U),
	m_timers(*this, "timers")
{
	add_fastram(AS_P, 0x000000, 0x007fff);
	add_fastram(AS_X, 0x000000, 0x00bfff);
	add_fastram(AS_Y, 0x000000, 0x00bfff);
}

void dsp56311_device::device_start()
{
	dsp563xx_device::device_start();
}

void dsp56311_device::interrupt_taken(u8 vector)
{
	m_hi08->interrupt_taken(vector);
	m_timers->interrupt_taken(vector);
	m_essi[0]->interrupt_taken(vector);
	m_essi[1]->interrupt_taken(vector);
}

u32 dsp56311_device::get_reset_vector() const
{
	return (m_core->m_omr & 15) == 0 ? 0xc00000 : (m_core->m_omr & 15) == 8 ? 0x008000 : 0xff0000;
}

void dsp56311_device::device_reset()
{
	dsp563xx_device::device_reset();
}

void dsp56311_device::device_add_mconfig(machine_config &config)
{
	DSP563XX_INTC(config, m_intc);
	m_intc->set_cpu(*this);
	m_intc->set_sources(dsp563xx_intc_device::DSP56303_SOURCES);
	HI08(config, m_hi08);
	m_hi08->set_intc(m_intc);
	m_intc->ack_callback().set(FUNC(dsp56311_device::interrupt_taken));
	DSP563XX_TIMERS(config, m_timers, DERIVED_CLOCK(1, 1));
	m_timers->set_intc(m_intc);
	m_timers->set_vector_base(0x24);
	for(int i = 0; i != 2; i++) {
		DSP563XX_ESSI(config, m_essi[i], DERIVED_CLOCK(1, 1));
		m_essi[i]->set_intc(m_intc);
		m_essi[i]->set_vector_base(0x30 + 0x10 * i);
		for(int j = 0; j != dsp563xx_essi_device::OUTPUTS; j++)
			m_essi[i]->add_route(j, DEVICE_SELF, 1.0, dsp563xx_essi_device::OUTPUTS * i + j);
	}
}

const tiny_rom_entry *dsp56311_device::device_rom_region() const
{
	return ROM_NAME(dsp56311);
}


void dsp56311_device::p_map(address_map &map)
{
	map(0x000000, 0x007fff).ram();
	map(0xff0000, 0xff00bf).rom().region("boot", 0);
}

void dsp56311_device::x_map(address_map &map)
{
	map(0x000000, 0x00bfff).ram();
	map(0xffff82, 0xffff8f).m(m_timers, FUNC(dsp563xx_timers_device::map));
	map(0xffffa0, 0xffffaf).m(m_essi[1], FUNC(dsp563xx_essi_device::map));
	map(0xffffb0, 0xffffbf).m(m_essi[0], FUNC(dsp563xx_essi_device::map));
	map(0xffffc2, 0xffffc7).m(m_hi08, FUNC(hi08_device::map));
	map(0xfffff4, 0xfffff4).r(FUNC(dsp56311_device::dstr_r));
	map(0xfffffe, 0xfffffe).rw(m_intc, FUNC(dsp563xx_intc_device::iprp_r), FUNC(dsp563xx_intc_device::iprp_w));
	map(0xffffff, 0xffffff).rw(m_intc, FUNC(dsp563xx_intc_device::iprc_r), FUNC(dsp563xx_intc_device::iprc_w));
}

void dsp56311_device::y_map(address_map &map)
{
	map(0x000000, 0x00bfff).ram();
}

DEFINE_DEVICE_TYPE(DSP56311, dsp56311_device, "dsp56311", "Motorola DSP56311")
