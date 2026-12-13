#pragma once
#define _SYS_UCONTEXT_H 1
#define _UCONTEXT_H 1
#include <cstddef>
#include <cstdint>
#include <signal.h>  // siginfo_t, which the real <ucontext.h> used to pull in
typedef struct { unsigned long long fault_address; unsigned long long regs[31];
                 unsigned long long sp, pc, pstate; } mcontext_t;
typedef struct { unsigned long long uc_flags, uc_link; unsigned char pad[160];
                 mcontext_t uc_mcontext; } ucontext_t;
