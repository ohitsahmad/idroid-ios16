// SPDX-License-Identifier: GPL-3.0-or-later

#include "proc.h"

#include "battery.h"
#include "gpu.h"
#include "hostlink.h"
#include "iokit.h"
#include "iosurface.h"

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <cstring>

#include "commpage.h"
#include "darwin.h"
#include "ipc.h"
#include "kevent.h"
#include "loader.h"
#include "log.h"
#include "path.h"
#include "shm.h"
#include "signals.h"
#include "threads.h"
#include "vm.h"

namespace idroid {
extern char g_exe_path[1024];
}

namespace idroid::proc {
const char* g_guest_env[16];
int g_nguest_env = 0;
const char* g_panel_env = nullptr;
namespace {

namespace d = idroid::darwin;
constexpr int kMaxProcs = 512;

pid_t fork_guest() {
  battery::before_fork();
  hostlink::battery_before_fork();
  pid_t child = ::fork();
  const int saved_errno = errno;
  hostlink::battery_after_fork(child == 0);
  battery::after_fork(child == 0);
  errno = saved_errno;
  return child;
}

struct Proc {
  bool used;
  bool exited;
  int32_t pid;
  int32_t ppid;
  int32_t host_pid;
  int32_t task;
  uint64_t dyld_info_addr, dyld_info_size;
  int32_t status;
  int32_t suspend_count;          // > 0: held before entering guest code
  std::atomic<uint32_t> suspend_seq;
  std::atomic<uint32_t> wait_port;  // the receive this process last blocked on (0: none)
  std::atomic<uint32_t> recvs;      // messages it has received (progress, for a boot sample)
  std::atomic<uint32_t> last_mig;   // the MIG routine id of its last kernel call
  std::atomic<uint32_t> mig_hist[8];  // the last eight MIG routine ids, a ring
  std::atomic<uint32_t> mig_at;       // how many MIG calls it has made
  std::atomic<uint32_t> last_sys;   // the BSD call number of its last kernel call
  std::atomic<uint32_t> last_trap;  // the Mach trap number of its last kernel call
  std::atomic<uint32_t> rcv_name;   // the receive port or set its last mach_msg asked on
  std::atomic<uint64_t> rcv_options;
  // Every thread of this process blocked in a receive right now: its Linux tid and the guest
  // port or set it waits on. A process's "last receive" is whichever thread called most
  // recently, which is not necessarily the thread that is parked.
  std::atomic<uint32_t> blocked_tid[16];
  std::atomic<uint32_t> blocked_port[16];
  uint32_t execs;                 // EVFILT_PROC: images entered (NOTE_EXEC)
  uint32_t forks;                 // children created (NOTE_FORK)
  char path[256];
  char comm[17];                  // the executable's name (p_comm, MAXCOMLEN), from its full path
  Cred cred;                      // inherited by spawned children
  uint32_t persona;               // kNoPersona, or the persona it was spawned into (inherited)
  bool task_gone;                 // its task (port space) has been destroyed
  bool sandboxed;                 // a sandbox profile was applied to it (inherited); see set_sandboxed
  char container[512];            // sandbox data container path, if containerized
};

struct Table {
  shm::Lock lock;
  std::atomic<uint32_t> events;  // bumped on every exec, fork and exit (EVFILT_PROC)
  void* slots[8];                // shared kernel objects other modules keep (by name below)
  int32_t next_pid;
  Proc procs[kMaxProcs];  // a slot stays taken until the process is reaped
};

Table* g;
int g_self = 0;  // slot (== task) of this process

Proc& self() { return g->procs[g_self]; }

// p_comm as XNU sets it at exec: the last component of the full path, before `path` may
// cut it off.
void set_comm(Proc& p, const char* full_path) {
  const char* base = strrchr(full_path, '/');
  snprintf(p.comm, sizeof p.comm, "%s", base ? base + 1 : full_path);
}

// An exec of a running process (not a spawned child's first image): NOTE_EXEC.
void note_exec() {
  {
    shm::Hold h(g->lock);
    self().execs++;
  }
  shm::wake_all(&g->events);
}

Proc* by_pid(int32_t pid) {
  for (auto& p : g->procs)
    if (p.used && p.pid == pid) return &p;
  return nullptr;
}

// posix_spawn's persona attributes (_posix_spawn_persona_info: id, flags, uid, gid): the
// process enters the persona, with the ids the flags name (POSIX_SPAWN_PERSONA_UID/GID).
void adopt_persona(Proc& p, const uint32_t* info) {
  p.persona = info[0];
  if (info[1] & 0x10000) p.cred.ruid = p.cred.euid = p.cred.svuid = info[2];
  if (info[1] & 0x20000) p.cred.rgid = p.cred.egid = p.cred.svgid = info[3];
}

Proc* by_host_pid(int32_t hp) {
  for (auto& p : g->procs)
    if (p.used && p.host_pid == hp) return &p;
  return nullptr;
}

// Copies a NULL-terminated guest string array into the host heap.
// True when --only names this program (or is not given).
bool only_matches(const char* gpath) {
  if (!g_log_only[0]) return true;
  const char* base = strrchr(gpath, '/');
  base = base ? base + 1 : gpath;
  size_t n = strlen(base);
  for (const char* p = g_log_only; *p;) {
    const char* e = strchr(p, ',');
    size_t len = e ? static_cast<size_t>(e - p) : strlen(p);
    if (len == n && strncmp(p, base, n) == 0) return true;
    p += len + (e ? 1 : 0);
  }
  return false;
}

// The strings added to a program's environment, into `out` (room for 18): the --guest-env
// ones, or none of them when --only names other programs (some daemons do not survive a
// changed environment), the compositor's (below) and the panel's, which every program gets.
// Returns how many.
int guest_env(const char* gpath, const char** out) {
  int n = 0;
  if (only_matches(gpath)) {
    for (int i = 0; i < g_nguest_env; ++i) {
      // A later --guest-env of the same name replaces this one (ikernel.args, which follows
      // the app's options, overrides them): a guest's getenv finds the first of a name.
      const char* eq = strchr(g_guest_env[i], '=');
      size_t len = eq ? static_cast<size_t>(eq - g_guest_env[i]) + 1 : strlen(g_guest_env[i]) + 1;
      bool replaced = false;
      for (int j = i + 1; j < g_nguest_env && !replaced; ++j)
        replaced = strncmp(g_guest_env[i], g_guest_env[j], len) == 0;
      if (!replaced) out[n++] = g_guest_env[i];
    }
    // Where the cache's compositor could not be put back - no GPU host at all, or a cache
    // neither table matches - the whole guest draws the way the CPU path must: asynchronous
    // rendering there is what aborts backboardd on Home-from-app, so it renders
    // synchronously (upstream's cpuDisplay passes the same for its CPU path).
    //
    // Where a host is present and only the window server is kept off the accelerator
    // (--gpu-not backboardd), it is the window server alone that draws on the processor: the
    // flag follows the program's own accelerator, not the cache's state. Every other program
    // still has a Metal device and keeps the renderer it was built for; giving them the CPU
    // path's flag instead is what SpringBoard died of in the run that applied it to everyone
    // (fifteen pids, SIGSEGV within a couple of thousand kernel calls).
    //
    // A --guest-env of the same name still wins.
    static const char kSync[] = "CA_DISABLE_ASYNCHRONOUS=1";
    static const char kName[] = "CA_DISABLE_ASYNCHRONOUS=";
    bool named = false;
    for (int i = 0; i < g_nguest_env && !named; ++i)
      named = strncmp(g_guest_env[i], kName, sizeof kName - 1) == 0;
    const char* base = strrchr(gpath, '/');
    base = base ? base + 1 : gpath;
    bool whole_guest_on_the_cpu = loader::metal_compositor() == loader::kCompositorUnknown;
    bool this_program_on_the_cpu = gpu::present() && gpu::kept_from(base);
    if (!named && (whole_guest_on_the_cpu || this_program_on_the_cpu)) {
      out[n++] = kSync;
      // Said once per program that matters, so a log answers what it was given instead of
      // leaving it to be inferred from how the program behaved.
      if (!strcmp(base, "backboardd") || !strcmp(base, "SpringBoard"))
        logf("ikernel: %s draws synchronously: CA_DISABLE_ASYNCHRONOUS=1", base);
    }
  }
  if (g_panel_env) out[n++] = g_panel_env;
  return n;
}

// `extra`: strings appended to the copy (--guest-env, for every program's environment).
char** copy_strings(uint64_t arr, const char* const* extra = nullptr, int nextra = 0) {
  const uint64_t* v = reinterpret_cast<const uint64_t*>(arr);
  size_t n = 0;
  while (v && v[n]) ++n;
  char** r = static_cast<char**>(calloc(n + nextra + 1, sizeof(char*)));
  for (size_t i = 0; i < n; ++i) r[i] = strdup(reinterpret_cast<const char*>(v[i]));
  for (int i = 0; i < nextra; ++i) r[n + i] = strdup(extra[i]);
  return r;
}

const int kSigMap[][2] = {  // Darwin, Linux (those that differ)
    {7, 0} /*SIGEMT*/, {10, SIGBUS}, {12, SIGSYS}, {16, SIGURG}, {17, SIGSTOP}, {18, SIGTSTP},
    {19, SIGCONT}, {20, SIGCHLD}, {23, SIGIO}, {29, 0} /*SIGINFO*/, {30, SIGUSR1}, {31, SIGUSR2},
    {21, SIGTTIN}, {22, SIGTTOU}, {24, SIGXCPU}, {25, SIGXFSZ}, {26, SIGVTALRM}, {27, SIGPROF},
    {28, SIGWINCH}};

int wait_status_to_darwin(int st) {
  if (WIFSIGNALED(st)) return (st & ~0x7f) | (linux_signal_to_darwin(WTERMSIG(st)) & 0x7f);
  if (WIFSTOPPED(st)) return (linux_signal_to_darwin(WSTOPSIG(st)) << 8) | 0x7f;
  return st;
}

}  // namespace

int darwin_signal_to_linux(int sig) {
  for (auto& m : kSigMap)
    if (m[0] == sig) return m[1];
  return sig;
}

int linux_signal_to_darwin(int sig) {
  for (auto& m : kSigMap)
    if (m[1] == sig && m[1]) return m[0];
  return sig;
}

namespace {
const char* const kSlotNames[8] = {"personas", "fileports"};
}

void* shared_slot(const char* name, size_t size) {
  for (int i = 0; i < 8; ++i)
    if (kSlotNames[i] && strcmp(kSlotNames[i], name) == 0) {
      // Made by the first process (before any fork), so every process has the same pointer.
      if (!g->slots[i]) g->slots[i] = shm::alloc(size);
      return g->slots[i];
    }
  return nullptr;
}

void init_first(int32_t pid) {
  g = shm::make<Table>();
  g->next_pid = pid + 1;
  shared_slot("personas", 32 * 1024);
  shared_slot("fileports", 64 * 1024);
  Proc& p = g->procs[0];
  p.used = true;
  p.pid = pid;
  p.ppid = 0;
  p.host_pid = getpid();
  p.task = 0;
  p.persona = kNoPersona;
  g_self = 0;
}

int32_t self_pid() { return self().pid; }

std::atomic<uint32_t>* events_word() { return g ? &g->events : nullptr; }

bool event_state(int32_t pid, uint32_t* execs, uint32_t* forks, bool* exited, int32_t* status) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p) return false;
  *execs = p->execs;
  *forks = p->forks;
  *exited = p->exited;
  *status = p->status;
  return true;
}

