// SPDX-License-Identifier: GPL-3.0-or-later

// Check shared writes, snapshot isolation, and faults during multi-mapping copies.
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

extern kern_return_t mach_vm_copy(vm_map_t, mach_vm_address_t, mach_vm_size_t, mach_vm_address_t);

static int check_copy(int fd, const void* src, size_t size, int split) {
  int private_flags = MAP_PRIVATE | MAP_ANON;
  void* dst = mmap(NULL, size, PROT_READ | PROT_WRITE, private_flags, -1, 0);
  if (dst == MAP_FAILED) return 1;
  size_t start = split ? size / 4 : 0;
  size_t shared_size = split ? size / 2 : size;
  void* shared = mmap((char*)dst + start, shared_size, PROT_READ | PROT_WRITE,
                      MAP_SHARED | MAP_FIXED, fd, 0);
  void* alias = mmap(NULL, shared_size, PROT_READ, MAP_SHARED, fd, 0);
  int bad = shared == MAP_FAILED || alias == MAP_FAILED;
  if (!bad) {
    kern_return_t kr = mach_vm_copy(mach_task_self(), (mach_vm_address_t)src,
                                   size, (mach_vm_address_t)dst);
    bad = kr != KERN_SUCCESS || memcmp(dst, src, size) ||
          memcmp(alias, (const char*)src + start, shared_size);
  }
  if (alias != MAP_FAILED) munmap(alias, shared_size);
  munmap(dst, size);
  return bad;
}

static int check_read_only(const void* src, size_t size) {
  char* dst = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (dst == MAP_FAILED) return 1;
  char* read_only = dst + size / 4;
  int bad = mprotect(read_only, size / 2, PROT_READ) != 0;
  if (!bad) {
    kern_return_t kr = mach_vm_copy(mach_task_self(), (mach_vm_address_t)src,
                                   size, (mach_vm_address_t)dst);
    bad = kr != KERN_PROTECTION_FAILURE;
    for (size_t i = 0; i < size && !bad; ++i) bad = dst[i] != 0;
  }
  munmap(dst, size);
  return bad;
}

static int check_unreadable_source(int fd, size_t size, int unmapped) {
  size_t quarter = size / 4;
  size_t half = size / 2;
  unsigned char* src = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
  unsigned char* dst = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  int bad = src == MAP_FAILED || dst == MAP_FAILED;
  if (!bad) {
    bad = mmap(dst + quarter, half, PROT_READ | PROT_WRITE,
               MAP_SHARED | MAP_FIXED, fd, 0) == MAP_FAILED;
  }
  if (!bad) {
    memset(src, 0x53, size);
    memset(dst, 0x6a, size);
    bad = (unmapped ? munmap(src + quarter, half) : mprotect(src + quarter, half, PROT_NONE)) != 0;
  }
  if (!bad) {
    kern_return_t kr = mach_vm_copy(mach_task_self(), (mach_vm_address_t)src,
                                   size, (mach_vm_address_t)dst);
    bad = kr != (unmapped ? KERN_INVALID_ADDRESS : KERN_PROTECTION_FAILURE);
    for (size_t i = 0; i < size && !bad; ++i) bad = dst[i] != 0x6a;
  }
  if (dst != MAP_FAILED) munmap(dst, size);
  if (src != MAP_FAILED) munmap(src, size);
  return bad;
}

static int check_source_eof(int fd, size_t size) {
  size_t half = size / 2;
  if (ftruncate(fd, half) != 0) return 1;
  unsigned char* src = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  unsigned char* dst = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  int bad = src == MAP_FAILED || dst == MAP_FAILED;
  if (!bad) {
    bad = mmap(dst + half, half, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED, fd, 0) == MAP_FAILED;
  }
  if (!bad) {
    memset(src, 0x53, half);
    memset(dst, 0x6a, size);
    bad = mach_vm_copy(mach_task_self(), (mach_vm_address_t)src, size,
                       (mach_vm_address_t)dst) != KERN_SUCCESS;
    for (size_t i = 0; i < half && !bad; ++i) bad = dst[i] != 0x53 || dst[half + i] != 0;
  }
  if (!bad) {
    // An inaccessible VMA after a readable file tail must still reject the whole copy.
    size_t quarter = size / 4;
    bad = mprotect(src + 3 * quarter, quarter, PROT_NONE) != 0;
    if (!bad) {
      memset(dst, 0x6a, size);
      kern_return_t kr = mach_vm_copy(mach_task_self(), (mach_vm_address_t)src,
                                     size, (mach_vm_address_t)dst);
      bad = kr != KERN_PROTECTION_FAILURE;
      for (size_t i = 0; i < size && !bad; ++i) bad = dst[i] != 0x6a;
    }
  }
  if (dst != MAP_FAILED) munmap(dst, size);
  if (src != MAP_FAILED) munmap(src, size);
  return bad;
}

