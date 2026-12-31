#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Run one userspace binder control-plane domain (blocking poll loop).
 * If ready_fd >= 0, writes "OK\n" and closes ready_fd once listening.
 * Returns non-zero on startup/bind error. */
int rhbroker_run_domain(const char *abs_name, const char *policy_path,
                        const char *host_allow_path, int ready_fd);

#ifdef __cplusplus
}
#endif