void set_dyld_info(uint64_t addr, uint64_t len) {
  shm::Hold h(g->lock);
  self().dyld_info_addr = addr;
  self().dyld_info_size = len;
}

bool get_dyld_info(int32_t pid, uint64_t* addr, uint64_t* len) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p || p->exited || !p->dyld_info_addr) return false;
  *addr = p->dyld_info_addr;
  *len = p->dyld_info_size;
  return true;
}

int task_of_pid(int32_t pid) {
  Proc* p = by_pid(pid);
  return p && !p->exited ? p->task : -1;
}

void exec_image(const char* path_in, const char* const* argv_in, const char* const* envp_in) {
  // Copy everything that may live in the old image first.
  char path_buf[1024];
  snprintf(path_buf, sizeof path_buf, "%s", path_in);
  int argc = 0, nenv = 0;
  while (argv_in && argv_in[argc]) ++argc;
  while (envp_in && envp_in[nenv]) ++nenv;
  char** argv = static_cast<char**>(calloc(argc + 1, sizeof(char*)));
  char** envp = static_cast<char**>(calloc(nenv + 1, sizeof(char*)));
  for (int i = 0; i < argc; ++i) argv[i] = strdup(argv_in[i]);
  for (int i = 0; i < nenv; ++i) envp[i] = strdup(envp_in[i]);

  snprintf(g_exe_path, 1024, "%s", path_buf);
  snprintf(self().path, sizeof self().path, "%s", path_buf);
  set_comm(self(), path_buf);
  {
    // The host thread name shows the guest program in ps/top (15 characters).
    const char* base = strrchr(path_buf, '/');
    prctl(PR_SET_NAME, base ? base + 1 : path_buf, 0, 0, 0);
    log_program(base ? base + 1 : path_buf);
  }

  ILOG(kLoad, "exec %s: fd0 %s", path_buf, fcntl(0, F_GETFD) >= 0 ? "open" : "closed");
  {
    // -e IDROID_GUEST_STDERR=A,B: these programs' stderr is the kernel's log, so a daemon's own
    // os_log (with OS_ACTIVITY_DT_MODE=1) is in the boot log rather than thrown away.
    const char* want = nullptr;
    for (int i = 0; i < g_nguest_env; ++i)
      if (strncmp(g_guest_env[i], "IDROID_GUEST_STDERR=", 20) == 0) want = g_guest_env[i] + 20;
    const char* base = strrchr(path_buf, '/');
    const char* name = base ? base + 1 : path_buf;
    for (const char* p = want; p && *p;) {
      const char* comma = strchr(p, ',');
      size_t n = comma ? static_cast<size_t>(comma - p) : strlen(p);
      if (n && strlen(name) == n && strncmp(p, name, n) == 0) {
        dup3(kLogFd, 1, 0);
        dup3(kLogFd, 2, 0);
        logf("ikernel: %s writes its stderr to this log", name);
        // Prove it rather than intend it: say what fd 2 now is, and write one line through the
        // guest's own fd 2, so a log with no line from this program is a fact about the program.
        {
          struct stat fd2_st, log_st;
          const bool fd2_ok = fstat(2, &fd2_st) == 0;
          const bool log_ok = fstat(kLogFd, &log_st) == 0;
          logf("ikernel: %s fd2 is dev %llu ino %llu, log fd is dev %llu ino %llu: %s", name,
               fd2_ok ? static_cast<unsigned long long>(fd2_st.st_dev) : 0ULL,
               fd2_ok ? static_cast<unsigned long long>(fd2_st.st_ino) : 0ULL,
               log_ok ? static_cast<unsigned long long>(log_st.st_dev) : 0ULL,
               log_ok ? static_cast<unsigned long long>(log_st.st_ino) : 0ULL,
               fd2_ok && log_ok && fd2_st.st_dev == log_st.st_dev && fd2_st.st_ino == log_st.st_ino ? "same file" : "DIFFERENT");
          static const char probe[] = "ikernel: fd2 probe: this line was written through the guest's own fd 2\n";
          const ssize_t wrote = write(2, probe, sizeof probe - 1);
          logf("ikernel: %s fd2 probe write returned %zd", name, wrote);
        }
        break;
      }
      p = comma ? comma + 1 : nullptr;
    }
  }
  iosurface::reset();
  gpu::reset();
  loader::reset_and_map_shared_cache("/System/Cryptexes/OS/System/Library/Caches/com.apple.dyld");
  commpage::install();
  loader::Image exe;
  if (int e = loader::map_executable(path_buf, &exe)) {
    logf("ikernel: cannot load %s: errno %d", path_buf, e);
    on_exit(127 << 8);
    _exit(127);
  }
  // The Sandbox policy puts a program into a sandbox as it is entered when its signature
  // names a profile, or when it is an app (those run in containers). "temporary-sandbox"
  // is the profile of daemons that have none of their own yet: it restricts nothing, and
  // such a process does not count as sandboxed (LaunchServices lets it map its database).
  static const char* const kProfileKeys[] = {"com.apple.private.sandbox.profile:embedded",
                                             "com.apple.private.sandbox.profile", "seatbelt-profiles"};
  bool profile = strstr(path_buf, "/var/containers/Bundle/Application/") != nullptr;
  char value[128];
  for (const char* key : kProfileKeys)
    if (trap::entitlement(path_buf, key, value, sizeof value) && strcmp(value, "temporary-sandbox")) profile = true;
  if (trap::entitlement(path_buf, "com.apple.private.security.container-required", value, sizeof value)) profile = true;
  if (profile) set_sandboxed();
  probes_enable(only_matches(path_buf));
  ThreadHost* th = current_thread();
  if (!th) th = thread_prepare();
  th->host_tid = static_cast<int32_t>(gettid());
  th->thread_port = ipc::kobject_port(mig::Kobj::kThread, 0);
  th->reply_port = 0;
  // An execve's call does not return to the old image: the thread is in no call.
  th->in_call = nullptr;
  th->call_state = 0;
  th->suspend_count = 0;
  th->stopped = 0;

  uint64_t lo, hi;
  uint64_t sp = loader::build_stack(exe, path_buf, argc, argv, envp, &lo, &hi, th->thread_port);
  loader::Image dyld;
  if (int e = loader::map_dylinker("/usr/lib/dyld", &dyld)) fatal("cannot load dyld: errno %d", e);
  set_dyld_info(dyld.all_image_info, dyld.all_image_info_size);

  // posix_spawn with START_SUSPENDED: hold until task_resume/pid_resume.
  while (true) {
    uint32_t seq = self().suspend_seq.load();
    if (__atomic_load_n(&self().suspend_count, __ATOMIC_ACQUIRE) <= 0) break;
    shm::wait(&self().suspend_seq, seq, -1);
  }

  ILOG(kLoad, "exec %s: dyld %#llx sp %#llx", path_buf, (unsigned long long)dyld.entry,
       (unsigned long long)sp);
  threads::GuestRegs r{};
  r.pc = dyld.entry;
  r.sp = sp;
  idroid_enter_guest_regs(&r.x[0]);
}

