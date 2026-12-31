#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct tawcroot_slot_cfg {
	const char *rootfs;
	const char *const *bind_src;
	const char *const *bind_dst;
	const unsigned char *bind_ro;
	size_t n_binds;
	const char *store_path;
	const char *guest_exe;
	int argc;
	const char *const *argv;
	const char *const *envp;
	const int *guest_keep_fds;
	size_t n_guest_keep_fds;
	int stdin_fd;
	int stdout_fd;
	int stderr_fd;
	int guard_fd;
	uint32_t uid;
	uint32_t gid;
	const uint32_t *groups;
	size_t n_groups;
	int init_session;
	int all_caps;
	int cgroup;
	int owners;
	int exit_notify_fd;
	const uint64_t *host_auxv;	/* pairs of type and value, ended by type 0 */
};

#ifdef __cplusplus
}
#endif

#ifdef TAWCROOT_SLOT_INPROC

#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("default"), noreturn))
#endif
void tawcroot_slot_enter(const struct tawcroot_slot_cfg *cfg);

int tawcroot_slot_fd_is_host_protected(int fd);
void tawcroot_slot_fd_collect_protected(int *out, size_t cap, size_t *n_out);
long tawcroot_slot_handle_sigaction(int sig, const void *act, void *oldact,
				    size_t sigsetsize);
long tawcroot_slot_handle_exit_group(long code);
long tawcroot_slot_handle_exec(const char *path, int argc,
			       const char *const *argv,
			       const char *const *envp);
int tawcroot_slot_is_guest_thread(void);
void tawcroot_slot_close_all_host_protected_in_fork_child(void);
void tawcroot_slot_reset_signals_for_exec_child(void);

extern int tawcroot_slot_active;
/* Set with tawcroot_slot_active and never cleared: this process descends from
 * a Zygote slot and runs under the slot's seccomp filter, whose allowed stub
 * address only the in-process loader keeps valid. */
extern int tawcroot_slot_lineage;
extern long tawcroot_slot_pid;

#endif