static int check_shared_alias(int fd, size_t size) {
  size_t quarter = size / 4;
  unsigned char* src = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  unsigned char* dst = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  int bad = src == MAP_FAILED || dst == MAP_FAILED;
  if (!bad) {
    // The middle of dst aliases the last half of src, which the copy still needs to read.
    bad = mmap(dst + quarter, 2 * quarter, PROT_READ | PROT_WRITE,
               MAP_SHARED | MAP_FIXED, fd, 2 * quarter) == MAP_FAILED;
  }
  if (!bad) {
    for (size_t i = 0; i < 4; ++i) memset(src + i * quarter, i + 1, quarter);
    bad = mprotect(src + quarter, quarter, PROT_READ) != 0;
  }
  if (!bad) {
    bad = mach_vm_copy(mach_task_self(), (mach_vm_address_t)src, size,
                       (mach_vm_address_t)dst) != KERN_SUCCESS;
    for (size_t i = 0; i < size && !bad; ++i) bad = dst[i] != i / quarter + 1;
    for (size_t i = 2 * quarter; i < size && !bad; ++i) bad = src[i] != i / quarter;
  }
  if (dst != MAP_FAILED) munmap(dst, size);
  if (src != MAP_FAILED) munmap(src, size);
  return bad;
}

static int all_bytes(const unsigned char* p, size_t n, unsigned char v) {
  for (size_t i = 0; i < n; ++i)
    if (p[i] != v) return 0;
  return 1;
}

// A destination that is no longer allocated, or one read-only mapping, takes nothing.
static int check_whole_destination(int fd, const void* src, size_t size) {
  unsigned char* dst = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (dst == MAP_FAILED || munmap(dst, size) != 0) return 1;
  int bad = mach_vm_copy(mach_task_self(), (mach_vm_address_t)src, size,
                         (mach_vm_address_t)dst) != KERN_INVALID_ADDRESS;

  dst = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (dst == MAP_FAILED) return 1;
  memset(dst, 0x11, size);
  bad |= mprotect(dst, size, PROT_READ) != 0;
  bad |= mach_vm_copy(mach_task_self(), (mach_vm_address_t)src, size,
                      (mach_vm_address_t)dst) != KERN_PROTECTION_FAILURE;
  bad |= !all_bytes(dst, size, 0x11);
  munmap(dst, size);

  if (ftruncate(fd, size) != 0) return 1;
  unsigned char* shared = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
  if (shared == MAP_FAILED) return 1;
  bad |= mach_vm_copy(mach_task_self(), (mach_vm_address_t)src, size,
                      (mach_vm_address_t)shared) != KERN_PROTECTION_FAILURE;
  munmap(shared, size);
  return bad;
}

// A snapshot destination stays writable, and refuses a copy once it is made read-only.
static int check_snapshot_protection(const unsigned char* src, size_t size) {
  unsigned char* dst = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  unsigned char* ro = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (dst == MAP_FAILED || ro == MAP_FAILED) return 1;
  int bad = mach_vm_copy(mach_task_self(), (mach_vm_address_t)src, size,
                         (mach_vm_address_t)dst) != KERN_SUCCESS || memcmp(dst, src, size);
  if (!bad) {
    dst[size - 1] ^= 0xff;
    bad = dst[size - 1] == src[size - 1];
  }
  // Read-only while still an unwritten snapshot.
  bad |= mach_vm_copy(mach_task_self(), (mach_vm_address_t)src, size,
                      (mach_vm_address_t)ro) != KERN_SUCCESS;
  bad |= mprotect(ro, size, PROT_READ) != 0;
  bad |= mach_vm_copy(mach_task_self(), (mach_vm_address_t)dst, size,
                      (mach_vm_address_t)ro) != KERN_PROTECTION_FAILURE;
  bad |= memcmp(ro, src, size) != 0;
  bad |= mprotect(ro, size, PROT_READ | PROT_WRITE) != 0;
  if (!bad) {
    ro[0] ^= 0xff;
    bad = ro[0] == src[0];
  }
  munmap(dst, size);
  munmap(ro, size);
  return bad;
}