void on_exit(int status) {
  if (!g) return;
  if (self().pid == 1 || log_on(Log::kLoad))
    logf("ikernel: pid %d (%s) exits, status %#x", self().pid, self().path, status);
  // A daemon that exits status 1 and says nothing of its own leaves only its last kernel calls:
  // the ring is already kept, so an exit with a failure status prints it.
  if (status != 0) {
    Proc& p = self();
    const uint32_t made = p.mig_at.load(std::memory_order_relaxed);
    char hist[256];
    int at = 0;
    for (uint32_t k = 0; k < 8 && k < made; ++k) {
      const uint32_t id = p.mig_hist[(made - 1 - k) % 8].load(std::memory_order_relaxed);
      at += snprintf(hist + at, sizeof hist - at, "%s%s", k ? " <- " : "", mig::name_of_routine(id));
      if (at >= static_cast<int>(sizeof hist) - 40) break;
    }
    logf("ikernel: pid %d (%s) exits status %#x after %u kernel calls, last first: %s; last syscall %s", p.pid,
         p.comm, status, made, at ? hist : "none", trap::bsd_name(static_cast<int>(p.last_sys.load())));
  }
  {
    shm::Hold h(g->lock);
    self().status = status;
    self().exited = true;  // its task slot may be reused; the entry waits for the reaper
  }
  shm::wake_all(&g->events);
  ipc::task_destroy(self().task);
  self().task_gone = true;
}

// A process that is killed (SIGKILL from another guest, from Android, a crash inside the
// kernel) never gets to say so. Its parent finds out here: called from time to time in
// every process that has children, it marks those that have died exited (EVFILT_PROC
// then tells the guest, which reaps them) and ends their tasks. Returns whether this
// process has children that run.
bool poll_children() {
  struct Child { int slot; pid_t host; };
  static thread_local Child kids[kMaxProcs];
  int n = 0;
  {
    shm::Hold h(g->lock);
    for (int k = 0; k < kMaxProcs; ++k) {
      Proc& p = g->procs[k];
      if (!p.used || p.exited || p.ppid != self().pid || p.host_pid <= 0) continue;
      kids[n++] = {k, p.host_pid};
    }
  }
  bool running = false;
  for (int i = 0; i < n; ++i) {
    siginfo_t si{};
    // WNOWAIT: the guest's wait4 collects it.
    if (waitid(P_PID, static_cast<id_t>(kids[i].host), &si, WEXITED | WNOHANG | WNOWAIT) != 0 || si.si_pid == 0) {
      running = true;
      continue;
    }
    int task = -1;
    {
      shm::Hold h(g->lock);
      Proc& p = g->procs[kids[i].slot];
      if (!p.used || p.exited || p.host_pid != kids[i].host) continue;  // said so itself meanwhile
      // It ended without saying so: by a signal of the host's (the guest's own faults and
      // exits are reported by the process itself).
      logf("ikernel: pid %d (%s, host %d) ended without notice: %s %d", p.pid, p.path, kids[i].host,
           si.si_code == CLD_EXITED ? "exit status" : "host signal", si.si_status);
      p.status = si.si_code == CLD_EXITED ? (si.si_status & 0xff) << 8 : linux_signal_to_darwin(si.si_status) & 0x7f;
      p.exited = true;
      if (!p.task_gone) { task = p.task; p.task_gone = true; }
    }
    if (task >= 0) ipc::task_destroy(task);
    shm::wake_all(&g->events);
  }
  return running;
}

