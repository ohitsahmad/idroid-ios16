// Guest paths: the guest's "/" is the rootfs directory on the host. Symbolic links are
// resolved here, component by component, so that absolute link targets stay inside the
// root (the firmware has many: /var -> private/var, /System/Cryptexes/OS -> ...).
#pragma once
#include <cstddef>

namespace idroid::path {

inline constexpr size_t kMax = 4096;

void set_root(const char* host_root);
const char* root();
// The guest's working directory (a resolved guest path).
const char* cwd();
// Changes the working directory; returns 0 or a Darwin errno.
int chdir(const char* guest);

// Resolves a guest path (relative to cwd or dirfd_guest_path if not null) to a host path.
// follow_last: resolve a symbolic link in the last component. Returns 0 or a Darwin
// errno (ELOOP, ENAMETOOLONG). A missing component is not an error here: the host call
// on the result reports it.
int resolve(const char* guest, bool follow_last, char* host_out, char* guest_out = nullptr,
            const char* base_guest = nullptr);

}  // namespace idroid::path
