#include "memobj.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <cstring>

#include "ipc.h"
#include "log.h"
#include "path.h"
#include "proc.h"
#include "shm.h"
#include "vm.h"

namespace idroid::memobj {
namespace {

// An entry (a VM object, in XNU's terms) lives while a port names it or a process has it
// mapped. Ports are counted here; mappings are not (they end with munmap and with a
// process's death), so entries no port names are looked for in the processes' maps from
// time to time and the unmapped ones freed (collect()).
struct Entry {
  bool used;
  int32_t owner;  // host pid of the process that made it
  int32_t ports;  // kernel-object ports naming it (and 1 while it is being made)
  uint64_t size;
};

constexpr int kEntries = 4096;

struct Table {
  shm::Lock lock;
  int32_t used;          // entries in use
  int32_t collect_at;    // collect when `used` reaches this
  Entry entries[kEntries];
};

Table* g;

void ensure_table() {
  // The first use happens in the first process (launchd) before any fork that needs it;
  // creating it later in a child would not be seen by the others.
  static bool done = false;
  if (done) return;
  done = true;
  if (!g) g = shm::make<Table>();
}


// Entries live in files beside the guest root, so every process can open them by name
// (another process's memfd cannot be reopened through /proc under Android's policy).
void file_of(int i, char* out, size_t cap) {
  snprintf(out, cap, "%s/mem-%d", path::shm_dir(), i);
}

// An fd for entry i in this process.
int fd_for(int i) {
  Entry e;
  {
    shm::Hold h(g->lock);
    e = g->entries[i];
  }
  if (!e.used) return -1;
  char p[path::kMax + 64];
  file_of(i, p, sizeof p);
  int fd = open(p, O_RDWR | O_CLOEXEC);
  if (fd < 0) logf("ikernel: memory entry %d: open %s: %s", i, p, strerror(errno));
  return fd;
}

// Frees entry i: its file goes; pages still mapped somewhere stay with those mappings.
// Lock held.
void free_entry(int i) {
  char p[path::kMax + 64];
  file_of(i, p, sizeof p);
  unlink(p);
  g->entries[i].used = false;
  g->used--;
}

// Frees the entries that no port names and no process maps. Lock held.
void collect() {
  static bool mapped[kEntries];
  memset(mapped, 0, sizeof mapped);
  int32_t pids[1024];
  int n = proc::host_pids(pids, 1024);
  constexpr size_t kCap = 8 << 20;
  void* mem = mmap(nullptr, kCap, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (mem == MAP_FAILED) return;
  char* buf = static_cast<char*>(mem);
  bool complete = true;
  for (int k = 0; k < n && complete; ++k) {
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", pids[k]);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
      // Gone is fine; a process that cannot be looked at may map anything.
      if (errno != ENOENT && errno != ESRCH) complete = false;
      continue;
    }
    size_t len = 0;
    ssize_t r;
    while (len < kCap - 1 && (r = read(fd, buf + len, kCap - 1 - len)) > 0) len += static_cast<size_t>(r);
    close(fd);
    if (len >= kCap - 1) complete = false;
    buf[len] = 0;
    for (const char* m = buf; (m = strstr(m, "/.ikernel-shm/mem-")); ) {
      m += strlen("/.ikernel-shm/mem-");
      int i = atoi(m);
      if (i > 0 && i < kEntries) mapped[i] = true;
    }
  }
  munmap(mem, kCap);
  int freed = 0;
  if (complete)
    for (int i = 1; i < kEntries; ++i)
      if (g->entries[i].used && __atomic_load_n(&g->entries[i].ports, __ATOMIC_ACQUIRE) <= 0 && !mapped[i]) {
        free_entry(i);
        ++freed;
      }
  // Next time when as many again have been made (a scan reads every process's maps).
  g->collect_at = g->used * 2 < 256 ? 256 : g->used * 2;
  if (g->collect_at > kEntries - 64) g->collect_at = kEntries - 64;
  ILOG(kVm, "memory entries: %d freed, %d in use%s", freed, g->used, complete ? "" : " (a process could not be read)");
}

// One more port names entry i. False if there is no such entry (any more).
bool retain(int i) {
  shm::Hold h(g->lock);
  if (i <= 0 || i >= kEntries || !g->entries[i].used) return false;
  __atomic_add_fetch(&g->entries[i].ports, 1, __ATOMIC_ACQ_REL);
  return true;
}

uint32_t port_for(int i) { return ipc::kobject_port(mig::Kobj::kMemEntry, static_cast<uint64_t>(i)); }

int new_backing(uint64_t len, int* index) {
  int idx;
  {
    shm::Hold h(g->lock);
    if (g->collect_at == 0) g->collect_at = 256;
    if (g->used >= g->collect_at) collect();
    idx = -1;
    for (int pass = 0; pass < 2 && idx < 0; ++pass) {
      for (int i = 1; i < kEntries; ++i)
        if (!g->entries[i].used) { g->entries[i] = {true, static_cast<int32_t>(getpid()), 1, len}; idx = i; break; }
      if (idx < 0 && pass == 0) collect();
    }
    if (idx >= 0) g->used++;
  }
  if (idx < 0) {
    logf("ikernel: out of memory entries");
    return -1;
  }
  char p[path::kMax + 64];
  mkdir(path::shm_dir(), 0777);
  file_of(idx, p, sizeof p);
  int fd = open(p, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0 || ftruncate(fd, static_cast<off_t>(len)) != 0) {
    logf("ikernel: memory entry %d of %llu bytes: %s", idx, (unsigned long long)len, strerror(errno));
    if (fd >= 0) close(fd);
    shm::Hold h(g->lock);
    free_entry(idx);
    return -1;
  }
  *index = idx;
  return fd;
}

// One line of /proc/self/maps: the host mapping containing an address.
struct MapInfo {
  uint64_t lo, hi, offset;
  int prot;
  bool shared;
  char path[path::kMax];
};

bool map_info(uint64_t addr, MapInfo* out) {
  int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  // Per call (trap handlers run on many threads at once); maps files are large.
  constexpr size_t kCap = 4 << 20;
  void* mem = mmap(nullptr, kCap, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (mem == MAP_FAILED) { close(fd); return false; }
  char* buf = static_cast<char*>(mem);
  size_t len = 0;
  ssize_t r;
  while (len < kCap - 1 && (r = read(fd, buf + len, kCap - 1 - len)) > 0) len += static_cast<size_t>(r);
  close(fd);
  buf[len] = 0;
  bool found = false;
  for (char* line = buf; line && *line;) {
    char* next = strchr(line, '\n');
    if (next) *next++ = 0;
    unsigned long long lo, hi, off;
    char perms[8] = {};
    int pos = 0;
    if (sscanf(line, "%llx-%llx %7s %llx %*s %*s%n", &lo, &hi, perms, &off, &pos) >= 4 && addr >= lo && addr < hi) {
      out->lo = lo; out->hi = hi; out->offset = off;
      out->prot = (perms[0] == 'r' ? PROT_READ : 0) | (perms[1] == 'w' ? PROT_WRITE : 0) | (perms[2] == 'x' ? PROT_EXEC : 0);
      out->shared = perms[3] == 's';
      const char* p = line + pos;
      while (*p == ' ') ++p;
      snprintf(out->path, sizeof out->path, "%s", p);
      found = true;
      break;
    }
    line = next;
  }
  munmap(mem, kCap);
  return found;
}

// The memory entry whose file backs guest address addr in this process (-1: none).
// Making an entry from such a range shares that object, as XNU does, instead of copying.
int entry_backing(uint64_t addr) {
  MapInfo mi;
  if (!map_info(addr, &mi)) return -1;
  // (Not the file of an entry that was freed while this mapping stayed: "... (deleted)".)
  const char* m = strstr(mi.path, "/.ikernel-shm/mem-");
  return m && !strstr(m, "(deleted)") ? atoi(m + strlen("/.ikernel-shm/mem-")) : -1;
}

}  // namespace

void init() { ensure_table(); }

// Called with the IPC lock held: takes no lock of its own (an entry a port names is not
// freed under it, so the count is all that changes).
void port_gone(uint64_t index) {
  if (!g || index == 0 || index >= kEntries) return;
  __atomic_sub_fetch(&g->entries[index].ports, 1, __ATOMIC_ACQ_REL);
}

int make_entry(uint64_t* size, uint64_t offset, uint32_t permission, uint32_t parent, uint32_t* name) {
  ensure_table();
  uint64_t len = vm::round_up(*size);
  if (!len) return 4;
  int fd = -1;
  if (parent) {
    uint64_t pidx = 0;
    if (ipc::kobject_of(parent, &pidx) != mig::Kobj::kMemEntry || !retain(static_cast<int>(pidx))) return 4;
    // A sub-range of an existing entry: share its object (offsets are applied at map).
    *name = port_for(static_cast<int>(pidx));
    return 0;
  }
  int idx = -1;
  fd = new_backing(len, &idx);
  if (fd < 0) return 6;  // KERN_RESOURCE_SHORTAGE
  if (!(permission & 0x020000 /*NAMED_CREATE*/)) {
    // From existing memory at `offset` in this task: copy it into the memfd, and for
    // a shared extract (VM_SHARE, or a plain named entry) put the memfd in its place so
    // both sides see the same pages.
    uint64_t addr = vm::round_down(offset);
    if (!vm::range_in_guest(addr, len)) { close(fd); port_gone(static_cast<uint64_t>(idx)); return 1; }
    int shared = entry_backing(addr);
    if (shared > 0 && retain(shared)) {
      // Already a memory entry here: hand out that object again.
      close(fd);
      { shm::Hold h(g->lock); free_entry(idx); }
      *size = len;
      *name = port_for(shared);
      ILOG(kVm, "memory entry from %#llx: shares entry %d", (unsigned long long)offset, shared);
      return 0;
    }
    void* tmp = mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (tmp == MAP_FAILED) { close(fd); port_gone(static_cast<uint64_t>(idx)); return 6; }
    // Page by page through process_vm_readv: a page that cannot be read (a file mapping
    // past its end, an inaccessible page) stays zero instead of faulting the kernel.
    for (uint64_t off = 0; off < len; off += vm::kPage) {
      struct iovec local{static_cast<uint8_t*>(tmp) + off, vm::kPage};
      struct iovec remote{reinterpret_cast<void*>(addr + off), vm::kPage};
      if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) != static_cast<ssize_t>(vm::kPage))
        ILOG(kVm, "memory entry %d: page %#llx unreadable, left zero", idx, (unsigned long long)(addr + off));
    }
    munmap(tmp, len);
    if (!(permission & 0x200000 /*VM_COPY*/)) {
      // The entry's permission limits what others map; the owner's range keeps its own
      // access (read-write: entries are made from data).
      vm::note_ro_cache_write(addr, len);
      if (mmap(reinterpret_cast<void*>(addr), len, PROT_READ | PROT_WRITE,
               MAP_SHARED | MAP_FIXED, fd, 0) == MAP_FAILED) { close(fd); port_gone(static_cast<uint64_t>(idx)); return 1; }
    }
  }
  close(fd);
  *size = len;
  *name = port_for(idx);  // takes over the reference the entry was made with
  ILOG(kVm, "memory entry %d: %#llx bytes (flags %#x) from %#llx", idx, (unsigned long long)len, permission,
       (unsigned long long)offset);
  return 0;
}