// Small copies: faults on either side return an error and leave the destination as it was;
// an overlapping copy moves the bytes as memmove does.
static int check_small(void) {
  const size_t page = getpagesize();
  unsigned char* m = mmap(NULL, 4 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (m == MAP_FAILED) return 1;
  for (size_t i = 0; i < 4 * page; ++i) m[i] = (unsigned char)(i * 7);
  unsigned char* expect = malloc(2 * page);
  memmove(expect, m + 100, 2 * page);
  int bad = mach_vm_copy(mach_task_self(), (mach_vm_address_t)(m + 100), 2 * page,
                         (mach_vm_address_t)m) != KERN_SUCCESS || memcmp(m, expect, 2 * page);
  free(expect);

  // [writable page][read-only page]: a copy across both writes neither.
  memset(m, 0x22, 2 * page);
  bad |= mprotect(m + page, page, PROT_READ) != 0;
  bad |= mach_vm_copy(mach_task_self(), (mach_vm_address_t)(m + 2 * page), 2 * page - 64,
                      (mach_vm_address_t)(m + 32)) != KERN_PROTECTION_FAILURE;
  bad |= !all_bytes(m, 2 * page, 0x22);
  bad |= mprotect(m + page, page, PROT_READ | PROT_WRITE) != 0;

  // An unmapped source, and an unmapped destination.
  bad |= munmap(m + 3 * page, page) != 0;
  bad |= mach_vm_copy(mach_task_self(), (mach_vm_address_t)(m + 3 * page), 64,
                      (mach_vm_address_t)m) != KERN_INVALID_ADDRESS;
  bad |= mach_vm_copy(mach_task_self(), (mach_vm_address_t)m, 64,
                      (mach_vm_address_t)(m + 3 * page)) != KERN_INVALID_ADDRESS;
  bad |= !all_bytes(m, 2 * page, 0x22);
  munmap(m, 3 * page);
  return bad;
}

int main(void) {
  const size_t size = 256 * 1024;
  const int private_flags = MAP_PRIVATE | MAP_ANON;
  void* src = mmap(NULL, size, PROT_READ | PROT_WRITE, private_flags, -1, 0);
  if (src == MAP_FAILED) return 1;
  char file[] = "/tmp/idroid-vmcopy.XXXXXX";
  int fd = mkstemp(file);
  if (fd < 0) return 1;
  unlink(file);
  if (ftruncate(fd, size) < 0) return 1;

  memset(src, 0x53, size);
  int shared = check_copy(fd, src, size, 0);
  // Copy to a private destination so that ikernel can use its existing snapshot path.
  void* snapshot = mmap(NULL, size, PROT_READ | PROT_WRITE, private_flags, -1, 0);
  if (snapshot == MAP_FAILED || mach_vm_copy(mach_task_self(), (mach_vm_address_t)src,
                                             size, (mach_vm_address_t)snapshot)) return 1;
  memset(src, 0x6a, size);
  if (ftruncate(fd, 0) < 0 || ftruncate(fd, size) < 0) return 1;
  int split = check_copy(fd, snapshot, size, 1);
  int isolated = ((const unsigned char*)snapshot)[0] == 0x53;
  int read_only = check_read_only(snapshot, size);
  int alias = check_shared_alias(fd, size);
  int protected_source = check_unreadable_source(fd, size, 0);
  int unmapped_source = check_unreadable_source(fd, size, 1);
  int eof = check_source_eof(fd, size);
  int whole = check_whole_destination(fd, snapshot, size);
  int snapshot_prot = check_snapshot_protection(snapshot, size);
  int small = check_small();
  close(fd);
  munmap(snapshot, size);
  munmap(src, size);
  printf("shared file: %s\nsplit destination: %s\nprivate snapshot isolated: %s\n"
         "read-only destination: %s\nshared alias: %s\nprotected source: %s\n"
         "unmapped source: %s\nsource past EOF: %s\nwhole destination: %s\n"
         "snapshot protection: %s\nsmall copies: %s\n",
         shared ? "FAIL" : "ok", split ? "FAIL" : "ok", isolated ? "ok" : "FAIL",
         read_only ? "FAIL" : "ok", alias ? "FAIL" : "ok", protected_source ? "FAIL" : "ok",
         unmapped_source ? "FAIL" : "ok", eof ? "FAIL" : "ok", whole ? "FAIL" : "ok",
         snapshot_prot ? "FAIL" : "ok", small ? "FAIL" : "ok");
  int bad = shared || split || !isolated || read_only || alias || protected_source ||
            unmapped_source || eof || whole || snapshot_prot || small;
  puts(bad ? "FAILED" : "done");
  return bad;
}
