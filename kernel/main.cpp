// SPDX-License-Identifier: GPL-3.0-or-later

// ikernel: runs one iOS program from the firmware root with this process as its kernel.
//
//   ikernel --root DIR [--log trap,missing,load,vm,path] [-e KEY=VALUE]... /guest/path [args...]
#include <cstdint>
#include <dirent.h>
#include <unistd.h>

#include <pthread.h>
#include <unistd.h>

#include <sys/types.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "battery.h"
#include "gpu.h"
#include "hostlink.h"
#include "commpage.h"
#include "loader.h"
#include "log.h"
#include "mig.h"
#include "path.h"
#include "signals.h"
#include "threads.h"
#include "ipc.h"
#include "shm.h"
#include "trap.h"
#include "proc.h"
#include "iosurface.h"
#include "memobj.h"
#include "vm.h"

using namespace idroid;

namespace idroid {
char g_exe_path[1024];
}

namespace {

// Logged every 15 s with --log missing: the guest processes that run (pid, name, parent), so
// a boot that does not reach the Home Screen says which daemons are up.
// Nothing logged for 15 s while the boot is running is a frozen boot, not a quiet one.
void* log_watchdog(void*) {
  uint64_t last = log_lines();
  int quiet = 0;
  for (;;) {
    sleep(5);
    const uint64_t now = log_lines();
    if (now != last) {
      last = now;
      quiet = 0;
      continue;
    }
    if (++quiet == 3) proc::dump_frozen_state("no log line for 15s: the boot is frozen, not quiet");
  }
  return nullptr;
}

void* boot_status(void*) {
  for (;;) {
    sleep(15);
    int32_t pids[96];
    const int n = proc::guest_pids(pids, 96);
    char line[1200];
    int at = snprintf(line, sizeof line, "boot: %d guest processes:", n);
    for (int k = 0; k < n && at < 1100; ++k) {
      proc::Info info;
      if (!proc::info_of_pid(pids[k], &info)) continue;
      at += snprintf(line + at, sizeof line - at, " %d:%s/%d", pids[k], info.comm, info.ppid);
    }
    logf("%s", line);
    // Ports a stalled thread waits on, and how many messages each has seen: a zero that keeps
    // being printed is evidence, and a number that starts moving is the answer arriving.
    ipc::watch_report();
    iosurface::report_content();
    // What the programs a start waits on are doing: a receive they are stuck in, and how many
    // messages they have taken (a number that stops moving is a process that stopped).
    // Room for the whole line: sixteen parked threads of SpringBoard with a port owner each
    // add about 900 characters to the processes ahead of them.
    char waits[3200];
    int at2 = snprintf(waits, sizeof waits, "boot: waits");
    for (int k = 0; k < n && at2 < 1700; ++k) {
      proc::Info info;
      proc::Activity act;
      if (!proc::info_of_pid(pids[k], &info)) continue;
      if (strcmp(info.comm, "SpringBoard") != 0 && strcmp(info.comm, "backboardd") != 0 &&
          strcmp(info.comm, "launchd") != 0 && strcmp(info.comm, "runningboardd") != 0 &&
          strcmp(info.comm, "usermanagerd") != 0 && strcmp(info.comm, "notifyd") != 0)
        continue;
      if (!proc::activity_of_pid(pids[k], &act)) continue;
      at2 += snprintf(waits + at2, sizeof waits - at2, " %d:%s w %u r %u m %s s %s", pids[k], info.comm,
                      act.wait_port, act.recvs, mig::name_of_routine(act.last_mig),
                      trap::bsd_name(static_cast<int>(act.last_sys)));
      // SpringBoard, in full: the last eight kernel calls it made, oldest first, so a
      // startup that parks says what it parked after.
      if (strcmp(info.comm, "SpringBoard") == 0) {
        // Its CPU time: a number that climbs is a process spinning, one that stays still is a
        // process waiting, and the difference decides where to look next.
        char st[64] = {0};
        snprintf(st, sizeof st, "/proc/%d/stat", proc::host_pid_of(pids[k]));
        if (FILE* f = fopen(st, "r")) {
          char buf[1024];
          if (fgets(buf, sizeof buf, f)) {
            // fields 14 and 15 are utime and stime, counted from after the comm field's ')'
            if (char* p2 = strrchr(buf, ')')) {
              unsigned long ut = 0, stt = 0;
              if (sscanf(p2 + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &ut, &stt) == 2)
                at2 += snprintf(waits + at2, sizeof waits - at2, " cpu %lu", ut + stt);
            }
          }
          fclose(f);
        }
        // Who holds the global IPC lock: SpringBoard's main thread's last MIG routine is 3240,
        // whose only blocking step is that lock, so the owner names what it waits behind.
        at2 += snprintf(waits + at2, sizeof waits - at2, " lock %u", ipc::lock_owner());
        at2 += snprintf(waits + at2, sizeof waits - at2, " t %s rcv %#x/%#llx",
                        trap::mach_name(static_cast<int>(act.last_trap)), act.rcv_name,
                        (unsigned long long)act.rcv_options);
        // Its threads as the host sees them: a parked thread's state and the syscall it is in,
        // which is the only way to name a wait the kernel does not record itself.
        {
          char dir[64];
          snprintf(dir, sizeof dir, "/proc/%d/task", proc::host_pid_of(pids[k]));
          if (DIR* d = opendir(dir)) {
            // The main thread first: it is the one whose park stops the program, and a
            // truncated list of twelve has hidden it behind worker threads every time.
            const long main_tid = proc::host_pid_of(pids[k]);
            int shown = 0;
            for (int pass = 0; pass < 2; ++pass) {
              rewinddir(d);
              while (struct dirent* de = readdir(d)) {
                if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
                const bool is_main = atol(de->d_name) == main_tid;
                if (is_main != (pass == 0)) continue;
                char path[160], buf[256];
                snprintf(path, sizeof path, "%s/%s/stat", dir, de->d_name);
                FILE* f = fopen(path, "r");
                if (!f) continue;
                char state = '?';
                if (fgets(buf, sizeof buf, f)) {
                  char* p2 = strrchr(buf, ')');
                  if (p2 && p2[1] == ' ') state = p2[2];
                }
                fclose(f);
                if (state != 'S' && state != 'D') continue;  // only what is parked
                long nr = -1;
                unsigned long long a0 = 0;
                snprintf(path, sizeof path, "%s/%s/syscall", dir, de->d_name);
                if (FILE* g = fopen(path, "r")) {
                  if (fscanf(g, "%ld %llx", &nr, &a0) != 2) nr = -1;
                  fclose(g);
                }
                uint32_t port = 0;
                const char* what = nullptr;
                if (nr == 98 /*futex*/ && ipc::port_of_futex(a0, &port, &what)) {
                  // A futex that belongs to a port is a receive in progress: the port's owner
                  // and the messages waiting on it say what the thread is really waiting for.
                  int32_t owner = -1;
                  uint32_t queued = 0;
                  ipc::describe_port(port, &owner, &queued);
                  at2 += snprintf(waits + at2, sizeof waits - at2, " th %s%s:%c:%ld@port%u.%s(owner %d queued %u)",
                                  de->d_name, is_main ? "!" : "", state, nr, port, what, owner, queued);
                } else {
                  at2 += snprintf(waits + at2, sizeof waits - at2, " th %s%s:%c:%ld@%#llx", de->d_name,
                                  is_main ? "!" : "", state, nr, a0);
                }
                if (++shown >= 16) break;
              }
              if (shown >= 16) break;
            }
            closedir(d);
          }
        }
        at2 += snprintf(waits + at2, sizeof waits - at2, " blk %d", act.blocked);
        for (int j = 0; j < act.blocked && j < 8; ++j) {
          const uint32_t port = act.blocked_port[j];
          if (port & 0x80000000u)  // a semaphore wait, tagged where it blocks
            at2 += snprintf(waits + at2, sizeof waits - at2, " %u@sem%#x", act.blocked_tid[j],
                            port & 0x7fffffffu);
          else
            at2 += snprintf(waits + at2, sizeof waits - at2, " %u@%#x", act.blocked_tid[j], port);
        }
        at2 += snprintf(waits + at2, sizeof waits - at2, " h");
        for (int j = 0; j < 8; ++j)
          at2 += snprintf(waits + at2, sizeof waits - at2, " %u(%s)", act.mig_hist[j],
                          mig::name_of_routine(act.mig_hist[j]));
      }
    }
    logf("%s", waits);
  }
  return nullptr;
}

void usage() {
  fprintf(stderr,
          "usage: ikernel --root DIR [--log trap,missing,load,vm,path] [-e KEY=VALUE]... "
          "[--panel-port N] [--refresh HZ] [--gpu SOCKET | --gpu-record FILE] [--gpu-not PROGRAM]... "
          "[--scratch DIR] [--battery-socket PATH] "
          "/guest/program [args...]\n");
  exit(2);
}

uint32_t parse_log(const char* s) {
  uint32_t m = 0;
  struct { const char* n; Log l; } kNames[] = {
      {"trap", Log::kTrap}, {"missing", Log::kMissing}, {"load", Log::kLoad},
      {"vm", Log::kVm}, {"path", Log::kPath}, {"enter", Log::kEnter}, {"caller", Log::kCaller},
      {"frames", Log::kFrames}};
  char buf[256];
  snprintf(buf, sizeof buf, "%s", s);
  for (char* tok = strtok(buf, ","); tok; tok = strtok(nullptr, ","))
    for (auto& n : kNames)
      if (strcmp(tok, n.n) == 0) m |= static_cast<uint32_t>(n.l);
  return m;
}

// Until the guest's handlers are in place: a system call the host's own seccomp filter
// rejects (an Android app's processes run under one) would end the process silently.
void host_rejects_syscall(int, siginfo_t* si, void*) {
  char line[96];
  int n = snprintf(line, sizeof line, "ikernel: the host's seccomp filter rejects system call %d\n", si->si_syscall);
  if (write(2, line, static_cast<size_t>(n)) < 0) {}
  _exit(126);
}

}  // namespace

