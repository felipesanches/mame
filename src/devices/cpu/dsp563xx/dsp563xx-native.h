// license:BSD-3-Clause
// copyright-holders:Olivier Galibert

// Generated file, do not edit, run dsp563xx-make.py instead

// What the recompiler knows about the handlers, from the tables in dsp563xx-interp.cpp

#ifndef MAME_CPU_DSP563XX_DSP563XX_NATIVE_H
#define MAME_CPU_DSP563XX_DSP563XX_NATIVE_H

#pragma once

namespace dsp563xx_native {

// what a handler touches, that the recompiler handles around its call
enum prop : u8 {
	PROP_PC = 0x01,
	PROP_NPC = 0x02,
	PROP_SKIP = 0x04,
	PROP_REP = 0x08,
	PROP_WAIT = 0x10,
	PROP_MR = 0x20,
};

// per handler: its prop bits
extern const u8 op_ipar_props[], op_pre_move_props[], op_post_move_props[], op_npar_props[];

} // namespace dsp563xx_native

#endif // MAME_CPU_DSP563XX_DSP563XX_NATIVE_H
