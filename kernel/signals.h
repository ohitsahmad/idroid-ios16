#pragma once
#include <cstdint>
#include <pthread.h>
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
  ucontext_t* in_call;  // the guest's registers while the thread is in a system call, else null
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

// kill -PWR PID from outside: every thread of the process logs where its guest code is
// (the program counter and the frames' return addresses; in a system call, the call's).
// For a system that has stopped doing something: what each thread waits in.
inline constexpr int kDumpSignal = 30;  // SIGPWR, which no guest signal maps to

// pthread_create for every thread of the kernel's: it starts with kDumpSignal blocked (a
// thread that will run guest code takes it in thread_prepare).
int create_host_thread(pthread_t* t, const pthread_attr_t* attr, void* (*main)(void*), void* arg);

// Installs the signal handlers (process-wide) and the seccomp filter that traps every
// `svc` issued from the guest range (inherited by new threads and forks).
void install_signal_handlers();
// --probe ADDR[:HITS[:REG:OFF[:OFF2]]] (hex address and offsets): log the registers when guest code reaches ADDR (in the programs
// --only names, or all). probes_arm() plants them once the image is mapped.
// Logs the return addresses of the guest frames from the frame record at fp outwards.
void log_guest_frames(uint64_t fp);
// Logs the reasons the process's libraries left for the crash reporter (their __crash_info).
void log_crash_messages();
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
