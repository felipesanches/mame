// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP 563xx Enhanced Synchronous Serial Interface (ESSI)

#ifndef MAME_CPU_DSP563XX_ESSI_H
#define MAME_CPU_DSP563XX_ESSI_H

#pragma once

class dsp563xx_intc_device;

class dsp563xx_essi_device : public device_t, public device_sound_interface
{
public:
	// Sound output, one sample per frame: channel 2*N + S is transmitter N's word in slot S, slot 0 being
	// the one the frame sync marks.  Only the first two slots of a frame are output.
	static constexpr int OUTPUTS = 6;

	dsp563xx_essi_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock);

	// 16 registers: ESSI0 at X:$ffffb0-$ffffbf, ESSI1 at X:$ffffa0-$ffffaf (with ports C and D)
	void map(address_map &map) ATTR_COLD;

	template <typename T> void set_intc(T &&tag) { m_intc.set_tag(std::forward<T>(tag)); }

	// first of the six interrupt vectors: $30 for ESSI0, $40 for ESSI1
	void set_vector_base(u8 vector) { m_vector = vector; }

	// bit clock on SCK when it is an input (CRB SCKD clear)
	void set_sck_clock(u32 clock) { m_sck_clock = clock; }

	// the core took an interrupt; a last slot one clears
	void interrupt_taken(u8 vector);

	// one word per received slot; offset = slot
	auto rx_callback() { return m_rx_cb.bind(); }

protected:
	virtual void device_start() override ATTR_COLD;
	virtual void device_reset() override ATTR_COLD;
	virtual void sound_stream_update(sound_stream &stream) override;

private:
	enum {
		// SSISR
		SR_TFS = 1 << 2,
		SR_RFS = 1 << 3,
		SR_TUE = 1 << 4,
		SR_ROE = 1 << 5,
		SR_TDE = 1 << 6,
		SR_RDF = 1 << 7,

		// CRA
		CRA_PSR = 1 << 11,

		// CRB
		CRB_SCKD = 1 << 5,
		CRB_MOD  = 1 << 13,
		CRB_RE   = 1 << 17,
		CRB_TIE  = 1 << 18,
		CRB_RIE  = 1 << 19,
		CRB_TLIE = 1 << 20,
		CRB_RLIE = 1 << 21,
		CRB_TEIE = 1 << 22,
		CRB_REIE = 1 << 23,

		// vectors, from the base
		V_RX      = 0x0,
		V_RX_EXC  = 0x2,
		V_RX_LAST = 0x4,
		V_TX      = 0x6,
		V_TX_EXC  = 0x8,
		V_TX_LAST = 0xa,
	};

	required_device<dsp563xx_intc_device> m_intc;
	devcb_read32 m_rx_cb;
	sound_stream *m_stream;
	emu_timer *m_slot_timer;
	u32 m_sck_clock;
	u8 m_vector;

	u32 m_cra, m_crb, m_ssisr;
	u32 m_tsma, m_tsmb, m_rsma, m_rsmb;
	u32 m_pcr, m_prr, m_pdr;
	u32 m_tx[3], m_rx;
	u8 m_tx_written;
	bool m_tsr_written;
	bool m_tue_seen, m_roe_seen;
	u32 m_slot;
	u32 m_frame[OUTPUTS];  // words of the frame being sent
	u32 m_output[OUTPUTS]; // words of the last whole frame

	u8 tx_enabled() const;
	int slot_bits() const;
	u32 slots_per_frame() const;
	void reschedule();
	void update_irqs();
	void end_frame();
	TIMER_CALLBACK_MEMBER(slot_tick);

	u32 ssisr_r();
	u32 cra_r();
	void cra_w(u32 data);
	u32 crb_r();
	void crb_w(u32 data);
	template <int N> void tx_w(u32 data);
	void tsr_w(u32 data);
	u32 rx_r();
	u32 tsma_r();
	void tsma_w(u32 data);
	u32 tsmb_r();
	void tsmb_w(u32 data);
	u32 rsma_r();
	void rsma_w(u32 data);
	u32 rsmb_r();
	void rsmb_w(u32 data);
	u32 pcr_r();
	void pcr_w(u32 data);
	u32 prr_r();
	void prr_w(u32 data);
	u32 pdr_r();
	void pdr_w(u32 data);
};

DECLARE_DEVICE_TYPE(DSP563XX_ESSI, dsp563xx_essi_device)

#endif // MAME_CPU_DSP563XX_ESSI_H
