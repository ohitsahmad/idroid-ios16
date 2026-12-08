// The GPU: an accelerator service Metal finds (IOAcceleratorES) and the user clients of
// reims-vgpu's guest Metal bundle on it (/System/Library/Extensions/reims-graphics.bundle,
// class RgfxMetalDevice), with ikernel in the place of that project's guest kext.
//
// Apple's IOGPU base's two calls are answered here. The bundle's own client is one of two:
//  - with a host (--gpu SOCKET), the process's client at the GPU's host process, which holds
//    reims-vgpu's device and does the kext's part (kernel/gpu_link.h): its calls go there as
//    they are, and the blocks of the device's region it is given are mapped here, in its window;
//  - with none (--gpu-record FILE), the open of a device recorded on a host (the registers a
//    driver's start reads and the device info, as the host library gave them there): the
//    features, device info, context and completion wait, and nothing the device would carry out.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace idroid::gpu {

// The class of the accelerator's registry entry Metal matches.
inline constexpr char kServiceClass[] = "IOAcceleratorES";
// The connect type of the bundle's own client on it ('RGFX'): the one whose calls are many.
inline constexpr uint32_t kBundleClient = 0x52474658;

// --gpu-record FILE (a host path): the device the accelerator answers for. False, with
// the reason logged, where the file is not a record this kernel reads.
bool use_record(const char* host_path);
// --gpu SOCKET: the GPU's host process, at a unix socket's path ("@name": the abstract
// namespace). False, with the reason logged, where no host answers there with a device.
bool use_host(const char* socket_path);
// Whether there is a device: the registry has the accelerator only then.
bool present();
// --gpu-not NAME: a program (its file's name) that finds no accelerator, so Metal gives it no
// device, as in a boot without a GPU. For one whose use of it the host's driver cannot take.
void keep_from(const char* program);
// Whether this process's program is one of those.
bool kept_from_here();

// IOServiceOpen on the accelerator with this connect type. Returns an IOReturn.
int32_t open(uint32_t type);
// IOServiceClose of such a connection.
void close(uint32_t type);
// Forgets this process's context (exec: the address space is gone).
void reset();
// In a fork's child: the parent's client and context are not its own.
void reset_after_fork();

// A user-client method on a connection of `type`. struct_out_max is the size the caller
// gave for its struct output. Returns an IOReturn; out keeps the count asked for,
// struct_out is resized to the bytes produced.
int32_t method(uint32_t type, uint32_t selector, const std::vector<uint64_t>& in,
               const std::string& struct_in, uint64_t struct_out_max, std::vector<uint64_t>& out,
               std::vector<uint8_t>& struct_out);

// ---- shared events across processes (with a host) ------------------------------------------------
//
// reims-vgpu's kext hands a process's shared event to another through a port: a connection of
// type 'RGSE' on the accelerator, which the process that opened it makes name its event
// (selector 10) and of which any process that holds it makes an event of its own (selector
// 11). Here the port is a kernel object every process reads the same, its datum
// kEventPortTag | the name the host gave it (kernel/gpu_link.h).
inline constexpr uint32_t kEventClient = 0x52475345;
inline constexpr uint64_t kEventPortTag = 1ull << 63;

// A new port's name, 0 where the device makes none.
uint64_t event_port_open();
// A call on the port `name`. Returns an IOReturn; out keeps the count asked for.
int32_t event_method(uint64_t name, uint32_t selector, const std::vector<uint64_t>& in,
                     std::vector<uint64_t>& out);
// The port's last send right is gone. Called with the IPC tables locked: the host hears of
// it at this or another process's next call.
void event_port_gone(uint64_t name);

// The display's part in a swap (kernel/iokit.cpp), on the thread that shows swaps. Waits
// until the event of port `name` is at least `value`: false where it is not after
// `timeout_ms`.
bool event_wait(uint64_t name, uint64_t value, uint32_t timeout_ms);
// Sets the event of port `name` to `value`.
void event_signal(uint64_t name, uint64_t value);

}  // namespace idroid::gpu
