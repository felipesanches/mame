// license:BSD-3-Clause
// copyright-holders:Felipe Sanches

// DSP 563xx recompiler
//
// Each instruction becomes calls to the interpreter's handlers, with only the checks they need
// around them.  A write tap on program memory finds code that changes.  REP, WAIT, fast interrupts,
// code outside plain memory and code that has changed run in the interpreter.

#include "emu.h"
#include "dsp563xx.h"

#include "cpu/drcumlsh.h"

void dsp563xx_device::drc_init()
{
	m_drcuml = std::make_unique<drcuml_state>(*this, DRC_CACHE_SIZE);
	m_drcuml->initialize(DRCUML_OPTION_NO_FPU, 1, 24, 0, DRC_MAX_SEQUENCE);
	m_core = m_drcuml->cache_alloc_near<core_state>();
	// in the cache, within reach of the code that passes them
	m_drc_ctx = m_drcuml->cache_alloc<insn_ctx[]>(DRC_CONTEXTS);
	m_drc_compiled.assign(1 << 24, false);
	m_drc_modified.assign(1 << 24, false);
	m_drc_watched.assign(1 << 16, false);
	m_drc_loop_ends.assign(1 << 24, false);
	m_drc_p_subscription = space(AS_P).add_change_notifier([this] (read_or_write mode) { m_core->m_drc_flush = 1; drc_attention(); });
	m_drc_p_tap = space(AS_P).install_write_tap(0, 0xffffff, "dsp563xx_drc", [this] (offs_t offset, u32 &data, u32 mem_mask) { drc_code_written(offset); });
	m_entry = m_nocode = m_out_of_cycles = m_interp = m_flush_exit = nullptr;
	m_drc_ctx_used = 0;
	m_core->m_drc_flush = 1;
}

// a write over compiled code ends the run after the writing instruction: the
// cycle count drops to zero and drc_run gives the cycles back
void dsp563xx_device::drc_code_written(offs_t address)
{
	address &= 0xffffff;
	if(m_drc_compiled[address] && !m_drc_modified[address]) {
		m_drc_modified[address] = true;
		m_core->m_drc_flush = 1;
		drc_attention();
	}
}

// LA names a new end of a DO loop: compile it again with the end of the loop
void dsp563xx_device::drc_new_loop_end(offs_t address)
{
	m_drc_loop_ends[address & 0xffffff] = true;
	m_core->m_drc_flush = 1;
	drc_attention();
}

// X and Y writes reach code in memory that the program space shares with them
void dsp563xx_device::drc_mark_compiled(offs_t address)
{
	address &= 0xffffff;
	m_drc_compiled[address] = true;
	offs_t const page = address >> 8;
	if(m_drc_watched[page])
		return;
	m_drc_watched[page] = true;
	void *const p = space(AS_P).get_read_ptr(address);
	if(!p)
		return;
	if(space(AS_X).get_write_ptr(address) == p)
		m_x.watch(address, [this] (offs_t a) { drc_code_written(a); });
	if(space(AS_Y).get_write_ptr(address) == p)
		m_y.watch(address, [this] (offs_t a) { drc_code_written(a); });
}

void dsp563xx_device::drc_interpret(void *param)
{
	static_cast<dsp563xx_device *>(param)->drc_step();
}

void dsp563xx_device::drc_flush()
{
	using namespace uml;

	m_drcuml->reset();
	m_drc_ctx_used = 0;
	m_drc_compiled.assign(1 << 24, false);

	auto alloc = [this] (code_handle *&h, const char *name) { if(!h) h = m_drcuml->handle_alloc(name); };
	alloc(m_entry, "entry");
	alloc(m_nocode, "nocode");
	alloc(m_out_of_cycles, "out_of_cycles");
	alloc(m_interp, "interp");
	alloc(m_flush_exit, "flush_exit");

	drcuml_block &block(m_drcuml->begin_block(64));

	UML_HANDLE(block, *m_entry);
	UML_MOV(block, I0, mem(&m_core->m_pc));
	UML_HASHJMP(block, 0, I0, *m_nocode);

	// these take the program counter as the exception parameter
	auto exit_at = [&] (code_handle &h, int code) {
		UML_HANDLE(block, h);
		UML_GETEXP(block, I0);
		UML_MOV(block, mem(&m_core->m_pc), I0);
		UML_EXIT(block, code);
	};
	exit_at(*m_nocode, EXECUTE_MISSING_CODE);
	exit_at(*m_out_of_cycles, EXECUTE_OUT_OF_CYCLES);
	exit_at(*m_interp, EXECUTE_INTERPRET);
	exit_at(*m_flush_exit, EXECUTE_CONTINUE);

	block.end();
}

