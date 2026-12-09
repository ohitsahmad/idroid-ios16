// Regression tests for kernel fixes made during first-boot optimization:
//  - PROC_PIDPATHINFO returns 0 (matching XNU) while writing the path, and is thread-safe;
//  - chflags/fchflags persist via stat/fstat/getattrlist(ATTR_CMN_FLAGS), and
//    __mac_syscall("Sandbox", 0x105) writes com.apple.rootless for DataVault;
//  - mach_voucher_attr_command BANK_PERSONA_ADOPT_ANY (4) succeeds;
//  - setiopolicy_np / getiopolicy_np round-trip for process and thread scopes;
//  - setrlimit(RLIMIT_NOFILE, 512) does not break fileport_makeport;
//  - mach_thread_self() grants a send uref balanced by mach_port_deallocate();
//  - mach_port_set_context() / mach_port_get_context() round-trip;
//  - IOKit Root entry publishes OSKernelCPUType and OSKernelCPUSubtype.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <pthread.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>

extern int __proc_info(int callnum, int pid, uint32_t flavor, uint64_t arg, void* buffer, int buffersize);
extern int __mac_syscall(const char* policy, int call, void* arg);
extern int fileport_makeport(int fd, mach_port_t* port);
extern kern_return_t mach_voucher_attr_command(mach_voucher_t, mach_voucher_attr_key_t, mach_voucher_attr_command_t,
                                               mach_voucher_attr_content_t, mach_voucher_attr_content_size_t,
                                               mach_voucher_attr_content_t, mach_voucher_attr_content_size_t*);

static void* pidpath_worker(void* arg) {
  int* fail = (int*)arg;
  for (int i = 0; i < 64; ++i) {
    char buf[1024];
    memset(buf, 0, sizeof buf);
    int r = __proc_info(2 /*PROC_INFO_CALL_PIDINFO*/, getpid(), 11 /*PROC_PIDPATHINFO*/, 1, buf, sizeof buf);
    if (r != 0 || strstr(buf, "bootfixes") == NULL) {
      *fail = 1;
      return NULL;
    }
  }
  return NULL;
}