// posix_spawn(pid_t* pid, const char* path, struct _posix_spawn_args_desc* adesc,
//             char** argv, char** envp)
trap::Sys posix_spawn(trap::Ctx& c, const uint64_t* a) {
  char hpath[path::kMax];
  const char* gpath = reinterpret_cast<const char*>(a[1]);
  if (int e = path::resolve(gpath, true, hpath)) return trap::Sys::fail(e);
  if (access(hpath, X_OK) != 0) return trap::Sys::fail(d::err(errno));

  short flags = 0;
  uint64_t fa = 0, pa = 0;
  uint32_t sigmask = 0;
  uint32_t persona[4] = {};
  bool have_persona = false;
  bool spawn_sandbox = false;
  char spawn_container[512] = {};
  if (a[2]) {
    const uint64_t* desc = reinterpret_cast<const uint64_t*>(a[2]);
    uint64_t attr = desc[1];
    fa = desc[3];
    pa = desc[5];
    if (desc[6] >= 8 && desc[7]) {
      // _posix_spawn_mac_policy_extensions: {alloc, count, {policy name[128], data, length}...}.
      // Data for the "Sandbox" policy is sandbox_spawnattrs_t: container length at +0x0c and
      // null-terminated container path at +0x50 (_sandbox_spawnattrs_setcontainer).
      const uint8_t* mx = reinterpret_cast<const uint8_t*>(desc[7]);
      int32_t count;
      memcpy(&count, mx + 4, 4);
      for (int32_t i = 0; i < count && 8 + (i + 1) * 144ull <= desc[6]; ++i) {
        const uint8_t* ent = mx + 8 + i * 144ull;
        if (!strncmp(reinterpret_cast<const char*>(ent), "Sandbox", 128)) {
          spawn_sandbox = true;
          uint64_t sdata = 0, slen = 0;
          memcpy(&sdata, ent + 128, 8);
          memcpy(&slen, ent + 136, 8);
          if (sdata && slen > 0x50 && vm::range_in_guest(sdata, 0x51)) {
            uint32_t clen = 0;
            memcpy(&clen, reinterpret_cast<const void*>(sdata + 0x0c), 4);
            if (clen > 0 && clen < sizeof(spawn_container) && 0x50ull + clen <= slen &&
                vm::range_in_guest(sdata + 0x50, clen)) {
              memcpy(spawn_container, reinterpret_cast<const void*>(sdata + 0x50), clen);
              spawn_container[clen] = 0;
            } else {
              const char* cp = reinterpret_cast<const char*>(sdata + 0x50);
              if (cp[0] == '/') {
                uint64_t maxn = slen - 0x50;
                if (maxn >= sizeof(spawn_container)) maxn = sizeof(spawn_container) - 1;
                size_t n = strnlen(cp, static_cast<size_t>(maxn));
                memcpy(spawn_container, cp, n);
                spawn_container[n] = 0;
              }
            }
          }
        }
      }
    }
    if (desc[10] >= 16 && desc[11]) {
      // _posix_spawn_persona_info: id, flags, uid, gid, ...
      memcpy(persona, reinterpret_cast<void*>(desc[11]), 16);
      have_persona = true;
      ILOG(kLoad, "posix_spawn %s: persona id %u flags %#x uid %u gid %u", gpath, persona[0], persona[1],
           persona[2], persona[3]);
    }
    if (attr) {
      memcpy(&flags, reinterpret_cast<void*>(attr), 2);
      memcpy(&sigmask, reinterpret_cast<uint8_t*>(attr) + 8, 4);
    }
  }
  (void)sigmask;
  bool setexec = flags & 0x40;
  char** argv = copy_strings(a[3]);
  const char* added[18];
  const int nadded = guest_env(gpath, added);
  char** envp = copy_strings(a[4], added, nadded);
  if (!spawn_container[0] && envp) {
    // Fallback when launchd/runningboardd passes the app's Data container via
    // CFFIXED_USER_HOME or HOME without sandbox_spawnattrs_setcontainer.
    auto is_container_home = [](const char* v) {
      return strncmp(v, "/private/var/mobile/Containers/Data/", 36) == 0 ||
             strncmp(v, "/var/mobile/Containers/Data/", 28) == 0 ||
             strncmp(v, "/private/var/containers/Data/", 29) == 0;
    };
    const char* found = nullptr;
    for (char** s = envp; *s; ++s) {
      if (strncmp(*s, "CFFIXED_USER_HOME=", 18) == 0 && is_container_home(*s + 18)) {
        found = *s + 18;
        break;
      }
      if (!found && strncmp(*s, "HOME=", 5) == 0 && is_container_home(*s + 5)) found = *s + 5;
    }
    if (found) snprintf(spawn_container, sizeof spawn_container, "%s", found);
  }

  int32_t pid;
  int slot;   // the child's task
  int pslot;  // its process table slot
  if (setexec) {
    pid = self().pid;
    slot = self().task;
    pslot = g_self;
    if (have_persona) {
      shm::Hold h(g->lock);
      adopt_persona(self(), persona);
    }
    if (spawn_sandbox) self().sandboxed = true;
    if (spawn_container[0]) {
      shm::Hold h(g->lock);
      snprintf(self().container, sizeof self().container, "%s", spawn_container);
    }
  } else {
    shm::Hold h(g->lock);
    pslot = -1;
    for (int k = 0; k < kMaxProcs; ++k)
      if (!g->procs[k].used) { pslot = k; break; }
    if (pslot < 0) return trap::Sys::fail(d::EAGAIN_);
    pid = g->next_pid++;
    slot = ipc::task_create_for_spawn(pid, self().task);
    if (slot < 0) return trap::Sys::fail(d::EAGAIN_);
    Proc& p = g->procs[pslot];
    memset(static_cast<void*>(&p), 0, sizeof p);
    p.used = true;
    p.pid = pid;
    p.ppid = self().pid;
    p.cred = self().cred;
    p.persona = self().persona;
    p.sandboxed = self().sandboxed || spawn_sandbox;
    if (spawn_container[0]) snprintf(p.container, sizeof p.container, "%s", spawn_container);
    else memcpy(p.container, self().container, sizeof p.container);
    if (have_persona) adopt_persona(p, persona);
    self().forks++;
    shm::wake_all(&g->events);
    p.task = slot;
    p.suspend_count = (flags & 0x80) ? 1 : 0;  // POSIX_SPAWN_START_SUSPENDED
    snprintf(p.path, sizeof p.path, "%s", gpath);
    set_comm(p, gpath);
  }

  // Port actions: special ports for the child (TASK_BOOTSTRAP_PORT, ...).
  if (pa) {
    int count;
    memcpy(&count, reinterpret_cast<uint8_t*>(pa) + 4, 4);
    for (int i = 0; i < count && i < 64; ++i) {
      const uint8_t* act = reinterpret_cast<const uint8_t*>(pa) + 8 + i * 24;
      int type, which;
      uint32_t port;
      memcpy(&type, act, 4);
      memcpy(&port, act + 8, 4);
      memcpy(&which, act + 20, 4);
      ILOG(kLoad, "posix_spawn %s: port action type %d port %#x which %d", gpath, type, port, which);
      if (type == 0) ipc::special_port_set(slot, which, port);          // PSPA_SPECIAL
      else if (type == 4) ipc::registered_set(slot, which, port);       // PSPA_REGISTERED_PORTS
      else ILOG(kMissing, "posix_spawn port action type %d", type);
    }
  }

  pid_t host = setexec ? 0 : fork_guest();
  if (host < 0) return trap::Sys::fail(d::err(errno));
  if (host > 0) {
    {
      shm::Hold h(g->lock);
      g->procs[pslot].host_pid = host;
    }
    if (a[0]) memcpy(reinterpret_cast<void*>(a[0]), &pid, 4);
    for (char** s = argv; *s; ++s) free(*s);
    for (char** s = envp; *s; ++s) free(*s);
    free(argv);
    free(envp);
    ILOG(kTrap, "  posix_spawn %s -> pid %d (host %d, task %d)", gpath, pid, host, slot);
    return trap::Sys::ok();
  }

  // Child (or exec in place).
  if (!setexec) {
    g_self = pslot;
    {
      shm::Hold h(g->lock);
      g->procs[pslot].host_pid = getpid();
    }
    ipc::become_task(slot);
    threads::reset_after_fork();
    kevent::reset_after_fork();
    gpu::reset_after_fork();
    iosurface::reset_after_fork();
    iokit::reset_after_fork();
    trap::reset_sync_after_fork();
  }
  // File actions.
  bool keep[1025] = {};
  if (fa) {
    int count;
    memcpy(&count, reinterpret_cast<uint8_t*>(fa) + 4, 4);
    for (int i = 0; i < count && i < 256; ++i) {
      const uint8_t* act = reinterpret_cast<const uint8_t*>(fa) + 8 + i * 1040;
      int type, fd;
      memcpy(&type, act, 4);
      memcpy(&fd, act + 4, 4);
      if (type == 2) { int nfd; memcpy(&nfd, act + 8, 4); if (nfd >= 0 && nfd < 1024) keep[nfd] = true; }
      else if (fd >= 0 && fd < 1024 && type != 1) keep[fd] = true;
      switch (type) {
        case 0: {  // OPEN
          int oflag;
          uint16_t mode;
          memcpy(&oflag, act + 8, 4);
          memcpy(&mode, act + 12, 2);
          char hp[path::kMax];
          if (path::resolve(reinterpret_cast<const char*>(act + 14), !(oflag & d::O_NOFOLLOW_), hp) == 0) {
            int nfd = open(hp, d::open_flags_to_linux(oflag), mode);
            if (nfd >= 0 && nfd != fd) {
              dup2(nfd, fd);
              close(nfd);
            }
          }
          break;
        }
        case 1: close(fd); break;                                      // CLOSE
        case 2: { int nfd; memcpy(&nfd, act + 8, 4); dup2(fd, nfd); break; }  // DUP2
        case 3: { int fl = fcntl(fd, F_GETFD); if (fl >= 0) fcntl(fd, F_SETFD, fl & ~FD_CLOEXEC); break; }
        case 5: path::chdir(reinterpret_cast<const char*>(act + 8)); break;  // CHDIR
        default: ILOG(kMissing, "posix_spawn file action %d", type); break;
      }
    }
  }
  if (flags & 0x4000) {  // CLOEXEC_DEFAULT: descriptors no action named are closed
    for (int fd = 0; fd < 1024; ++fd)
      if (!keep[fd] && fd != kLogFd) close(fd);
  }
  if (flags & 0x400) setsid();  // SETSID
  if (setexec) note_exec();
  exec_image(gpath, argv, envp);
}

