// Mach memory entries (named memory objects) shared between processes: each is a memfd
// whose owner process, fd and size sit in a table in the shared arena; another process
// maps it by reopening /proc/<owner>/fd/<fd>. Existing private memory is turned into a
// memfd mapping in place when an entry is made from it (MAP_MEM_VM_SHARE).
#pragma once
#include <cstdint>

namespace idroid::memobj {

// Creates the shared table (first process, before any fork).
void init();

// mach_make_memory_entry_64. *size in/out; returns a kern_return_t and the new entry's
// send right name in *name.
int make_entry(uint64_t* size, uint64_t offset, uint32_t permission, uint32_t parent, uint32_t* name);

// A port naming entry `index` is gone (its last send right was released).
void port_gone(uint64_t index);

// mach_vm_map of a memory entry (by its index, the kobject data). Returns a kern_return_t.
int map_entry(uint64_t index, uint64_t* addr, uint64_t size, uint64_t mask, uint32_t flags,
              uint64_t offset, bool copy, int cur_prot);

// mach_vm_remap within this task: maps the pages at src again at *addr (file-backed
// ranges map the same file; others are copied). Returns a kern_return_t.
int remap(uint64_t* addr, uint64_t size, uint64_t mask, uint32_t flags, uint64_t src, bool copy,
          int* cur, int* max);

}  // namespace idroid::memobj