int main(void) {
  int bad = 0;

  // 1. PROC_PIDPATHINFO return value & multithreaded safety.
  {
    pthread_t th[4];
    int fails[4] = {};
    for (int i = 0; i < 4; ++i) pthread_create(&th[i], NULL, pidpath_worker, &fails[i]);
    for (int i = 0; i < 4; ++i) pthread_join(th[i], NULL);
    int ok = !(fails[0] || fails[1] || fails[2] || fails[3]);
    printf("proc_pidpathinfo: %s\n", ok ? "ok" : "FAIL");
    bad += !ok;
  }

  // 2. chflags / fchflags / stat / fstat / getattrlist(ATTR_CMN_FLAGS) + Sandbox 0x105.
  {
    char tmpl[] = "/tmp/idroid_bootfixes_XXXXXX";
    int fd = mkstemp(tmpl);
    int ok = 0;
    if (fd >= 0) {
      uint32_t want = UF_HIDDEN | 0x80u /*UF_DATAVAULT*/;
      int rc1 = chflags(tmpl, want);
      struct stat st1 = {}, st2 = {};
      int rs1 = stat(tmpl, &st1);
      int rs2 = fstat(fd, &st2);
      struct attrlist al = {.bitmapcount = ATTR_BIT_MAP_COUNT, .commonattr = ATTR_CMN_FLAGS};
      struct { uint32_t len; uint32_t flags; } ab = {};
      int rg = getattrlist(tmpl, &al, &ab, sizeof ab, 0);

      int rc2 = fchflags(fd, UF_HIDDEN);
      struct stat st3 = {};
      int rs3 = fstat(fd, &st3);

      struct { int64_t fd; const char* sc; } sc_arg = {fd, "TestVaultClass"};
      int rm = __mac_syscall("Sandbox", 0x105, &sc_arg);
      char xbuf[64] = {};
      ssize_t xn = fgetxattr(fd, "com.apple.rootless", xbuf, sizeof xbuf - 1, 0, 0);

      ok = (rc1 == 0 && rs1 == 0 && rs2 == 0 && rg == 0 &&
            st1.st_flags == want && st2.st_flags == want && ab.flags == want &&
            rc2 == 0 && rs3 == 0 && st3.st_flags == UF_HIDDEN &&
            rm == 0 && xn == (ssize_t)strlen("TestVaultClass") && strcmp(xbuf, "TestVaultClass") == 0);
      printf("flags+datavault: st=%#x fst=%#x gal=%#x fst2=%#x mac=%d xattr='%s' (%zd) -> %s\n",
             st1.st_flags, st2.st_flags, ab.flags, st3.st_flags, rm, xbuf, xn, ok ? "ok" : "FAIL");
      close(fd);
      unlink(tmpl);
    }
    bad += !ok;
  }

  // 3. mach_voucher_attr_command BANK_PERSONA_ADOPT_ANY (4).
  {
    struct {
      mach_voucher_attr_recipe_data_t r;
      struct { uint32_t persona_id; uint64_t unique_pid; } info;
    } recipe = {{.key = MACH_VOUCHER_ATTR_KEY_BANK, .command = 611 /*BANK_MODIFY_PERSONA*/, .content_size = 16},
                {1001, 0}};
    mach_voucher_t kv = MACH_VOUCHER_NULL;
    kern_return_t kr1 = host_create_mach_voucher(mach_host_self(), (mach_voucher_attr_raw_recipe_array_t)&recipe,
                                                 sizeof recipe, &kv);
    uint32_t adopt_any = 0;
    mach_voucher_attr_content_size_t sz = sizeof adopt_any;
    kern_return_t kr2 = kv ? mach_voucher_attr_command(kv, MACH_VOUCHER_ATTR_KEY_BANK, 4 /*BANK_PERSONA_ADOPT_ANY*/,
                                                       NULL, 0, (mach_voucher_attr_content_t)&adopt_any, &sz)
                           : KERN_FAILURE;
    int ok = (kr1 == KERN_SUCCESS && kv != MACH_VOUCHER_NULL && kr2 == KERN_SUCCESS && sz == 4 && adopt_any == 1);
    printf("voucher adopt_any: kr1=%d kr2=%d sz=%u val=%u -> %s\n", kr1, kr2, sz, adopt_any, ok ? "ok" : "FAIL");
    if (kv) mach_port_deallocate(mach_task_self(), kv);
    bad += !ok;
  }

  // 4. setiopolicy_np / getiopolicy_np (process & thread scopes).
  {
    int sp = setiopolicy_np(IOPOL_TYPE_DISK, IOPOL_SCOPE_PROCESS, IOPOL_THROTTLE);
    int gp = getiopolicy_np(IOPOL_TYPE_DISK, IOPOL_SCOPE_PROCESS);
    int st = setiopolicy_np(IOPOL_TYPE_DISK, IOPOL_SCOPE_THREAD, IOPOL_UTILITY);
    int gt = getiopolicy_np(IOPOL_TYPE_DISK, IOPOL_SCOPE_THREAD);
    int gp2 = getiopolicy_np(IOPOL_TYPE_DISK, IOPOL_SCOPE_PROCESS);
    int ok = (sp == 0 && gp == IOPOL_THROTTLE && st == 0 && gt == IOPOL_UTILITY && gp2 == IOPOL_THROTTLE);
    printf("iopolicy: proc=%d thr=%d proc2=%d -> %s\n", gp, gt, gp2, ok ? "ok" : "FAIL");
    bad += !ok;
  }

  // 5. setrlimit(RLIMIT_NOFILE, 512) must not break fileport_makeport.
  {
    struct rlimit rl = {512, 512}, got = {};
    int sr = setrlimit(RLIMIT_NOFILE, &rl);
    int gr = getrlimit(RLIMIT_NOFILE, &got);
    int pfd[2] = {-1, -1};
    int pr = pipe(pfd);
    mach_port_t fp = MACH_PORT_NULL;
    int fr = pr == 0 ? fileport_makeport(pfd[0], &fp) : -1;
    int ok = (sr == 0 && gr == 0 && got.rlim_cur == 512 && got.rlim_max == 512 && fr == 0 && fp != MACH_PORT_NULL);
    printf("rlimit_nofile+fileport: cur=%llu max=%llu fr=%d port=%#x -> %s\n",
           (unsigned long long)got.rlim_cur, (unsigned long long)got.rlim_max, fr, fp, ok ? "ok" : "FAIL");
    if (fp != MACH_PORT_NULL) mach_port_deallocate(mach_task_self(), fp);
    if (pfd[0] >= 0) close(pfd[0]);
    if (pfd[1] >= 0) close(pfd[1]);
    bad += !ok;
  }

  // 6. mach_thread_self() send-right refcount balanced by mach_port_deallocate().
  {
    for (int i = 0; i < 16; ++i) {
      mach_port_t th = mach_thread_self();
      mach_port_deallocate(mach_task_self(), th);
    }
    mach_port_t th = mach_thread_self();
    exception_mask_t masks[EXC_TYPES_COUNT];
    mach_msg_type_number_t cnt = EXC_TYPES_COUNT;
    mach_port_t ports[EXC_TYPES_COUNT];
    exception_behavior_t behaviors[EXC_TYPES_COUNT];
    thread_state_flavor_t flavors[EXC_TYPES_COUNT];
    kern_return_t kr = thread_get_exception_ports(th, EXC_MASK_ALL, masks, &cnt, ports, behaviors, flavors);
    mach_port_deallocate(mach_task_self(), th);
    int ok = (kr == KERN_SUCCESS);
    printf("mach_thread_self urefs: kr=%d -> %s\n", kr, ok ? "ok" : "FAIL");
    bad += !ok;
  }

  // 7. mach_port_set_context / mach_port_get_context round-trip.
  {
    mach_port_t p = MACH_PORT_NULL;
    kern_return_t kr1 = mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &p);
    mach_port_context_t want = 0x123456789abcdef0ULL, got = 0;
    kern_return_t kr2 = mach_port_set_context(mach_task_self(), p, want);
    kern_return_t kr3 = mach_port_get_context(mach_task_self(), p, &got);
    int ok = (kr1 == KERN_SUCCESS && kr2 == KERN_SUCCESS && kr3 == KERN_SUCCESS && got == want);
    printf("port_context: kr=%d/%d/%d got=%#llx -> %s\n", kr1, kr2, kr3, (unsigned long long)got, ok ? "ok" : "FAIL");
    if (p != MACH_PORT_NULL) mach_port_destruct(mach_task_self(), p, 0, want);
    bad += !ok;
  }

  // 8. IOKit Root entry OSKernelCPUType / OSKernelCPUSubtype.
  {
    io_registry_entry_t root = IORegistryGetRootEntry(kIOMainPortDefault);
    CFTypeRef ct = root ? IORegistryEntryCreateCFProperty(root, CFSTR("OSKernelCPUType"), kCFAllocatorDefault, 0) : NULL;
    CFTypeRef cs = root ? IORegistryEntryCreateCFProperty(root, CFSTR("OSKernelCPUSubtype"), kCFAllocatorDefault, 0) : NULL;
    int32_t ctype = 0, csub = 0;
    int ok = (ct && CFGetTypeID(ct) == CFNumberGetTypeID() && CFNumberGetValue(ct, kCFNumberSInt32Type, &ctype) &&
              cs && CFGetTypeID(cs) == CFNumberGetTypeID() && CFNumberGetValue(cs, kCFNumberSInt32Type, &csub) &&
              ctype == 0x0100000C && csub == 2);
    printf("iokit root cpu: type=%#x sub=%d -> %s\n", ctype, csub, ok ? "ok" : "FAIL");
    if (ct) CFRelease(ct);
    if (cs) CFRelease(cs);
    if (root) IOObjectRelease(root);
    bad += !ok;
  }

  // 9. fsync validates fd (no-op on open fd, EBADF on invalid fd) and sync returns cleanly.
  {
    char tmpl[] = "/tmp/idroid_fsync_XXXXXX";
    int fd = mkstemp(tmpl);
    int r1 = fd >= 0 ? fsync(fd) : -1;
    errno = 0;
    int r2 = fsync(9999);
    int e2 = errno;
    sync();
    int ok = (fd >= 0 && r1 == 0 && r2 == -1 && e2 == EBADF);
    printf("fsync+sync: r1=%d r2=%d e2=%d -> %s\n", r1, r2, e2, ok ? "ok" : "FAIL");
    if (fd >= 0) { close(fd); unlink(tmpl); }
    bad += !ok;
  }

  // 10. Immutable system path stat / fstat / getattrlist fast-path (uid=0, gid=0, flags=0).
  {
    const char* p = "/System/Library/CoreServices/SystemVersion.plist";
    struct stat st1 = {}, st2 = {};
    int r1 = stat(p, &st1);
    int fd = open(p, O_RDONLY);
    int r2 = fd >= 0 ? fstat(fd, &st2) : -1;
    struct attrlist al = {.bitmapcount = ATTR_BIT_MAP_COUNT,
                          .commonattr = ATTR_CMN_OWNERID | ATTR_CMN_GRPID | ATTR_CMN_ACCESSMASK | ATTR_CMN_FLAGS};
    struct { uint32_t len; uid_t uid; gid_t gid; uint32_t mode; uint32_t flags; } ab = {};
    int r3 = getattrlist(p, &al, &ab, sizeof ab, 0);
    if (fd >= 0) close(fd);
    int ok = (r1 == 0 && r2 == 0 && r3 == 0 &&
              st1.st_uid == 0 && st1.st_gid == 0 && st1.st_flags == 0 &&
              st2.st_uid == 0 && st2.st_gid == 0 && st2.st_flags == 0 &&
              ab.uid == 0 && ab.gid == 0 && ab.flags == 0 && (ab.mode & 0444) == 0444);
    printf("syspath stat+gal: uid=%u/%u/%u flags=%#x/%#x/%#x -> %s\n",
           st1.st_uid, st2.st_uid, ab.uid, st1.st_flags, st2.st_flags, ab.flags, ok ? "ok" : "FAIL");
    bad += !ok;
  }

  // 11. Repeated posix_spawn exercises shared-cache RO reuse + IPC task slot reuse.
  {
    extern char** environ;
    char* argv[] = {"/usr/local/bin/hello", NULL};
    int ok = 1;
    for (int i = 0; i < 6; ++i) {
      pid_t pid = 0;
      int rc = posix_spawn(&pid, argv[0], NULL, NULL, argv, environ);
      int st = 0;
      if (rc != 0 || waitpid(pid, &st, 0) != pid || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        ok = 0;
        break;
      }
    }
    printf("multi-spawn cache+task reuse: %s\n", ok ? "ok" : "FAIL");
    bad += !ok;
  }

  printf(bad ? "FAILED\n" : "done\n");
  return bad ? 1 : 0;
}