// fork(): the child is a copy of this process (the host's fork) with only the calling
// thread, as a new task with an empty port space that inherits the special ports.
// Returns the child's pid and 0 to the parent, and (anything, 1) to the child.
trap::Sys fork() {
  int32_t pid;
  int slot, pslot = -1;
  {
    shm::Hold h(g->lock);
    for (int k = 0; k < kMaxProcs; ++k)
      if (!g->procs[k].used) { pslot = k; break; }
    if (pslot < 0) return trap::Sys::fail(d::EAGAIN_);
    pid = g->next_pid++;
    slot = ipc::task_create_for_spawn(pid, self().task);
    if (slot < 0) return trap::Sys::fail(d::EAGAIN_);
    Proc& p = g->procs[pslot];
    memset(static_cast<void*>(&p), 0, sizeof p);
    p.used = true;
    p.pid = pid;
    p.ppid = self().pid;
    p.cred = self().cred;
    p.persona = self().persona;
    p.sandboxed = self().sandboxed;
    memcpy(p.container, self().container, sizeof p.container);
    p.task = slot;
    p.dyld_info_addr = self().dyld_info_addr;
    p.dyld_info_size = self().dyld_info_size;
    snprintf(p.path, sizeof p.path, "%s", self().path);
    memcpy(p.comm, self().comm, sizeof p.comm);
    self().forks++;
    shm::wake_all(&g->events);
  }
  pid_t host = fork_guest();
  if (host < 0) {
    int e = errno;
    shm::Hold h(g->lock);
    g->procs[pslot].used = false;
    return trap::Sys::fail(d::err(e));
  }
  if (host > 0) {
    shm::Hold h(g->lock);
    g->procs[pslot].host_pid = host;
    ILOG(kTrap, "  fork -> pid %d (host %d, task %d)", pid, host, slot);
    return trap::Sys::ok(static_cast<uint64_t>(pid), 0);
  }
  g_self = pslot;
  {
    shm::Hold h(g->lock);
    g->procs[pslot].host_pid = getpid();
  }
  ipc::become_task(slot);
  threads::reset_after_fork();
  kevent::reset_after_fork();
  gpu::reset_after_fork();
  iosurface::reset_after_fork();
  iokit::reset_after_fork();
  trap::reset_sync_after_fork();
  if (ThreadHost* th = current_thread()) {
    th->host_tid = static_cast<int32_t>(gettid());
    th->thread_port = ipc::kobject_port(mig::Kobj::kThread, 0);
    th->reply_port = 0;
  }
  return trap::Sys::ok(static_cast<uint64_t>(pid), 1);
}

