// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP563xx interrupt controller

#ifndef MAME_CPU_DSP563XX_INTC_H
#define MAME_CPU_DSP563XX_INTC_H

#pragma once

class dsp563xx_device;

class dsp563xx_intc_device : public device_t {
public:
	enum {
		INPUT_IRQA,
		INPUT_IRQB,
		INPUT_IRQC,
		INPUT_IRQD,
		INPUT_NMI
	};

	// stands, in a source list, for the vector the host programs in the HI08's CVR
	static constexpr u8 HOST_COMMAND = 0xff;

	// An on-chip peripheral interrupt source: its vector, as an offset from VBA, and the position of its
	// two-bit priority level field in IPR-P
	struct source {
		u8 vector;
		u8 iprp_shift;
	};

	// The peripheral sources of each chip, highest priority first within an IPL: DSP56303 user manual
	// table 4-4, also the DSP56311's (user manual table 4-6)
	static constexpr source DSP56303_SOURCES[26] = {
		{ HOST_COMMAND, 0 },
		{ 0x62, 0 }, // host transmit data empty
		{ 0x60, 0 }, // host receive data full
		{ 0x32, 2 }, // ESSI0 receive data with exception status
		{ 0x30, 2 }, // ESSI0 receive data
		{ 0x34, 2 }, // ESSI0 receive last slot
		{ 0x38, 2 }, // ESSI0 transmit data with exception status
		{ 0x3a, 2 }, // ESSI0 transmit last slot
		{ 0x36, 2 }, // ESSI0 transmit data
		{ 0x42, 4 }, // ESSI1 receive data with exception status
		{ 0x40, 4 }, // ESSI1 receive data
		{ 0x44, 4 }, // ESSI1 receive last slot
		{ 0x48, 4 }, // ESSI1 transmit data with exception status
		{ 0x4a, 4 }, // ESSI1 transmit last slot
		{ 0x46, 4 }, // ESSI1 transmit data
		{ 0x52, 6 }, // SCI receive data with exception status
		{ 0x50, 6 }, // SCI receive data
		{ 0x54, 6 }, // SCI transmit data
		{ 0x56, 6 }, // SCI idle line
		{ 0x58, 6 }, // SCI timer
		{ 0x26, 8 }, // timer 0 overflow
		{ 0x24, 8 }, // timer 0 compare
		{ 0x2a, 8 }, // timer 1 overflow
		{ 0x28, 8 }, // timer 1 compare
		{ 0x2e, 8 }, // timer 2 overflow
		{ 0x2c, 8 }, // timer 2 compare
	};

	// DSP56362 user manual table D-3
	static constexpr source DSP56362_SOURCES[26] = {
		{ 0x34, 0 }, // ESAI receive data with exception status
		{ 0x32, 0 }, // ESAI receive even data
		{ 0x30, 0 }, // ESAI receive data
		{ 0x36, 0 }, // ESAI receive last slot
		{ 0x3c, 0 }, // ESAI transmit data with exception status
		{ 0x3e, 0 }, // ESAI transmit last slot
		{ 0x3a, 0 }, // ESAI transmit even data
		{ 0x38, 0 }, // ESAI transmit data
		{ 0x4c, 2 }, // SHI bus error
		{ 0x4a, 2 }, // SHI receive overrun error
		{ 0x42, 2 }, // SHI transmit underrun error
		{ 0x48, 2 }, // SHI receive FIFO full
		{ 0x40, 2 }, // SHI transmit data
		{ 0x44, 2 }, // SHI receive FIFO not empty
		{ HOST_COMMAND, 4 },
		{ 0x60, 4 }, // host receive data full
		{ 0x62, 4 }, // host transmit data empty
		{ 0x28, 6 }, // DAX transmit underrun error
		{ 0x2a, 6 }, // DAX block transferred
		{ 0x2e, 6 }, // DAX transmit register empty
		{ 0x56, 8 }, // timer 0 overflow
		{ 0x54, 8 }, // timer 0 compare
		{ 0x5a, 8 }, // timer 1 overflow
		{ 0x58, 8 }, // timer 1 compare
		{ 0x5e, 8 }, // timer 2 overflow
		{ 0x5c, 8 }, // timer 2 compare
	};

	dsp563xx_intc_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock = 0);

	template <typename T> void set_cpu(T &&tag) { m_cpu.set_tag(std::forward<T>(tag)); }

	template <std::size_t N> void set_sources(const source (&sources)[N])
	{
		static_assert(FIRST_SOURCE + N <= 64, "too many interrupt sources");
		m_sources = sources;
		m_source_count = N;
	}

	// called with the vector of an interrupt the core takes, for sources whose flags clear on service
	auto ack_callback() { return m_ack_cb.bind(); }

	// a peripheral request, pending until withdrawn
	void set_request(u8 vector, bool state);
	void set_host_command(u8 vector, bool state);
	// IRQA-IRQD and NMI pins, asserted when state is set
	void set_input(int input, int state);

	void interrupt_taken(u8 vector);

	u32 iprc_r();
	void iprc_w(u32 data);
	u32 iprp_r();
	void iprp_w(u32 data);

protected:
	virtual void device_start() override ATTR_COLD;
	virtual void device_reset() override ATTR_COLD;

private:
	// pending bits: IRQA-IRQD, then the peripheral sources in priority order
	static constexpr int FIRST_SOURCE = 4;
	static constexpr u8 NO_SOURCE = 0xff;

	required_device<dsp563xx_device> m_cpu;
	devcb_write8 m_ack_cb;

	const source *m_sources;
	int m_source_count;
	std::array<u8, 128> m_index; // pending bit of each vector / 2
	int m_hc_index;

	u64 m_pending;
	u32 m_iprc, m_iprp;
	u8 m_hc_vector;
	u8 m_inputs;
	bool m_nmi;

	int level(int index) const;
	void update();
};

DECLARE_DEVICE_TYPE(DSP563XX_INTC, dsp563xx_intc_device)

#endif // MAME_CPU_DSP563XX_INTC_H
