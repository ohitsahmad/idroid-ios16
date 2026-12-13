// SPDX-License-Identifier: GPL-3.0-or-later

// Mach IPC: ports, port sets, rights in the task's name space, messages and their
// queues, mk_timer ports. One task for now (P1); everything is reachable through ids
// rather than pointers so the tables can move to memory shared between processes (P2).
#pragma once
#include <cstdint>

#include "mig.h"
#include "trap.h"

namespace idroid::ipc {

// Fixed names of this task's kernel-object ports (as XNU hands them out at exec).
inline constexpr uint32_t kTaskName = 0x103;
inline constexpr uint32_t kHostName = 0x203;
inline constexpr uint32_t kHostPrivName = 0x303;
inline constexpr uint32_t kClockName = 0x403;

inline constexpr int kMaxTasks = 512;

// Creates the shared IPC tables (in the shared arena) and the first task.
void init(int32_t pid);
int current_task();

// Processes: a new task for a spawned child (inherits the parent's special ports), the
// switch to it in the new process, and its teardown when the process ends.
// The guest pid of task t (-1: none).
int32_t pid_of_task(int t);
int task_create_for_spawn(int32_t pid, int parent_task);
void become_task(int task);
void task_destroy(int task);
// A send right to task t's task port, inserted into this task's space.
uint32_t task_port_name(int task);
// Task special ports (TASK_BOOTSTRAP_PORT 4, ...): get inserts a send right into this
// task's space; set takes a name from this task's space.
int special_port_get(int task, int which, uint32_t* name);
int special_port_set(int task, int which, uint32_t name);
// Host special ports (HOST_PORT 1, HOST_PRIV_PORT 2, others set by launchd).
int host_special_get(int which, uint32_t* name);
int host_special_set(int which, uint32_t name);
// Registered ports (mach_ports_register/lookup, posix_spawn PSPA_REGISTERED_PORTS).
int registered_get(int task, int which, uint32_t* name);
int registered_set(int task, int which, uint32_t name);

uint32_t semaphore_create(int32_t value);
uint64_t semaphore_destroy(uint32_t name);
uint64_t semaphore_signal(uint32_t name, bool all);
// timeout_ns < 0: forever. Returns KERN_SUCCESS or KERN_OPERATION_TIMED_OUT.
uint64_t semaphore_wait(uint32_t name, int64_t timeout_ns);

// A new kernel-object port (thread, semaphore, ...) with a send right in the task's
// space; returns its name.
uint32_t kobject_port(mig::Kobj kind, uint64_t data);
// Ends the kernel object of this task that `name` stands for (a thread, a semaphore).
void kobject_destroy(uint32_t name);
// The kernel object behind a name (kNone if it is not one).
mig::Kobj kobject_of(uint32_t name, uint64_t* data = nullptr);

// mach_msg return codes.
enum : uint32_t {
  MACH_MSG_SUCCESS = 0,
  MACH_SEND_INVALID_DATA = 0x10000002,
  MACH_SEND_INVALID_DEST = 0x10000003,
  MACH_SEND_TIMED_OUT = 0x10000004,
  MACH_SEND_INVALID_RIGHT = 0x10000007,
  MACH_SEND_INVALID_HEADER = 0x10000010,
  MACH_RCV_INVALID_NAME = 0x10004002,
  MACH_RCV_TIMED_OUT = 0x10004003,
  MACH_RCV_TOO_LARGE = 0x10004004,
  MACH_RCV_INTERRUPTED = 0x10004005,
  MACH_RCV_PORT_DIED = 0x10004009,
};

// Port rights (mach_port_type_t bits).
enum : uint32_t {
  TYPE_SEND = 1u << 16,
  TYPE_RECEIVE = 1u << 17,
  TYPE_SEND_ONCE = 1u << 18,
  TYPE_PORT_SET = 1u << 19,
  TYPE_DEAD_NAME = 1u << 20,
};

// --- name space -------------------------------------------------------------------
bool port_of_futex(uint64_t addr, uint32_t* id, const char** what);
uint32_t port_allocate(uint32_t right);  // MACH_PORT_RIGHT_RECEIVE 1, PORT_SET 3, DEAD_NAME 4
uint32_t port_construct(uint64_t options_ptr, uint64_t context);
int port_destruct(uint32_t name, int32_t srdelta, uint64_t guard);
int port_deallocate(uint32_t name);
int port_mod_refs(uint32_t name, uint32_t right, int32_t delta);
int port_get_refs(int task, uint32_t name, uint32_t right, uint32_t* refs);
int port_insert_right(uint32_t name, uint32_t poly, uint32_t disposition);
int port_move_member(uint32_t member, uint32_t after);   // after = 0: remove from its set
int port_insert_member(uint32_t name, uint32_t pset);
int port_extract_member(uint32_t name, uint32_t pset);
int port_type(uint32_t name, uint32_t* type);
// What a name in this task's space stands for, for the log: the pid holding the receive right
// (-1 when this table has none), whether it is a port set, and how many messages are waiting.
bool describe_name(uint32_t name, int32_t* owner_pid, bool* is_set, uint32_t* queued);
// The same facts for a port by object id, which is all a thread parked on that port's arrival
// futex carries.
bool describe_port(uint32_t id, int32_t* owner_pid, uint32_t* queued);
// What a name in the calling task stands for, for XNU's ulock_resolve_owner: 0 a live thread's
// port, 1 a dead name, 2 a live port that is not a thread's, 3 no such name. A thread's port
// dies with the thread (kobject_destroy), so a lock word that names one says whether the thread
// that took the lock is still there.
int thread_port_state(uint32_t name, uint32_t* owner_tid = nullptr);
// A thread port is made by the thread that spawns the new thread, so the tid recorded at creation
// names the creator. When the new thread starts it claims its port here, and the tid the log
// reports is the thread the port belongs to, which is the one a lock word names.
void thread_port_own(uint32_t name);
// A port a stalled thread is waiting on: sends to it are counted and logged, and the count is
// reported periodically even when it stays zero.
void watch_port(uint32_t id);
void watch_report();
// lsd's syscall trace turns on at its first take, and reports whether it has.
void lsd_trace_start();
bool lsd_trace_on();
// The global IPC lock, for a frozen dump: its word holds the owner's thread id, so a thread
// parked on it is told from a thread parked on anything else, and the owner can be named.
uint64_t lock_addr();
uint32_t lock_owner();
// The same question without taking the lock, for the watchdog: racy by design, called only when
// the log has stopped and the lock may be what stopped it.
bool owner_nolock(uint32_t name, int32_t* owner_pid, uint32_t* queued);
// The same, for a port by object id: a thread parked on a port's arrival futex carries the id
// and not a name in its task.
bool owner_nolock_id(uint32_t id, int32_t* owner_pid, uint32_t* queued);
int port_request_notification(uint32_t name, int32_t msgid, uint32_t sync, uint32_t notify,
                              uint32_t disposition, uint32_t* previous);
int port_get_attributes(uint32_t name, int32_t flavor, uint64_t info, uint64_t count_ptr);
int port_set_attributes(uint32_t name, int32_t flavor, const int32_t* info, uint32_t count);
int port_get_context(uint32_t name, uint64_t* context);
int port_set_context(uint32_t name, uint64_t context);
bool port_is_receive(uint32_t name);

// --- messages ----------------------------------------------------------------------
// mach_msg2 in scalar form: the header comes in registers, the rest from `buf`.
struct MsgArgs {
  uint64_t options;  // mach_msg_option64_t
  uint32_t bits, send_size, remote, local, voucher, id;
  uint64_t buf;       // user message buffer (send data and receive area)
  uint32_t rcv_size;
  uint32_t rcv_name;
  uint64_t timeout_ms;
};
uint64_t mach_msg(trap::Ctx& c, const MsgArgs& m);

// Sends a message the kernel built (a MIG reply, a notification, a timer expiry) to
// `port_name` in the task's space with `disposition` (MOVE_SEND_ONCE, ...). `msg` is a
// complete message with header; port descriptors carry names in the task's space.
uint64_t kernel_send(uint32_t dest_name, uint32_t dest_disposition, const uint8_t* msg, uint32_t size,
                     uint64_t reply_notifier = 0);

// Create the initial notifier right in the kernel. kernel_send transfers it with
// the registration reply. The watcher holds a weak key.
uint64_t io_interest_create(uint32_t wake_port, uint64_t service_node);
void io_interest_cancel(uint64_t key);
bool io_interest_notify(uint64_t key, uint32_t msg_id, const void* body, uint32_t size);

// Receive readiness for kevent: does the port or port set have a message, and its size.
bool peek(uint32_t name, uint32_t* size, uint32_t* member_name = nullptr);
// Receives into buf (kevent's MACH_RCV_MSG); returns a mach_msg return code.
uint64_t receive_into(uint32_t name, uint64_t options, uint64_t buf, uint32_t size, uint32_t* out_size);

// kevent hooks: a knote is told when its port or set gets a message.
using ReadyHook = void (*)(uint64_t cookie);
void set_ready_hook(uint32_t name, ReadyHook hook, uint64_t cookie);
void clear_ready_hook(uint32_t name);

// --- mk_timer ----------------------------------------------------------------------
uint32_t mk_timer_create();
int mk_timer_destroy(uint32_t name);
int mk_timer_arm(uint32_t name, uint64_t deadline_abs);
int mk_timer_cancel(uint32_t name, uint64_t* result_time);

}  // namespace idroid::ipc
