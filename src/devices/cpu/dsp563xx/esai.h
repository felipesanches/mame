// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP 5636x Enhanced Serial Audio Interface (ESAI)

#ifndef MAME_CPU_DSP563XX_ESAI_H
#define MAME_CPU_DSP563XX_ESAI_H

#pragma once

class dsp563xx_intc_device;

class dsp5636x_esai_device : public device_t, public device_sound_interface
{
public:
	// Sound output, one sample per frame: channel 2*N + S is transmitter N's word in slot S, slot 0 being
	// the one the frame sync marks.  Only the first two slots of a frame are output.
	static constexpr int OUTPUTS = 12;

	dsp5636x_esai_device(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock);

	template <typename T> void set_intc(T &&tag) { m_intc.set_tag(std::forward<T>(tag)); }

	// X:$ffffa0-$ffffbf
	void map(address_map &map) ATTR_COLD;

	// Bit clock on SCKT when the transmitter clock is external (TCCR TCKD clear)
	void set_sckt_clock(u32 clock) { m_sckt_clock = clock; }

	// the core took an interrupt; a last slot one clears
	void interrupt_taken(u8 vector);

	// one word per enabled receiver and received slot; offset = receiver * 32 + slot
	auto rx_callback() { return m_rx_cb.bind(); }

protected:
	virtual void device_start() override ATTR_COLD;
	virtual void device_reset() override ATTR_COLD;
	virtual void sound_stream_update(sound_stream &stream) override;

private:
	enum {
		// SAISR
		SR_RFS  = 1 << 6,
		SR_ROE  = 1 << 7,
		SR_RDF  = 1 << 8,
		SR_REDF = 1 << 9,
		SR_RODF = 1 << 10,
		SR_TFS  = 1 << 13,
		SR_TUE  = 1 << 14,
		SR_TDE  = 1 << 15,
		SR_TEDE = 1 << 16,
		SR_TODE = 1 << 17,

		// TCR/RCR
		CR_MOD  = 3 << 8,
		CR_PR   = 1 << 19,
		CR_EIE  = 1 << 20,
		CR_EDIE = 1 << 21,
		CR_IE   = 1 << 22,
		CR_LIE  = 1 << 23,

		// TCCR/RCCR
		CCR_PSR = 1 << 8,
		CCR_CKD = 1 << 21,

		// vectors
		V_RX      = 0x30,
		V_RX_EVEN = 0x32,
		V_RX_EXC  = 0x34,
		V_RX_LAST = 0x36,
		V_TX      = 0x38,
		V_TX_EVEN = 0x3a,
		V_TX_EXC  = 0x3c,
		V_TX_LAST = 0x3e,
	};

	required_device<dsp563xx_intc_device> m_intc;
	devcb_read32 m_rx_cb;
	sound_stream *m_stream;
	emu_timer *m_slot_timer;
	u32 m_sckt_clock;

	u32 m_tcr, m_tccr, m_rcr, m_rccr, m_saicr, m_saisr;
	u32 m_tsma, m_tsmb, m_rsma, m_rsmb;
	u32 m_pcrc, m_prrc, m_pdrc;
	u32 m_tx[6], m_rx[4];
	u8 m_tx_written, m_rx_read;
	bool m_tsr_written;
	bool m_tue_seen, m_roe_seen;
	u32 m_slot;
	u32 m_frame[OUTPUTS];  // words of the frame being sent
	u32 m_output[OUTPUTS]; // words of the last whole frame

	static constexpr int slot_bits(u32 cr);
	u32 slots_per_frame() const;
	void reschedule();
	void update_irqs();
	void end_frame();
	TIMER_CALLBACK_MEMBER(slot_tick);

	u32 saisr_r();
	u32 saicr_r();
	void saicr_w(u32 data);
	u32 tcr_r();
	void tcr_w(u32 data);
	u32 tccr_r();
	void tccr_w(u32 data);
	u32 rcr_r();
	void rcr_w(u32 data);
	u32 rccr_r();
	void rccr_w(u32 data);
	u32 tsma_r();
	void tsma_w(u32 data);
	u32 tsmb_r();
	void tsmb_w(u32 data);
	u32 rsma_r();
	void rsma_w(u32 data);
	u32 rsmb_r();
	void rsmb_w(u32 data);
	u32 pcrc_r();
	void pcrc_w(u32 data);
	u32 prrc_r();
	void prrc_w(u32 data);
	u32 pdrc_r();
	void pdrc_w(u32 data);
	template <int N> void tx_w(u32 data);
	void tsr_w(u32 data);
	template <int N> u32 rx_r();
};

DECLARE_DEVICE_TYPE(DSP5636X_ESAI, dsp5636x_esai_device)

#endif // MAME_CPU_DSP563XX_ESAI_H