int main(int argc, char** argv) {
  {
    struct sigaction sa{};
    sa.sa_sigaction = host_rejects_syscall;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSYS, &sa, nullptr);
  }
  const char* root = nullptr;
  const char* gpu_record = nullptr;
  const char* gpu_host = nullptr;
  const char* scratch = nullptr;
  const char* battery_socket = nullptr;
  int first_pid = -1;
  const char* envs[64];
  int nenv = 0;
  envs[nenv++] = "PATH=/usr/bin:/bin:/usr/sbin:/sbin";
  envs[nenv++] = "HOME=/var/root";
  envs[nenv++] = "TMPDIR=/tmp/";
  int i = 1;
  for (; i < argc && argv[i][0] == '-'; ++i) {
    if (!strcmp(argv[i], "--root") && i + 1 < argc) root = argv[++i];
    else if (!strcmp(argv[i], "--log") && i + 1 < argc) g_log_mask |= parse_log(argv[++i]);
    else if (!strcmp(argv[i], "-e") && i + 1 < argc && nenv < 62) envs[nenv++] = argv[++i];
    else if (!strcmp(argv[i], "--guest-env") && i + 1 < argc && proc::g_nguest_env < 16)
      proc::g_guest_env[proc::g_nguest_env++] = argv[++i];
    else if (!strcmp(argv[i], "--probe-after") && i + 1 < argc) g_probe_after = static_cast<uint32_t>(atoi(argv[++i]));
    else if (!strcmp(argv[i], "--poke") && i + 1 < argc) {
      char* end;
      uint64_t addr = strtoull(argv[++i], &end, 16);
      if (*end == '=') poke_add(addr, static_cast<uint32_t>(strtoul(end + 1, nullptr, 16)));
    }
    else if (!strcmp(argv[i], "--probe") && i + 1 < argc) {
      char* end;
      uint64_t addr = strtoull(argv[++i], &end, 16);
      int hits = 1, reg = -1;
      long long off = 0, off2 = INT64_MIN;
      if (*end == ':') hits = static_cast<int>(strtol(end + 1, &end, 10));
      if (*end == ':') reg = static_cast<int>(strtol(end + 1, &end, 10));
      if (*end == ':') off = strtoll(end + 1, &end, 16);
      if (*end == ':') off2 = strtoll(end + 1, &end, 16);
      probe_add(addr, hits, reg, off, off2);
    }
    else if (!strcmp(argv[i], "--pid") && i + 1 < argc) first_pid = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--panel-port") && i + 1 < argc) hostlink::g_port = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--battery-socket") && i + 1 < argc) battery_socket = argv[++i];
    else if (!strcmp(argv[i], "--refresh") && i + 1 < argc) {
      // The panel's refresh rate. The framebuffer here reports no timing, so Core Animation
      // takes its display's beat from its default (60 a second) or from this variable of its
      // render server's environment; its clients learn the rate from the server.
      const int hz = atoi(argv[++i]);
      static char beat[40];
      if (hz >= 10 && hz <= 240) {
        hostlink::g_refresh_hz = hz;
        snprintf(beat, sizeof beat, "CA_HEARTBEAT_RATE=%d", hz);
        proc::g_panel_env = beat;
      }
    }
    else if (!strcmp(argv[i], "--gpu-record") && i + 1 < argc) gpu_record = argv[++i];
    else if (!strcmp(argv[i], "--gpu") && i + 1 < argc) gpu_host = argv[++i];
    else if (!strcmp(argv[i], "--gpu-not") && i + 1 < argc) gpu::keep_from(argv[++i]);
    else if (!strcmp(argv[i], "--scratch") && i + 1 < argc) scratch = argv[++i];
    else if (!strcmp(argv[i], "--only") && i + 1 < argc) snprintf(g_log_only, sizeof g_log_only, "%s", argv[++i]);
    else usage();
  }
  if (!root || i >= argc) usage();
  envs[nenv] = nullptr;
  const char* program = argv[i];
  snprintf(g_exe_path, sizeof g_exe_path, "%s", program);

  log_init();
  if (scratch) path::set_shm_parent(scratch);
  path::set_root(root);
  {
    // A boot starts with no POSIX shared memory objects.
    const char* cmd = path::shm_dir();
    if (DIR* d = opendir(cmd)) {
      while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        char f[path::kMax + 300];
        snprintf(f, sizeof f, "%s/%s", cmd, e->d_name);
        unlink(f);
      }
      closedir(d);
    }
  }
  shm::init();
  battery::init();  // before the first fork: every guest process reads the same report
  if (battery_socket && hostlink::serve_battery(battery_socket) && !battery::wait_for_report())
    logf("ikernel: battery link: no initial reading");
  // launchd is pid 1; other first programs (tests) get an ordinary pid, since pid 1
  // makes dyld point stdin/stdout/stderr at /dev/null.
  if (first_pid < 0) first_pid = strcmp(program, "/sbin/launchd") == 0 ? 1 : 100;
  ipc::init(first_pid);
  proc::init_first(first_pid);
  if (log_on(Log::kMissing)) {
    pthread_t status;
    if (pthread_create(&status, nullptr, boot_status, nullptr) == 0) pthread_detach(status);
    // The other half of a boot sample: when the log stops entirely. Some boots stop in the first
    // seconds with no status line at all, which is not a guest that stalls but a boot where
    // nothing is running any more, so a silent log for 15 s gets a lock-free dump of every
    // process and every thread parked in a receive.
    pthread_t watch;
    if (pthread_create(&watch, nullptr, log_watchdog, nullptr) == 0) pthread_detach(watch);
  }
  memobj::init();
  iosurface::init();
  // A GPU device recorded on a host: the accelerator Metal finds answers for it.
  if (gpu_host ? !gpu::use_host(gpu_host) : gpu_record && !gpu::use_record(gpu_record)) exit(2);
  logf("ikernel: accelerator %s", gpu::present() ? "present"
                                                : "absent (no --gpu host, no --gpu record): Metal finds no device");
  vm::reserve_all();
  install_signal_handlers();
  install_seccomp();
  char* gargv[64];
  int gargc = 0;
  for (int k = i; k < argc && gargc < 63; ++k) gargv[gargc++] = argv[k];
  gargv[gargc] = nullptr;
  proc::exec_image(program, gargv, envs);
}
