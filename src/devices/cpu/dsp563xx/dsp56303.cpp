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
	dsp563xx_device(mconfig, DSP56303, tag, owner, clock,
					address_map_constructor(FUNC(dsp56303_device::p_map), this),
					address_map_constructor(FUNC(dsp56303_device::x_map), this),
					address_map_constructor(FUNC(dsp56303_device::y_map), this)),
	device_mixer_interface(mconfig, *this),
	m_essi(*this, "essi%u", 0U),
	m_timers(*this, "timers")
{
	add_fastram(AS_P, 0x000000, 0x000fff);
	add_fastram(AS_X, 0x000000, 0x0007ff);
	add_fastram(AS_Y, 0x000000, 0x0007ff);
}

void dsp56303_device::device_start()
{
	dsp563xx_device::device_start();
}

void dsp56303_device::interrupt_taken(u8 vector)
{
	m_hi08->interrupt_taken(vector);
	m_timers->interrupt_taken(vector);
	m_essi[0]->interrupt_taken(vector);
	m_essi[1]->interrupt_taken(vector);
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
	DSP563XX_INTC(config, m_intc);
	m_intc->set_cpu(*this);
	m_intc->set_sources(dsp563xx_intc_device::DSP56303_SOURCES);
	HI08(config, m_hi08);
	m_hi08->set_intc(m_intc);
	m_intc->ack_callback().set(FUNC(dsp56303_device::interrupt_taken));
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
	map(0xffff82, 0xffff8f).m(m_timers, FUNC(dsp563xx_timers_device::map));
	map(0xffffa0, 0xffffaf).m(m_essi[1], FUNC(dsp563xx_essi_device::map));
	map(0xffffb0, 0xffffbf).m(m_essi[0], FUNC(dsp563xx_essi_device::map));
	map(0xffffc2, 0xffffc7).m(m_hi08, FUNC(hi08_device::map));
	map(0xfffff4, 0xfffff4).r(FUNC(dsp56303_device::dstr_r));
	map(0xfffffe, 0xfffffe).rw(m_intc, FUNC(dsp563xx_intc_device::iprp_r), FUNC(dsp563xx_intc_device::iprp_w));
	map(0xffffff, 0xffffff).rw(m_intc, FUNC(dsp563xx_intc_device::iprc_r), FUNC(dsp563xx_intc_device::iprc_w));
}

void dsp56303_device::y_map(address_map &map)
{
	map(0x000000, 0x0007ff).ram();
}

DEFINE_DEVICE_TYPE(DSP56303, dsp56303_device, "dsp56303", "Motorola DSP56303")
