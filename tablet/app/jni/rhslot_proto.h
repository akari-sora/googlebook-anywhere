#pragma once
#include <stdint.h>

#define R12_SLOT_MAGIC 0x5231324cu  /* "R12L" */
#define R12_MAX_GROUPS 16
#define R12_MAX_FDS    32

enum {
    R12_OP_PING = 1,
    R12_OP_START_BROKER = 2,  /* args: bf_prefix\0 policy_path\0 allow_path\0 */
    R12_OP_START_LMKD = 3,    /* scm[0] = lmkd listen socket */
    R12_OP_LAUNCH = 4,        /* payload strings + scm[0..2]=stdio + scm[3..]=extra_fds */
    R12_OP_START_ZYGOTE = 5,  /* payload: bf_prefix\0 rootfs\0 shm_shim\0 sh_export_csv\0 ; scm[0] = zygote listen_fd */
    R12_OP_EXIT_SLOT = 6,     /* terminate slot process cleanly on eviction */
};

enum {
    R12_F_INIT_SESSION = 1u << 0,
    R12_F_ALL_CAPS     = 1u << 1,
    R12_F_CGROUP       = 1u << 2,
    R12_F_OWNERS       = 1u << 3,
};

struct r12_slot_req {
    uint32_t magic;
    uint32_t op;
    uint32_t flags;
    uint32_t uid;
    uint32_t gid;
    uint32_t ngroups;
    uint32_t groups[R12_MAX_GROUPS];
    uint32_t argc;
    uint32_t envc;
    uint32_t n_binds;
    uint32_t n_extra_fds;
    uint32_t payload_bytes;
};

/* Payload layout for R12_OP_LAUNCH:
 *   rootfs\0
 *   store_path\0       (empty -> <rootfs>/../tawcroot)
 *   guest_exe\0
 *   binder_prefix\0    (empty -> skip RHB_REGISTER)
 *   vctx\0
 *   argv[0]\0 .. argv[argc-1]\0
 *   envp[0]\0 .. envp[envc-1]\0
 *   for each bind: src\0 dst\0 ro_byte(1)
 *   extra_env_name[0]\0 .. extra_env_name[n_extra_fds-1]\0
 *
 * Payload layout for R12_OP_START_BROKER:
 *   bf_prefix\0 policy_path\0 allow_path\0
 */

struct r12_slot_rep {
    int32_t status;      /* 0 on success, negative errno on failure */
    int32_t pid;         /* host service PID */
    uint32_t msg_bytes;  /* followed by msg_bytes (e.g., guard output) */
};