void dsp563xx_device::drc_compile(offs_t pc)
{
	using namespace uml;

	if(m_drc_ctx_used + DRC_MAX_SEQUENCE > DRC_CONTEXTS)
		drc_flush();

	for(;;) {
		try {
			drcuml_block &block(m_drcuml->begin_block(DRC_MAX_SEQUENCE * 96 + 16));
			offs_t cur = pc;
			code_label label = 1;
			// out-of-line stops: the label and the address to resume at
			std::vector<std::pair<code_label, offs_t>> stubs;
			for(u32 n = 0; n != DRC_MAX_SEQUENCE; n++) {
				if(n && m_drcuml->hash_exists(0, cur)) {
					UML_HASHJMP(block, 0, cur, *m_nocode);
					break;
				}
				UML_HASH(block, 0, cur);

				u32 *const op = m_p.direct(cur);
				u32 *const ext = m_p.direct(cur + 1);
				decoded d;
				if(op)
					decode_slow(d, *op);
				if(!op || m_drc_modified[cur] || (d.ex && !ext)) {
					// interpreted, then on to wherever it went
					UML_MOV(block, mem(&m_core->m_pc), cur);
					UML_CALLC(block, drc_interpret, this);
					UML_LOAD(block, I0, &m_core->m_rep, 0, SIZE_BYTE, SCALE_x1);
					UML_LOAD(block, I1, &m_core->m_wait, 0, SIZE_BYTE, SCALE_x1);
					UML_OR(block, I0, I0, I1);
					UML_LOAD(block, I1, &m_core->m_irq_fast, 0, SIZE_BYTE, SCALE_x1);
					UML_OR(block, I0, I0, I1);
					UML_OR(block, I0, I0, mem(&m_core->m_drc_flush));
					block.append().exit(COND_NZ, EXECUTE_CONTINUE);
					UML_MOV(block, I0, mem(&m_core->m_pc));
					UML_CMP(block, mem(&m_core->m_icount), mem(&m_core->m_drc_icount_floor));
					block.append().exit(COND_LE, EXECUTE_OUT_OF_CYCLES);
					UML_HASHJMP(block, 0, I0, *m_nocode);
					if(op)
						drc_mark_compiled(cur);
					break;
				}
				u32 const opcode = *op;
				u32 const len = d.ex ? 2 : 1;
				offs_t const next = (cur + len) & 0xffffff;
				u8 const props = d.props;
				drc_mark_compiled(cur);
				insn_ctx &ctx = m_drc_ctx[m_drc_ctx_used++];
				ctx.cpu = this;
				ctx.opcode = opcode;
				ctx.exv = d.ex ? (*ext & 0xffffff) : 0;
				if(d.ex) {
					drc_mark_compiled(cur + 1);
					// an extension word that changes is a variable: read it each time
					if(m_drc_modified[(cur + 1) & 0xffffff]) {
						UML_LOAD(block, I0, ext, 0, SIZE_DWORD, SCALE_x4);
						UML_AND(block, I0, I0, 0xffffff);
						UML_STORE(block, &ctx.exv, 0, I0, SIZE_DWORD, SCALE_x4);
					}
				}

				// the body, then the cycle count and the change of flow; at the end of an
				// active DO loop, loop_end() has set m_core->m_npc first
				auto body = [&] (bool looping, code_label done) {
					if(props & PROP_PC)
						UML_MOV(block, mem(&m_core->m_pc), cur);
					// the interpreter takes a repeated instruction's address from m_core->m_npc
					if((props & (PROP_NPC | PROP_REP)) && !looping)
						UML_MOV(block, mem(&m_core->m_npc), next);
					if(props & PROP_SKIP)
						UML_STORE(block, &m_core->m_skip, 0, 0, SIZE_BYTE, SCALE_x1);
					if(d.first)
						UML_CALLC(block, d.first, &ctx);
					if(d.ipar) {
						code_label const skip = label++;
						if(props & PROP_SKIP) {
							UML_LOAD(block, I0, &m_core->m_skip, 0, SIZE_BYTE, SCALE_x1);
							UML_CMP(block, I0, 0);
							UML_JMPc(block, COND_NE, skip);
						}
						UML_CALLC(block, d.ipar, &ctx);
						UML_LABEL(block, skip);
					}
					if(d.post)
						UML_CALLC(block, d.post, &ctx);

					UML_SUB(block, mem(&m_core->m_icount), mem(&m_core->m_icount), 1);
					bool const flow = looping || (props & PROP_NPC);
					if(!flow && !(props & (PROP_REP | PROP_WAIT | PROP_MR))) {
						// out of cycles, or something asked for a stop
						code_label const stop = label++;
						UML_CMP(block, mem(&m_core->m_icount), mem(&m_core->m_drc_icount_floor));
						UML_JMPc(block, COND_LE, stop);
						stubs.emplace_back(stop, next);
						return;
					}

					UML_MOV(block, I0, flow ? mem(&m_core->m_npc) : uml::parameter(u64(next)));
					UML_MOV(block, mem(&m_core->m_pc), I0);
					if(props & (PROP_REP | PROP_WAIT)) {
						// REP and WAIT are the interpreter's
						UML_LOAD(block, I1, &m_core->m_rep, 0, SIZE_BYTE, SCALE_x1);
						UML_LOAD(block, I2, &m_core->m_wait, 0, SIZE_BYTE, SCALE_x1);
						UML_OR(block, I1, I1, I2);
						block.append().exit(COND_NZ, EXECUTE_INTERPRET);
					}
					// a new interrupt mask: drc_run checks for interrupts
					if(props & PROP_MR)
						UML_EXIT(block, EXECUTE_CONTINUE);
					UML_CMP(block, mem(&m_core->m_icount), mem(&m_core->m_drc_icount_floor));
					block.append().exit(COND_LE, EXECUTE_OUT_OF_CYCLES);
					if(flow) {
						UML_CMP(block, I0, next);
						UML_JMPc(block, COND_E, done);
						UML_HASHJMP(block, 0, I0, *m_nocode);
					}
				};

				code_label const done = label++;
				if(m_drc_loop_ends[cur] || (d.ex && m_drc_loop_ends[(cur + 1) & 0xffffff])) {
					// LA names this instruction: the end of a DO loop when LF is set
					code_label const plain = label++;
					code_label const at_end = label++;
					UML_CMP(block, mem(&m_core->m_la), cur);
					UML_JMPc(block, COND_E, at_end);
					if(d.ex) {
						UML_CMP(block, mem(&m_core->m_la), (cur + 1) & 0xffffff);
						UML_JMPc(block, COND_E, at_end);
					}
					UML_JMP(block, plain);
					UML_LABEL(block, at_end);
					UML_LOAD(block, I0, &m_core->m_mr, 0, SIZE_BYTE, SCALE_x1);
					UML_TEST(block, I0, MR_LF);
					UML_JMPc(block, COND_Z, plain);
					UML_MOV(block, mem(&m_core->m_npc), next);
					UML_CALLC(block, drc_loop_end, this);
					body(true, done);
					UML_LABEL(block, plain);
				}
				body(false, done);
				UML_LABEL(block, done);

				cur = next;
				if(n == DRC_MAX_SEQUENCE - 1)
					UML_HASHJMP(block, 0, cur, *m_nocode);
			}
			for(auto const &[stop, at] : stubs) {
				UML_LABEL(block, stop);
				UML_MOV(block, mem(&m_core->m_pc), at);
				UML_EXIT(block, EXECUTE_OUT_OF_CYCLES);
			}
			block.end();
			return;
		} catch(drcuml_block::abort_compilation &) {
			drc_flush();
		}
	}
}

void dsp563xx_device::drc_run()
{
	bool interpret = false;
	m_drc_running = true;
	while(m_core->m_icount > 0) {
		m_core->m_drc_icount_floor = 0;
		if(m_core->m_drc_flush) {
			drc_flush();
			m_core->m_drc_flush = 0;
		}
		// compiled code leaves interrupts to here
		if((m_core->m_irq_pending[0] || m_core->m_irq_pending[1]) && !m_core->m_rep && !m_core->m_irq_fast && !interpret)
			irq_check();
		if(interpret || m_core->m_rep || m_core->m_irq_fast || m_core->m_wait) {
			interpret = false;
			bool const more = drc_step();
			if(!more)
				break;
			continue;
		}
		switch(m_drcuml->execute(*m_entry)) {
		case EXECUTE_MISSING_CODE:
			drc_compile(m_core->m_pc);
			break;
		case EXECUTE_INTERPRET:
			interpret = true;
			break;
		}
	}
	m_core->m_drc_icount_floor = 0;
	m_drc_running = false;
}
