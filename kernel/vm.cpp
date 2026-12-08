#include "vm.h"

#include <atomic>
#include <cerrno>
#include <cstring>
#include <sys/mman.h>

#include "log.h"

namespace idroid::vm {
namespace {

constexpr uint64_t kPages = (kGuestHi - kGuestLo) / kPage;
uint64_t g_bits[kPages / 64];  // 1 = used
std::atomic_flag g_lock = ATOMIC_FLAG_INIT;

struct Guard {
  Guard() { while (g_lock.test_and_set(std::memory_order_acquire)) {} }
  ~Guard() { g_lock.clear(std::memory_order_release); }
};

inline bool used(uint64_t p) { return (g_bits[p >> 6] >> (p & 63)) & 1; }

void set_range(uint64_t p, uint64_t n, bool v) {
  for (uint64_t i = p; i < p + n; ++i) {
    if (v) g_bits[i >> 6] |= 1ull << (i & 63);
    else g_bits[i >> 6] &= ~(1ull << (i & 63));
  }
}

}  // namespace

void reserve_all() {
  void* r = mmap(reinterpret_cast<void*>(kGuestLo), kGuestHi - kGuestLo, PROT_NONE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
  if (r != reinterpret_cast<void*>(kGuestLo))
    fatal("cannot reserve the guest range %#llx..%#llx: %s", (unsigned long long)kGuestLo,
          (unsigned long long)kGuestHi, strerror(errno));
  // Nothing is handed out above the commpage nesting area.
  set_range((kNestingStart - kGuestLo) / kPage, (kGuestHi - kNestingStart) / kPage, true);
}

void reset() {
  mmap(reinterpret_cast<void*>(kGuestLo), kGuestHi - kGuestLo, PROT_NONE,
       MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0);
  for (auto& w : g_bits)  // (not memset: untouched pages of the map stay shared with the parent)
    if (w) w = 0;
  g_lock.clear();
  set_range((kNestingStart - kGuestLo) / kPage, (kGuestHi - kNestingStart) / kPage, true);
}

void mark(uint64_t addr, uint64_t len, bool v) {
  Guard g;
  set_range((addr - kGuestLo) / kPage, round_up(len) / kPage, v);
}

bool is_free(uint64_t addr, uint64_t len) {
  if (!range_in_guest(addr, len)) return false;
  Guard g;
  uint64_t p = (addr - kGuestLo) / kPage, n = round_up(len) / kPage;
  for (uint64_t i = p; i < p + n; ++i)
    if (used(i)) return false;
  return true;
}

uint64_t allocate(uint64_t len, uint64_t hint, uint64_t align) {
  uint64_t n = round_up(len) / kPage;
  if (n == 0) return 0;
  uint64_t step = align / kPage;
  Guard g;
  auto search = [&](uint64_t from, uint64_t to) -> uint64_t {
    uint64_t p = (from + step - 1) / step * step;
    while (p + n <= to) {
      uint64_t i = 0;
      while (i < n && !used(p + i)) ++i;
      if (i == n) {
        set_range(p, n, true);
        return kGuestLo + p * kPage;
      }
      p = (p + i + 1 + step - 1) / step * step;
    }
    return UINT64_MAX;
  };
  uint64_t h = hint < kGuestLo ? 0 : (round_down(hint) - kGuestLo) / kPage;
  uint64_t top = (kNestingStart - kGuestLo) / kPage;
  uint64_t r = search(h, top);
  if (r == UINT64_MAX && h) r = search(0, top);
  return r == UINT64_MAX ? 0 : r;
}

void release(uint64_t addr, uint64_t len) {
  len = round_up(len);
  ILOG(kVm, "release %#llx+%#llx", (unsigned long long)addr, (unsigned long long)len);
  mmap(reinterpret_cast<void*>(addr), len, PROT_NONE,
       MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0);
  mark(addr, len, false);
}

bool is_heap_tag(uint32_t tag) {
  switch (tag) {
    case 2: case 3: case 4: case 7: case 9: case 12: case 13: case 42: case 43: case 45:
    case 51: case 53: case 70: case 88: case 89: case 100:
      return true;
    default:
      return false;
  }
}

int map_anon(uint64_t* addr_io, uint64_t size, uint64_t mask, uint32_t flags, int prot) {
  uint64_t len = round_up(size);
  if (!len) return 4;  // KERN_INVALID_ARGUMENT
  uint64_t addr = *addr_io;
  uint64_t align = kPage;
  if (mask >= kPage) align = mask + 1;
  if (flags & 1) {  // VM_FLAGS_ANYWHERE
    bool heap = is_heap_tag(flags >> 24);
    uint64_t lo = heap ? kHeapRangeLo : kGuestLo, hi = heap ? kHeapRangeHi : kDefaultRangeEnd;
    uint64_t hint = (addr >= lo && addr < hi) ? addr : (heap ? kHeapRangeLo : kAllocHint);
    addr = allocate(len, hint, align);
    if (addr && (addr < lo || addr + len > hi)) {  // spilled out of its range
      mark(addr, len, false);
      addr = 0;
    }
    if (!addr) return 3;  // KERN_NO_SPACE
  } else if (!range_in_guest(addr, len) || (addr & (kPage - 1))) {
    return 1;  // KERN_INVALID_ADDRESS
  } else if (!(flags & 0x4000) && !is_free(addr, len)) {
    return 3;
  }
  if (mmap(reinterpret_cast<void*>(addr), len, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED)
    return 3;
  mark(addr, len, true);
  *addr_io = addr;
  ILOG(kVm, "vm_map anon %#llx+%#llx flags %#x prot %d", (unsigned long long)addr,
       (unsigned long long)len, flags, prot);
  return 0;
}

int protect(uint64_t a, uint64_t size, int prot) {
  uint64_t addr = round_down(a), len = round_up(a + size - addr);
  if (!len) return 0;
  if (!range_in_guest(addr, len)) return 1;
  return mprotect(reinterpret_cast<void*>(addr), len, prot) == 0 ? 0 : 2;  // KERN_PROTECTION_FAILURE
}

int deallocate(uint64_t a, uint64_t size) {
  uint64_t addr = round_down(a), len = round_up(a + size - addr);
  if (len && range_in_guest(addr, len)) release(addr, len);
  return 0;
}

bool write_code(uint64_t addr, const void* bytes, size_t n) {
  uint64_t page = round_down(addr), len = round_up(addr + n) - page;
  void* at = reinterpret_cast<void*>(page);
  if (mprotect(at, len, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
    memcpy(reinterpret_cast<void*>(addr), bytes, n);
    mprotect(at, len, PROT_READ | PROT_EXEC);
  } else {
    void* copy = mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (copy == MAP_FAILED) return false;
    memcpy(copy, at, len);
    memcpy(static_cast<char*>(copy) + (addr - page), bytes, n);
    if (mprotect(copy, len, PROT_READ | PROT_EXEC) != 0 ||
        mremap(copy, len, len, MREMAP_MAYMOVE | MREMAP_FIXED, at) == MAP_FAILED) {
      munmap(copy, len);
      return false;
    }
  }
  __builtin___clear_cache(reinterpret_cast<char*>(addr), reinterpret_cast<char*>(addr + n));
  return true;
}

}  // namespace idroid::vm
