// Wire protocol between the in-process interposer (rhshim) and the userspace binder broker (rhbroker).
#pragma once
#include <stdint.h>
#include <linux/android/binder.h>

enum {
    RH_HELLO = 1,      // main connection: register process; reply carries SCM_RIGHTS {eventfd, memfd}
    RH_ATTACH,         // per-thread connection
    RH_MMAP,           // receive-buffer mapping address in the guest
    RH_BWR,            // BINDER_WRITE_READ
    RH_SETCM,          // BINDER_SET_CONTEXT_MGR(_EXT)
    RH_THREAD_EXIT,    // BINDER_THREAD_EXIT
    RH_ACCESS,         // selinux_check_access(scon, tcon, class, perm) against the GUEST policy
    RH_PIDCON,         // getpidcon(pid) -> virtual context
    RH_BWR_NR,         // write-only BWR of deferred bookkeeping commands; broker sends no reply
};
struct rh_hdr { uint32_t type; uint32_t len; };
struct rh_hello { int32_t pid; int32_t vuid; char vctx[128]; };
struct rh_hello_reply { int32_t status; int32_t proc_id; uint64_t bufsize; };
struct rh_attach { int32_t proc_id; int32_t tid; };
struct rh_mmap { uint64_t base; uint64_t size; };
struct rh_status { int32_t status; };
struct rh_bwr { struct binder_write_read bwr; };   // followed by write bytes + inline txn payloads
struct rh_bwr_reply { int32_t status; uint32_t pad; uint64_t write_consumed; uint64_t read_consumed; }; // + read bytes
struct rh_setcm { int32_t ext; uint32_t pad; struct flat_binder_object obj; };
#define RH_BUFSIZE (1024 * 1024)

// ---------------------------------------------------------------------------------------------------------------
// P1 control plane (rhshim_binder <-> rhbroker_fast, rhbroker_ctl). The R0 definitions above stay unchanged so the
// R0 shim/broker keep working. The P1 data plane (transactions) does not use sockets at all: see rhbroker_core.h.
// One rhbroker_fast per binder domain listens on the abstract name "<RH_BINDER>-binder|hwbinder|vndbinder".
enum {
    RHB_HELLO = 101,  // main connection: proc registration. Reply rhb_hello_reply + SCM_RIGHTS {arena memfd, eventfd}
    RHB_GETEFD,       // eventfd of another proc. Reply rh_status + SCM_RIGHTS {efd}
    RHB_FDS,          // fds of a transaction: shim->broker rhb_fds + SCM; broker->receiver main conn the same
    RHB_REGISTER,     // launcher (rhbroker_ctl): bind identity to a PID; descendants inherit through the PPid chain
    RHB_WHOAMI,       // identity of the calling PID: reply rhb_ident
    RHB_ACCESS,       // four NUL-terminated policy fields, optional service name for audit: reply rh_status
    RHB_PIDCON,       // getpidcon(pid): reply rhb_ident
    RHB_HOSTALIAS,    // publish an allowlisted host service: rhb_hostalias, reply rh_status (hs index or -errno)
};
struct rhb_ident { int32_t status; int32_t vuid; char ctx[96]; };
struct rhb_hello_reply { int32_t status; int32_t slot; int32_t gen; int32_t vuid; char ctx[96]; };
struct rhb_getefd { int32_t slot; int32_t gen; };
struct rhb_fds { uint32_t token; int32_t to_slot; int32_t n; };
struct rhb_register { int32_t pid; int32_t vuid; char ctx[96]; };
struct rhb_hostalias { char name[128]; };