int map_entry(uint64_t index, uint64_t* addr_io, uint64_t size, uint64_t mask, uint32_t flags,
              uint64_t offset, bool copy, int cur_prot) {
  ensure_table();
  int fd = fd_for(static_cast<int>(index));
  if (fd < 0) return 4;
  if (!size) {
    shm::Hold h(g->lock);
    size = g->entries[index].size - offset;
  }
  uint64_t len = vm::round_up(size);
  uint64_t addr = *addr_io;
  // The mapping may reach past the object's end (rounded sizes, offsets into it): grow
  // the file so those pages read as zeros instead of raising SIGBUS.
  struct stat st;
  if (fstat(fd, &st) == 0 && static_cast<uint64_t>(st.st_size) < offset + len)
    (void)ftruncate(fd, static_cast<off_t>(offset + len));
  // Reserve the range like an anonymous allocation, then put the object there.
  int kr = vm::map_anon(&addr, len, mask, flags, PROT_NONE);
  if (kr) { close(fd); return kr; }
  void* r = mmap(reinterpret_cast<void*>(addr), len, cur_prot ? cur_prot : PROT_READ,
                 (copy ? MAP_PRIVATE : MAP_SHARED) | MAP_FIXED, fd, static_cast<off_t>(offset));
  close(fd);
  if (r == MAP_FAILED) {
    vm::release(addr, len);
    return 3;
  }
  *addr_io = addr;
  ILOG(kVm, "map memory entry %llu at %#llx+%#llx", (unsigned long long)index, (unsigned long long)addr,
       (unsigned long long)len);
  return 0;
}