// execve(path, argv, envp)
trap::Sys execve(trap::Ctx& c, const uint64_t* a) {
  char hpath[path::kMax];
  const char* gpath = reinterpret_cast<const char*>(a[0]);
  if (int e = path::resolve(gpath, true, hpath)) return trap::Sys::fail(e);
  if (access(hpath, X_OK) != 0) return trap::Sys::fail(d::err(errno));
  char path_copy[1024];
  snprintf(path_copy, sizeof path_copy, "%s", gpath);
  char** argv = copy_strings(a[1]);
  const char* added[18];
  const int nadded = guest_env(gpath, added);
  char** envp = copy_strings(a[2], added, nadded);
  // Other threads of the old image end with it (exec keeps only the calling thread).
  threads::kill_others();
  threads::reset_after_fork();
  kevent::reset_after_fork();
  gpu::reset_after_fork();
  iosurface::reset_after_fork();
  iokit::reset_after_fork();
  trap::reset_sync_after_fork();
  note_exec();
  exec_image(path_copy, argv, envp);
}

// The identity the calling thread has assumed (settid), if any: that of the process whose
// pid is t_assumed_by. A fork's child (another pid) acts as its process again: XNU takes
// the child's credentials from the process, not from the forking thread.
static thread_local int32_t t_assumed_by;  // 0: none
static thread_local Cred t_cred;

static bool assumed() { return t_assumed_by && t_assumed_by == self().pid; }

Cred& cred() { return assumed() ? t_cred : self().cred; }

int assume_identity(uint32_t uid, uint32_t gid) {
  if (self().cred.euid != 0) return d::EPERM_;
  if (uid == kAuthIdNone) {
    if (!assumed()) return d::EPERM_;
    t_assumed_by = 0;
    return 0;
  }
  if (assumed()) return d::EPERM_;
  t_cred = {uid, uid, uid, gid, gid, gid};
  t_assumed_by = self().pid;
  return 0;
}

// The Sandbox policy. Profiles are not evaluated here, so nothing is ever denied; what is
// kept is whether a process has had one applied, which programs ask about themselves
// (sandbox_check with no operation) and some insist on.
void set_sandboxed() { self().sandboxed = true; }

bool sandboxed(int32_t pid) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  return p && p->sandboxed;
}

void set_container(int32_t pid, const char* path) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid ? pid : self().pid);
  if (!p) return;
  if (path && path[0]) snprintf(p->container, sizeof p->container, "%s", path);
  else p->container[0] = 0;
}

bool container_of_pid(int32_t pid, char* out, size_t cap) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid ? pid : self().pid);
  if (!p || !p->container[0]) return false;
  snprintf(out, cap, "%s", p->container);
  return true;
}

uint32_t persona_of_pid(int32_t pid) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  return p ? p->persona : kNoPersona;
}

bool cred_of_pid(int32_t pid, Cred* out) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p) return false;
  *out = p->cred;
  return true;
}

int guest_pids(int32_t* out, int cap) {
  shm::Hold h(g->lock);
  int n = 0;
  for (auto& p : g->procs)
    if (p.used && !p.exited && n < cap) out[n++] = p.pid;
  return n;
}

// Diagnostic: the receive this process is blocked on, and how many it has taken. A boot sample
// reads them to tell a process waiting on something from one that is busy.
// The slot this thread uses in its process's blocked table (one per Linux thread).
static thread_local int t_blocked_slot = -1;

void note_recv_wait(uint32_t port_name) {
  Proc& p = self();
  p.wait_port.store(port_name, std::memory_order_relaxed);
  static thread_local uint32_t next_slot = 0;
  if (t_blocked_slot < 0) t_blocked_slot = static_cast<int>(next_slot++ % 16);
  p.blocked_tid[t_blocked_slot].store(static_cast<uint32_t>(gettid()), std::memory_order_relaxed);
  p.blocked_port[t_blocked_slot].store(port_name, std::memory_order_relaxed);
}

void note_recv_done() {
  Proc& p = self();
  if (t_blocked_slot >= 0) p.blocked_port[t_blocked_slot].store(0, std::memory_order_relaxed);
  p.wait_port.store(0, std::memory_order_relaxed);
  p.recvs.store(p.recvs.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
}

bool activity_of_pid(int32_t pid, Activity* out) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p) return false;
  out->wait_port = p->wait_port.load(std::memory_order_relaxed);
  out->recvs = p->recvs.load(std::memory_order_relaxed);
  out->last_mig = p->last_mig.load(std::memory_order_relaxed);
  out->last_sys = p->last_sys.load(std::memory_order_relaxed);
  out->last_trap = p->last_trap.load(std::memory_order_relaxed);
  out->rcv_name = p->rcv_name.load(std::memory_order_relaxed);
  out->rcv_options = p->rcv_options.load(std::memory_order_relaxed);
  out->blocked = 0;
  for (int k = 0; k < 16; ++k) {
    const uint32_t port = p->blocked_port[k].load(std::memory_order_relaxed);
    if (!port) continue;
    if (out->blocked < 8) {
      out->blocked_tid[out->blocked] = p->blocked_tid[k].load(std::memory_order_relaxed);
      out->blocked_port[out->blocked] = port;
    }
    ++out->blocked;
  }
  const uint32_t at = p->mig_at.load(std::memory_order_relaxed);
  for (int k = 0; k < 8; ++k)
    out->mig_hist[k] = p->mig_hist[(at + static_cast<uint32_t>(k)) & 7u].load(std::memory_order_relaxed);
  return true;
}

// The threads of one guest process as the host sees them, its main thread first: a freeze is a
// thread parked on something, and which guest thread that is cannot be read from /proc/self/task,
// because every guest process is its own host process and only the caller's own threads are there.
// The futex address, mapped to a port where one owns it, says what the thread waits for.
// What a parked thread's address is, as far as this kernel can name it: one of the shared locks,
// a port's arrival futex, or just the address. Used for the threads that hold a lock, so a
// deadlock reads as a cycle instead of a list of strangers.
void name_park(uint64_t addr, char* out, size_t n) {
  if (addr == ipc::lock_addr()) return (void)snprintf(out, n, "the ipc lock");
  if (addr == table_lock_addr()) return (void)snprintf(out, n, "the process table lock");
  if (addr == shm::arena_lock_addr()) return (void)snprintf(out, n, "the arena lock");
  uint32_t port = 0;
  const char* what = nullptr;
  if (ipc::port_of_futex(addr, &port, &what)) return (void)snprintf(out, n, "port %u's %s futex", port, what);
  snprintf(out, n, "%#llx", static_cast<unsigned long long>(addr));
}

