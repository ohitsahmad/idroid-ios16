// SPDX-License-Identifier: GPL-3.0-or-later

// Guest processes: one host process each. The process table lives in the shared arena;
// guest pids are this kernel's own (launchd is 1), mapped to host pids.
#pragma once
#include <cstddef>
#include <cstdint>

#include <atomic>

#include "trap.h"

namespace idroid::proc {

// Sets up the process table with the first process (pid 1, task 0).
void init_first(int32_t pid);
int32_t self_pid();

// A kernel object shared by every process, created in the first one (names are fixed in
// proc.cpp: "personas").
void* shared_slot(const char* name, size_t size);

// EVFILT_PROC: a shared word bumped (and futex-woken) on every exec, fork and exit, and a
// process's counters. False if there is no such process.
std::atomic<uint32_t>* events_word();
bool event_state(int32_t pid, uint32_t* execs, uint32_t* forks, bool* exited, int32_t* status);

// Replaces this process's guest image with `path` and enters it (dyld). The strings are
// copied before the old image goes. Used by the first process, posix_spawn's child and
// execve.
[[noreturn]] void exec_image(const char* path, const char* const* argv, const char* const* envp);

// The guest process is ending (exit or a fatal signal): release its kernel objects.
void on_exit(int status);

trap::Sys posix_spawn(trap::Ctx& c, const uint64_t* a);
trap::Sys execve(trap::Ctx& c, const uint64_t* a);
trap::Sys fork();
trap::Sys wait4(trap::Ctx& c, const uint64_t* a);
trap::Sys kill(trap::Ctx& c, const uint64_t* a);
trap::Sys getppid();
// The guest path of a process's executable (false: no such process).
bool path_of(int32_t pid, char* out, size_t cap);
int32_t ppid_of(int32_t pid);
// iDroid currently runs all guest processes in launchd's process group.
inline constexpr int32_t kProcessGroup = 1;
// The task index of a live process (-1: none or exited).
void set_dyld_info(uint64_t addr, uint64_t len);
bool get_dyld_info(int32_t pid, uint64_t* addr, uint64_t* len);
int task_of_pid(int32_t pid);  // -1: no such process
int32_t host_pid_of(int32_t pid);  // -1: no such process
// Finds children of this process that died without saying so (see proc.cpp). Returns
// whether it has children that run.
bool poll_children();
// The guest pids of the processes that run (up to cap). Returns how many.
int guest_pids(int32_t* out, int cap);
// Diagnostic (a boot sample reads it): the receive a process is blocked on, and how many
// messages it has received.
struct Activity {
  uint32_t wait_port;
  uint32_t recvs;
  uint32_t last_mig;  // the MIG routine id of its last kernel call
  uint32_t last_sys;  // the BSD call number of its last kernel call
  uint32_t last_trap; // the Mach trap number of its last kernel call
  uint32_t rcv_name;  // the receive port or set its last mach_msg asked on
  uint64_t rcv_options;
  // The threads blocked in a receive right now: tid and the port or set each waits on.
  int blocked;
  uint32_t blocked_tid[8];
  uint32_t blocked_port[8];
  // The last eight MIG routine ids it called, oldest first: what a program that stopped
  // did just before it stopped.
  uint32_t mig_hist[8];
};
void note_recv_wait(uint32_t port_name);
void note_recv_done();
void note_mig(uint32_t id);
// A dump that takes no lock and reads only the atomics: for a boot that has stopped logging,
// where the thing that stopped it may be holding the table's lock.
void dump_frozen_state(const char* why);
// What thread `tid` is doing right now, for a log line that wants to name a lock's holder: "alive
// as SpringBoard in tgid 24 (S, parked on the ipc lock)" or "is gone". Reads /proc only.
void park_note(uint32_t tid, char* out, size_t n);
// Where a thread is parked, as numbers rather than prose: its syscall number and first argument,
// which for a futex is the address it waits on. The ulock line uses it to follow one level of a
// lock chain: this thread waits for an owner, and the owner may be parked on a lock of its own.
bool park_addr(uint32_t tid, long* nr, uint64_t* a0);
void note_syscall(uint32_t nr);
void note_trap(uint32_t nr);
// The receive a process last asked for (name and options), recorded at entry: a process
// parked in mach_msg keeps its last request even after the call returns.
void note_recv_request(uint32_t name, uint64_t options);
// Any other kernel wait a thread parks in (a semaphore, for instance): same table as a
// receive, tagged so the sample can tell them apart.
void note_blocked(uint32_t tag);
void note_unblocked();
bool activity_of_pid(int32_t pid, Activity* out);
// The host pids of the guest processes that run (up to cap). Returns how many.
int host_pids(int32_t* out, int cap);
// The process table's own lock, for a frozen dump: its word holds the owner's thread id.
uint64_t table_lock_addr();
uint32_t table_lock_owner();

// This process's credentials (XNU keeps them per process, across fork and exec).
struct Cred {
  uint32_t ruid, euid, svuid, rgid, egid, svgid;
};
// The calling thread's: the process's, unless the thread has assumed another identity
// (settid, pthread_setugid_np), which then is what it acts as.
Cred& cred();
inline constexpr uint32_t kAuthIdNone = UINT32_MAX - 100;  // Darwin KAUTH_UID_NONE / KAUTH_GID_NONE
// settid: the calling thread takes uid/gid as its identity, or goes back to the
// process's when uid is kAuthIdNone. Returns 0 or a Darwin errno.
int assume_identity(uint32_t uid, uint32_t gid);
// --guest-env KEY=VALUE: added to the environment of every program spawned or exec'd
// (debugging: OS_ACTIVITY_DT_MODE=1 sends os_log to stderr, which the trap log shows).
extern const char* g_guest_env[16];
extern int g_nguest_env;
// --refresh HZ, as the variable Core Animation reads its display's beat from (null: none):
// added to the environment of every program.
extern const char* g_panel_env;
// The persona a process runs in (kNoPersona: none, or no such process).
inline constexpr uint32_t kNoPersona = 0xffffffffu;
uint32_t persona_of_pid(int32_t pid);
// Whether a sandbox profile has been applied to a process (at spawn, or by itself).
void set_sandboxed();
bool sandboxed(int32_t pid);
// The sandbox data container path of a process (empty if uncontainerized).
void set_container(int32_t pid, const char* path);
bool container_of_pid(int32_t pid, char* out, size_t cap);
// Another process's credentials (false: no such process).
bool cred_of_pid(int32_t pid, Cred* out);
// What sysctl's KERN_PROC_PID reports of a process, read at once (false: no such process).
// An exited one stays in the table until its parent reaps it.
struct Info {
  char comm[17];  // the executable's name (p_comm)
  int32_t ppid;
  Cred cred;
  bool exited;
};
bool info_of_pid(int32_t pid, Info* out);
// The same without the process table's lock, for callers that already hold the IPC lock: taking
// the table's lock under the IPC lock and the IPC lock under the table's is a cycle, and a
// frozen boot showed exactly that (a launchd thread holding each, parked on the other). The
// fields read here are ones a live process does not rewrite, so a name read this way is at worst
// one instant old, which is all a log line needs.
bool info_of_pid_nolock(int32_t pid, Info* out);
trap::Sys suspend_resume(int32_t pid, bool suspend);
// task_suspend/task_resume on a task port (MIG), by task index.
int task_suspend_resume(int task, bool suspend);

int darwin_signal_to_linux(int sig);
int linux_signal_to_darwin(int sig);

}  // namespace idroid::proc