namespace {

// mach_vm_remap without copy: the pages at [start, start + len) at dst too, so that a
// write at either address is read at the other (AttributeGraph grows its table so and keeps
// using pointers into the old one: with a copy, every SwiftUI program stopped at
// "attribute failed to set an initial value" once its table had grown). Shared memory is
// mapped again; private anonymous memory first becomes shared memory of this process. False,
// with dst to be filled another way, where part of the range is neither.
bool share_range(uint64_t start, uint64_t len, uint64_t dst) {
  for (uint64_t p = start; p < start + len;) {
    MapInfo mi;
    if (!map_info(p, &mi)) return false;
    const uint64_t n = (mi.hi < start + len ? mi.hi : start + len) - p;
    if (!mi.shared) {
      const bool anonymous = mi.path[0] == 0 || mi.path[0] == '[';
      if (!anonymous || (mi.prot & PROT_EXEC) || !vm::make_shareable(p, n, mi.prot)) return false;
    }
    if (!vm::share_at(p, n, dst + (p - start))) return false;
    p += n;
  }
  return true;
}

}  // namespace

int remap(uint64_t* addr_io, uint64_t size, uint64_t mask, uint32_t flags, uint64_t src, bool copy,
          int* cur, int* max) {
  uint64_t off_in_page = src & (vm::kPage - 1);
  uint64_t start = vm::round_down(src);
  uint64_t len = vm::round_up(size + off_in_page);
  if (!vm::range_in_guest(start, len)) return 1;
  MapInfo mi;
  if (!map_info(start, &mi)) return 1;
  uint64_t addr = *addr_io;
  int kr = vm::map_anon(&addr, len, mask, flags, PROT_NONE);
  if (kr) return kr;
  bool whole = start + len <= mi.hi;
  bool done = false;
  const bool shared = !copy && share_range(start, len, addr);
  if (shared) {
    done = true;
  } else if (whole && mi.path[0] == '/') {
    // File-backed (shared cache, a memory entry): map the same file pages, shared for a
    // memory entry without copy, private otherwise; code stays executable.
    int fd = open(mi.path, (mi.prot & PROT_WRITE) && mi.shared ? O_RDWR | O_CLOEXEC : O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
      int mf = (mi.shared && !copy ? MAP_SHARED : MAP_PRIVATE) | MAP_FIXED;
      int prot = mi.prot;
      if (!mi.shared) prot |= mi.prot & PROT_WRITE;
      void* r = mmap(reinterpret_cast<void*>(addr), len, prot, mf, fd,
                     static_cast<off_t>(mi.offset + (start - mi.lo)));
      close(fd);
      done = r != MAP_FAILED;
      // Private writable data may differ from the file: copy the current bytes.
      if (done && !mi.shared && (mi.prot & PROT_WRITE)) {
        struct iovec l{reinterpret_cast<void*>(addr), len}, rm{reinterpret_cast<void*>(start), len};
        process_vm_readv(getpid(), &l, 1, &rm, 1, 0);
      }
    }
  }
  if (!done) {
    // Anonymous memory: a copy (sharing would need the source moved into a file).
    if (!copy) ILOG(kMissing, "mach_vm_remap %#llx: shared remap of anonymous memory done as a copy",
                    (unsigned long long)src);
    mmap(reinterpret_cast<void*>(addr), len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    for (uint64_t o = 0; o < len; o += vm::kPage) {
      struct iovec l{reinterpret_cast<void*>(addr + o), vm::kPage}, rm{reinterpret_cast<void*>(start + o), vm::kPage};
      process_vm_readv(getpid(), &l, 1, &rm, 1, 0);
    }
    mprotect(reinterpret_cast<void*>(addr), len, mi.prot);
  }
  *addr_io = addr + off_in_page;
  *cur = mi.prot;
  *max = 7;
  ILOG(kVm, "remap %#llx+%#llx -> %#llx (%s)", (unsigned long long)src, (unsigned long long)size,
       (unsigned long long)*addr_io, shared ? "the same pages" : done ? mi.path : "copy");
  return 0;
}

}  // namespace idroid::memobj