// The holder of a lock as it stands right now: alive or gone, and if alive, the syscall it is in
// and what that address is. A holder that is itself parked on another shared lock is the edge of
// the deadlock, and this is the only place it can be seen.
void owner_note(uint32_t tid, char* out, size_t n) {
  char path[64], buf[512];
  snprintf(path, sizeof path, "/proc/%u/comm", tid);
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    snprintf(out, n, "owner tid %u is gone", tid);
    return;
  }
  ssize_t got = read(fd, buf, sizeof buf - 1);
  close(fd);
  char comm[40] = "?";
  if (got > 0) {
    buf[got] = 0;
    for (char* q = buf; *q; ++q)
      if (*q == '\n') *q = 0;
    snprintf(comm, sizeof comm, "%s", buf);
  }
  long tgid = -1;
  char state = '?';
  snprintf(path, sizeof path, "/proc/%u/status", tid);
  if (FILE* f = fopen(path, "r")) {
    while (fgets(buf, sizeof buf, f)) {
      if (strncmp(buf, "Tgid:", 5) == 0) tgid = strtol(buf + 5, nullptr, 10);
    }
    fclose(f);
  }
  snprintf(path, sizeof path, "/proc/%u/stat", tid);
  if (FILE* f = fopen(path, "r")) {
    if (fgets(buf, sizeof buf, f)) {
      char* q = strrchr(buf, ')');
      if (q && q[1] == ' ') state = q[2];
    }
    fclose(f);
  }
  long nr = -1;
  unsigned long long a0 = 0;
  snprintf(path, sizeof path, "/proc/%u/syscall", tid);
  if (FILE* f = fopen(path, "r")) {
    if (fscanf(f, "%ld %llx", &nr, &a0) != 2) nr = -1;
    fclose(f);
  }
  char park[96] = "";
  if (nr >= 0) {
    if (nr == 98 /*futex*/) {
      char named[96];
      name_park(a0, named, sizeof named);
      snprintf(park, sizeof park, ", parked on %s", named);
    } else {
      snprintf(park, sizeof park, ", in syscall %ld", nr);
    }
  }
  snprintf(out, n, "owner tid %u alive as %s in tgid %ld (%c%s)", tid, comm, tgid, state, park);
}

void park_note(uint32_t tid, char* out, size_t n) { owner_note(tid, out, n); }

bool park_addr(uint32_t tid, long* nr, uint64_t* a0) {
  char path[64];
  snprintf(path, sizeof path, "/proc/%u/syscall", tid);
  FILE* f = fopen(path, "r");
  if (!f) return false;
  long n = -1;
  unsigned long long a = 0;
  const bool ok = fscanf(f, "%ld %llx", &n, &a) == 2;
  fclose(f);
  if (!ok) return false;
  if (nr) *nr = n;
  if (a0) *a0 = static_cast<uint64_t>(a);
  return true;
}

uint64_t table_lock_addr() { return reinterpret_cast<uint64_t>(&g->lock.s_); }
uint32_t table_lock_owner() { return g->lock.s_.load(std::memory_order_relaxed); }

void log_thread_parks(const Proc& p) {
  if (p.host_pid <= 0) return;
  char dir[64];
  snprintf(dir, sizeof dir, "/proc/%d/task", p.host_pid);
  DIR* d = opendir(dir);
  if (!d) return;
  int shown = 0;
  for (int pass = 0; pass < 2 && shown < 6; ++pass) {
    rewinddir(d);
    while (struct dirent* de = readdir(d)) {
      if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
      const bool is_main = atol(de->d_name) == p.host_pid;
      if (is_main != (pass == 0)) continue;
      char path[160], buf[256];
      snprintf(path, sizeof path, "%s/%s/stat", dir, de->d_name);
      FILE* f = fopen(path, "r");
      if (!f) continue;
      char state = '?';
      if (fgets(buf, sizeof buf, f)) {
        char* q = strrchr(buf, ')');
        if (q && q[1] == ' ') state = q[2];
      }
      fclose(f);
      if (state != 'S' && state != 'D') continue;  // only what is parked
      long nr = -1;
      unsigned long long a0 = 0;
      snprintf(path, sizeof path, "%s/%s/syscall", dir, de->d_name);
      if (FILE* g2 = fopen(path, "r")) {
        if (fscanf(g2, "%ld %llx", &nr, &a0) != 2) nr = -1;
        fclose(g2);
      }
      // A parked thread's address, named where we can: a port's arrival futex, the IPC lock or
      // the process table's lock. The two locks carry their owner's thread id in the word, so a
      // frozen boot says not only who waits but who holds it.
      if (nr == 98 /*futex*/ && (a0 == ipc::lock_addr() || a0 == table_lock_addr() || a0 == shm::arena_lock_addr())) {
        const bool is_ipc = a0 == ipc::lock_addr();
        const bool is_arena = a0 == shm::arena_lock_addr();
        const uint32_t word = is_ipc ? ipc::lock_owner() : is_arena ? shm::arena_lock_owner() : table_lock_owner();
        char note[200];
        owner_note(word & 0x3fffffffu, note, sizeof note);
        logf("ikernel: watchdog: pid %d %s thread %s%s:%c:%ld@%s lock(word %#x, %s)", p.pid, p.comm, de->d_name,
             is_main ? "!" : "", state, nr, is_ipc ? "ipc" : is_arena ? "arena" : "process table", word, note);
        if (++shown >= 6) break;
        continue;
      }
      uint32_t port = 0;
      const char* what = nullptr;
      if (nr == 98 /*futex*/ && ipc::port_of_futex(a0, &port, &what)) {
        int32_t owner = -1;
        uint32_t queued = 0;
        const bool known = ipc::owner_nolock_id(port, &owner, &queued);
        logf("ikernel: watchdog: pid %d %s thread %s%s:%c:%ld@port%u.%s(owner %d queued %u)%s", p.pid, p.comm,
             de->d_name, is_main ? "!" : "", state, nr, port, what, owner, queued, known ? "" : " gone");
      } else {
        logf("ikernel: watchdog: pid %d %s thread %s%s:%c:%ld@%#llx", p.pid, p.comm, de->d_name, is_main ? "!" : "",
             state, nr, a0);
      }
      if (++shown >= 6) break;
    }
  }
  closedir(d);
}

void dump_frozen_state(const char* why) {
  // No lock and no allocation: every field read here is an atomic or a value that does not change
  // while a process lives, because this runs when something has stopped the log.
  logf("ikernel: watchdog: %s", why);
  for (int i = 0; i < kMaxProcs; ++i) {
    Proc& p = g->procs[i];
    if (!p.used) continue;
    logf("ikernel: watchdog: pid %d %s task %d host %d exited %d wait %#x recvs %u mig %u", p.pid, p.comm, p.task,
         p.host_pid, p.exited ? 1 : 0, p.wait_port.load(std::memory_order_relaxed),
         p.recvs.load(std::memory_order_relaxed), p.last_mig.load(std::memory_order_relaxed));
    log_thread_parks(p);
    for (int k = 0; k < 16; ++k) {
      const uint32_t port = p.blocked_port[k].load(std::memory_order_relaxed);
      if (!port) continue;
      int32_t owner = -1;
      uint32_t queued = 0;
      const bool known = ipc::owner_nolock(port, &owner, &queued);
      logf("ikernel: watchdog: pid %d %s thread %u blocked receiving on %#x: %s, owner pid %d, queued %u", p.pid,
           p.comm, p.blocked_tid[k].load(std::memory_order_relaxed), port, known ? "known" : "no such name", owner,
           queued);
    }
  }
}

void note_mig(uint32_t id) {
  Proc& p = self();
  p.last_mig.store(id, std::memory_order_relaxed);
  const uint32_t at = p.mig_at.fetch_add(1, std::memory_order_relaxed);
  p.mig_hist[at & 7u].store(id, std::memory_order_relaxed);
}

void note_syscall(uint32_t nr) { self().last_sys.store(nr, std::memory_order_relaxed); }

