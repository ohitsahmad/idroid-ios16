#pragma once
#include <cstdint>
#include <ucontext.h>

namespace idroid {

// At the base of every guest thread's 256 KiB-aligned alternate signal stack.
struct ThreadHost {
  static constexpr uint64_t kMagic = 0x524f4944;  // "DIOR"
  static constexpr uint64_t kStackSize = 0x40000;
  uint64_t magic;
  uint64_t host_x18;
  uint64_t tsd;        // guest thread pointer (TPIDRRO_EL0 as the guest sees it)
  uint32_t thread_port;
  uint32_t reply_port;
  uint64_t guest_tid;
  int32_t host_tid;
  int32_t in_handler;
  uint64_t host_tpidr;  // offset 48: bionic's TLS (entry.S)
};
static_assert(__builtin_offsetof(ThreadHost, host_tpidr) == 48);

// Sets up the calling host thread to run guest code: alternate stack with its
// ThreadHost, pointer-authentication keys off. Returns the block.
ThreadHost* thread_prepare();
// The calling thread is about to end (pthread_exit follows): its block may be reused once
// it is gone.
void thread_retire();
void threads_retired_reset();  // in a forked child
ThreadHost* current_thread();  // valid inside the signal handler

// Installs the signal handlers (process-wide) and the seccomp filter that traps every
// `svc` issued from the guest range (inherited by new threads and forks).
void install_signal_handlers();
// --probe ADDR[:HITS[:REG:OFF[:OFF2]]] (hex address and offsets): log the registers when guest code reaches ADDR (in the programs
// --only names, or all). probes_arm() plants them once the image is mapped.
void probe_add(uint64_t addr, int hits, int reg = -1, int64_t off = 0, int64_t off2 = INT64_MIN);
void probes_arm();
void poke_add(uint64_t addr, uint32_t insn);
void probes_enable(bool on);
extern uint32_t g_probe_after;
void probe_tick();  // every trap: arms the probes at the program's 2000th
void install_seccomp();

}  // namespace idroid

// regs: x0..x7, sp, pc, x18
extern "C" void idroid_enter_guest_regs(const uint64_t* regs) __attribute__((noreturn));
