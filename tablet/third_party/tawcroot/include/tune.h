/* Runtime performance switches (perf-syscall A/B experiments).
 *
 * Read once per tawcroot entry (top-level, --exec-child, slot) from
 * `<store>-tune`, a host file next to the link store that the guest
 * cannot reach. Every switch defaults OFF, so a missing or empty file
 * keeps the old behaviour, except vfork_stack: it fixes a crash, so it
 * defaults ON and `vfork_stack=0` restores the old behaviour. Tokens are separated by whitespace and may
 * carry the `tawc.` prefix and a `=0`/`=1` value (so the same lines can
 * live in the round's tune.prop):
 *
 *   slot_gate   slot runtime, slots that are not init sessions: read,
 *               write, recv*, lseek and epoll_ctl trap only for fds at or
 *               above the reserved floor (stub sockets, cgroup, id-map and
 *               mountinfo files); getpid, getppid, fstatfs, uname and
 *               set{host,domain}name are not trapped; kill & co only for
 *               SIGKILL (slotmgr unbind notice)
 *   ioctl_gate  ioctl traps only for fds at or above the floor, or a
 *               command tawcroot translates (termios2, TIOCGPTPEER,
 *               SIOC* interface queries, evdev)
 *   madv_gate   madvise traps only MADV_DONTNEED(_LOCKED)/FREE/WIPEONFORK/KEEPONFORK
 *   prctl_gate  prctl traps only for options tawcroot handles
 *   sendto_gate sendto traps only for fds at or above the floor or with a
 *               destination address (connected sends: BitTube vsync,
 *               InputChannel)
 *   madv_fast   file-backed MADV_DONTNEED guard: a MADV_FREE probe proves
 *               a range private-anonymous in one syscall; a failed probe
 *               keeps the range (the scan would have); the /proc/self/maps
 *               scan remains for calls from the guest linker (its padding
 *               release is what the guard is there for), unaligned ranges
 *               and kernels < 4.5
 *   fastpath    slot runtime: rewrite hot `svc` sites (as the static
 *               runtime already does)
 *   fp_min=N    trap count before a site is rewritten (default 64)
 *   vfork_stack static runtime, aarch64 (default ON): a CLONE_VM|CLONE_VFORK
 *               clone (musl and glibc posix_spawn, vfork()) traps; the
 *               child gets a lent sigaltstack for its SIGSYS frames
 *               (without it they land on the child's stack, and musl's
 *               posix_spawn gives it 5120 bytes, less than one trap
 *               needs), and the parent unmaps the exec handler's argv/envp
 *               views once the child has exec'd (2 VMAs leaked per spawn)
 *   fwmark_v2   the host netd takes only the 44-byte fwmarkd commands
 *               (fwmark_guest.h): translate the guest's. Set by the launch
 *               script when --probe-fwmark finds such a host (API 37+ only)
 *   apps_ro     Android guest: the programs of installed apps (/data/app) are
 *               changed only by those who change them on a phone; an app
 *               cannot, and calls that would take it around that answer as
 *               on a phone (owners.h). Needs --owners for programs that
 *               hold a second name in the link store
 *   owners_gone the owner recorded for a file goes with the file also where the
 *               runtime removes it itself: control groups, and the object behind
 *               the last name of an emulated hard link (owners.h); and where the start
 *               script deleted it before the runtime ran (owners_table.h)
 *   link_copy   Android guest: a hard link to a file of the system image is
 *               answered with a copy, as a phone does it (its image is
 *               another file system). Without it the link store moves the
 *               original file away
 *   user_dirs   Android guest: only root makes a folder of a user (/data/system_ce/N
 *               and its like). Android's system server saves once more for a user
 *               that has just been removed, and the folder was back (owners.h)
 *   fd_delete   a file or folder that is deleted by one plain name in an open folder goes
 *               from the folder that is open, as on Linux, also when somebody renames that
 *               folder at this moment. Without it the runtime looks where the folder is and
 *               deletes by that path
 *
 * `stats` is consumed by the launch scripts (which runtime to load). */

#pragma once

#include <stdint.h>

#define TAWC_TUNE_SLOT_GATE   (1u << 0)
#define TAWC_TUNE_IOCTL_GATE  (1u << 1)
#define TAWC_TUNE_MADV_GATE   (1u << 2)
#define TAWC_TUNE_MADV_FAST   (1u << 3)
#define TAWC_TUNE_FASTPATH    (1u << 4)
#define TAWC_TUNE_PRCTL_GATE  (1u << 5)
#define TAWC_TUNE_SENDTO_GATE (1u << 6)
#define TAWC_TUNE_VFORK_STACK (1u << 7)
#define TAWC_TUNE_FWMARK_V2   (1u << 8)
#define TAWC_TUNE_SIGMASK     (1u << 10)
#define TAWC_TUNE_APPS_RO     (1u << 11)
#define TAWC_TUNE_OWNERS_GONE (1u << 19)   /* 12 to 18 are taken elsewhere */
#define TAWC_TUNE_LINK_COPY   (1u << 20)
#define TAWC_TUNE_USER_DIRS   (1u << 21)
#define TAWC_TUNE_FD_DELETE   (1u << 22)

#define TAWC_TUNE_DEFAULT     TAWC_TUNE_VFORK_STACK

extern uint32_t tawcroot_tune;
extern uint32_t tawcroot_tune_fp_min;

/* Reads `<store_host_path>-tune`. NULL or a missing file: the defaults. */
void tawcroot_tune_load(const char *store_host_path);