void note_trap(uint32_t nr) { self().last_trap.store(nr, std::memory_order_relaxed); }

void note_blocked(uint32_t tag) {
  Proc& p = self();
  static thread_local uint32_t next_slot = 0;
  if (t_blocked_slot < 0) t_blocked_slot = static_cast<int>(next_slot++ % 16);
  p.blocked_tid[t_blocked_slot].store(static_cast<uint32_t>(gettid()), std::memory_order_relaxed);
  p.blocked_port[t_blocked_slot].store(tag, std::memory_order_relaxed);
}

void note_unblocked() {
  Proc& p = self();
  if (t_blocked_slot >= 0) p.blocked_port[t_blocked_slot].store(0, std::memory_order_relaxed);
}

void note_recv_request(uint32_t name, uint64_t options) {
  Proc& p = self();
  p.rcv_name.store(name, std::memory_order_relaxed);
  p.rcv_options.store(options, std::memory_order_relaxed);
}

int host_pids(int32_t* out, int cap) {
  shm::Hold h(g->lock);
  int n = 0;
  for (auto& p : g->procs)
    if (p.used && !p.exited && p.host_pid > 0 && n < cap) out[n++] = p.host_pid;
  return n;
}

int32_t host_pid_of(int32_t pid) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  return p ? p->host_pid : -1;
}

// wait4(pid, status*, options, rusage*)
trap::Sys wait4(trap::Ctx& c, const uint64_t* a) {
  int32_t gpid = static_cast<int32_t>(a[0]);
  pid_t hpid = -1;
  if (gpid > 0) {
    shm::Hold h(g->lock);
    Proc* p = by_pid(gpid);
    if (!p || p->ppid != self().pid) return trap::Sys::fail(d::ECHILD_);
    hpid = p->host_pid;
  }
  int options = static_cast<int>(a[2]) & (WNOHANG | WUNTRACED);
  int st = 0;
  pid_t r;
  do {
    r = waitpid(hpid, &st, options);
  } while (r < 0 && errno == EINTR);
  if (r < 0) return trap::Sys::fail(d::err(errno));
  if (r == 0) return trap::Sys::ok(0);
  int32_t out_pid = 0;
  int reap_task = -1;
  {
    shm::Hold h(g->lock);
    Proc* p = by_host_pid(r);
    if (p) {
      out_pid = p->pid;
      if (WIFEXITED(st) || WIFSIGNALED(st)) {
        p->exited = true;
        p->used = false;
        if (!p->task_gone) reap_task = p->task;  // (its slot may be another process's by now)
        p->task_gone = true;
      }
    }
  }
  if (reap_task >= 0) ipc::task_destroy(reap_task);  // when the child could not (killed)
  int dst = wait_status_to_darwin(st);
  if (a[1]) memcpy(reinterpret_cast<void*>(a[1]), &dst, 4);
  if (a[3]) memset(reinterpret_cast<void*>(a[3]), 0, 144);
  return trap::Sys::ok(static_cast<uint64_t>(out_pid));
}

// kill(pid, signum, posix)
trap::Sys kill(trap::Ctx& c, const uint64_t* a) {
  int32_t gpid = static_cast<int32_t>(a[0]);
  int sig = darwin_signal_to_linux(static_cast<int>(a[1]));
  pid_t hpid;
  {
    shm::Hold h(g->lock);
    if (gpid <= 0) {
      ILOG(kMissing, "kill to group %d", gpid);
      return trap::Sys::ok();
    }
    Proc* p = by_pid(gpid);
    if (!p) return trap::Sys::fail(d::ESRCH_);
    hpid = p->host_pid;
  }
  if (sig == 0) return trap::Sys::ok();
  if (sig == SIGCONT) {
    // Also releases a child held by POSIX_SPAWN_START_SUSPENDED.
    Proc* p;
    {
      shm::Hold h(g->lock);
      p = by_pid(gpid);
    }
    if (p && p->suspend_count > 0) {
      __atomic_store_n(&p->suspend_count, 0, __ATOMIC_RELEASE);
      shm::wake_all(&p->suspend_seq);
    }
  }
  if (gpid == self().pid && sig != SIGKILL && sig != SIGSTOP && sig != SIGCONT) {
    ILOG(kMissing, "kill(self, %d): guest signal delivery not implemented", static_cast<int>(a[1]));
    return trap::Sys::ok();
  }
  if (::kill(hpid, sig) != 0) return trap::Sys::fail(d::err(errno));
  if (sig == SIGKILL) {
    // Its parent looks for dead children when the process events change: tell it once
    // the process is gone (a moment; not waited for longer).
    for (int i = 0; i < 50; ++i) {
      char path[40], buf[128];
      snprintf(path, sizeof path, "/proc/%d/stat", hpid);
      int fd = open(path, O_RDONLY | O_CLOEXEC);
      if (fd < 0) break;
      ssize_t n = read(fd, buf, sizeof buf - 1);
      close(fd);
      if (n <= 0) break;
      buf[n] = 0;
      const char* paren = strrchr(buf, ')');
      if (paren && (paren[2] == 'Z' || paren[2] == 'X')) break;
      usleep(2000);
    }
    shm::wake_all(&g->events);
  }
  return trap::Sys::ok();
}

bool path_of(int32_t pid, char* out, size_t cap) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p) return false;
  if (out && cap) snprintf(out, cap, "%s", p->path);
  return true;
}

int32_t ppid_of(int32_t pid) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  return p ? p->ppid : -1;
}

bool info_of_pid_nolock(int32_t pid, Info* out) {
  for (int i = 0; i < kMaxProcs; ++i) {
    Proc& p = g->procs[i];
    if (!p.used || p.pid != pid) continue;
    memcpy(out->comm, p.comm, sizeof out->comm);
    out->ppid = p.ppid;
    out->cred = p.cred;
    out->exited = p.exited;
    return true;
  }
  return false;
}

bool info_of_pid(int32_t pid, Info* out) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p) return false;
  memcpy(out->comm, p->comm, sizeof out->comm);
  out->ppid = p->ppid;
  out->cred = p->cred;
  out->exited = p->exited;
  return true;
}

trap::Sys getppid() { return trap::Sys::ok(static_cast<uint64_t>(self().ppid)); }

trap::Sys suspend_resume(int32_t pid, bool suspend) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p) return trap::Sys::fail(d::ESRCH_);
  if (suspend) {
    __atomic_add_fetch(&p->suspend_count, 1, __ATOMIC_RELEASE);
  } else if (p->suspend_count > 0) {
    __atomic_sub_fetch(&p->suspend_count, 1, __ATOMIC_RELEASE);
    shm::wake_all(&p->suspend_seq);
  }
  return trap::Sys::ok();
}

int task_suspend_resume(int task, bool suspend) {
  int32_t pid = -1;
  {
    shm::Hold h(g->lock);
    for (auto& p : g->procs)
      if (p.used && !p.exited && p.task == task) pid = p.pid;
    if (pid < 0) return 4;
  }
  trap::Sys r = suspend_resume(pid, suspend);
  return r.err ? 4 : 0;
}

}  // namespace idroid::proc
