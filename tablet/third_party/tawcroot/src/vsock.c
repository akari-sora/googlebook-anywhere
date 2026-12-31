/* AF_VSOCK emulation over abstract AF_UNIX sockets.
 *
 * An Android app gets no vsock: untrusted_app may not create AF_VSOCK
 * sockets and the device has no hypervisor transport. Rehost runs the
 * original Terminal app (which opens AF_VSOCK itself to reach ttyd in the
 * Debian "VM"), the original virtmgr (whose VirtualMachineService listens
 * on vsock) and the Debian userspace as separate tawcroot instances under
 * one app uid. Giving each instance a CID and carrying vsock as abstract
 * AF_UNIX stream sockets keyed by (cid, port) lets both sides keep their
 * vsock code unchanged.
 *
 * Enabling: the instance store (<rootfs>/../tawcroot) holds `vsock_cid`
 * with the decimal local CID ("2" for the Android side, the CID virtmgr
 * allocated for a Debian instance). No file, no emulation: every vsock
 * syscall goes to the kernel as before.
 *
 * Names, all abstract and owned by the real app uid:
 *   listener  "rhvs.<uid>.l.<cid>.<port>"   bind() of a sockaddr_vm
 *   client    "rhvs.<uid>.c.<cid>.<port>"   autobound before connect()
 * so the kernel's own name bookkeeping answers getsockname, getpeername
 * and accept with no fd table: a returned name in this shape is turned
 * back into a sockaddr_vm (tawcroot_vsock_rewrite_name). The client name
 * carries the connecting instance's CID, which is how a server learns
 * the peer CID (libbinder's vsock server filters on it).
 *
 * connect() maps VMADDR_CID_LOCAL to the local CID; a missing listener
 * answers ECONNRESET like a vsock peer with no listener. Datagram vsock
 * and SO_DOMAIN are not emulated.
 */

#include <stddef.h>
#include <stdint.h>
#include <fcntl.h>

#include "errno_neg.h"
#include "linkstore.h"
#include "path_scratch.h"
#include "raw_sys.h"
#include "sysnr.h"
#include "tawc_string.h"
#include "usercopy.h"
#include "vsock.h"

#define AF_UNIX_FAMILY   1
#define AF_VSOCK_FAMILY  40
#define VMADDR_CID_ANY   0xFFFFFFFFu
#define VMADDR_PORT_ANY  0xFFFFFFFFu
#define VMADDR_CID_LOCAL 1u
#define IOCTL_VM_SOCKETS_GET_LOCAL_CID 0x7b9u
#define TAWC_ECONNRESET_ (-104)

struct vs_sockaddr_vm {
	uint16_t svm_family;
	uint16_t svm_reserved1;
	uint32_t svm_port;
	uint32_t svm_cid;
	uint8_t  svm_flags;
	uint8_t  svm_zero[3];
};
_Static_assert(sizeof(struct vs_sockaddr_vm) == 16, "sockaddr_vm is 16 bytes");

struct vs_sockaddr_un {
	uint16_t sun_family;
	char     sun_path[108];
};

/* 0 = not read yet, 1 = on, -1 = off. Racing readers compute the same
 * answer; a fork inherits it and an execve starts over. */
static int      g_state;
static uint32_t g_cid;
static uint32_t g_uid;

static int parse_dec(const char *s, long n, uint32_t *out)
{
	uint64_t v = 0;
	long i = 0;
	if (n <= 0) return 0;
	for (; i < n && s[i] >= '0' && s[i] <= '9'; i++) {
		v = v * 10 + (uint64_t)(s[i] - '0');
		if (v > 0xFFFFFFFFull) return 0;
	}
	if (i == 0) return 0;
	*out = (uint32_t)v;
	return (int)i;
}

static int vsock_on(void)
{
	int st = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
	if (st) return st > 0;
	st = -1;
	if (tawcroot_store_host_path_len > 0 &&
	    tawcroot_store_host_path_len + sizeof "/vsock_cid" < 4096) {
		TAWCROOT_PATH_SCRATCH_AUTO(scratch);
		if (!scratch) return 0;  /* retried on the next call */
		char *p = scratch->buf[0];
		if (tawcroot_store_host_path_len + sizeof "/vsock_cid" > TAWCROOT_PATH_SCRATCH_SIZE)
			return 0;
		memcpy(p, tawcroot_store_host_path, tawcroot_store_host_path_len);
		memcpy(p + tawcroot_store_host_path_len, "/vsock_cid",
		       sizeof "/vsock_cid");
		long fd = TAWC_RAW(TAWC_SYS_openat, AT_FDCWD, (long)p,
				   O_RDONLY | O_CLOEXEC, 0, 0, 0);
		/* Only "no such file" settles it; EMFILE and the like retry later. */
		if (fd < 0 && fd != TAWC_ENOENT && fd != TAWC_ENOTDIR) return 0;
		if (fd >= 0) {
			char buf[16];
			long n = TAWC_RAW(TAWC_SYS_read, fd, (long)buf,
					  (long)sizeof buf, 0, 0, 0);
			tawc_close((int)fd);
			uint32_t cid;
			if (n > 0 && parse_dec(buf, n, &cid) && cid > VMADDR_CID_LOCAL &&
			    cid != VMADDR_CID_ANY) {
				g_cid = cid;
				g_uid = (uint32_t)tawc_getuid();
				st = 1;
			}
		}
	}
	__atomic_store_n(&g_state, st, __ATOMIC_RELEASE);
	return st > 0;
}

uint32_t tawcroot_vsock_local_cid(void)
{
	return vsock_on() ? g_cid : 0;
}

static size_t put_dec(char *dst, uint64_t v)
{
	char tmp[21];
	size_t n = 0, i = 0;
	do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v);
	while (n) dst[i++] = tmp[--n];
	return i;
}

/* "\0rhvs.<uid>.<kind>.<cid>.<port>"; returns the addrlen. */
static long vs_name(struct vs_sockaddr_un *un, char kind, uint32_t cid,
		    uint32_t port)
{
	memset(un, 0, sizeof *un);
	un->sun_family = AF_UNIX_FAMILY;
	char *p = un->sun_path;
	size_t i = 1;
	memcpy(p + i, "rhvs.", 5);
	i += 5;
	i += put_dec(p + i, (uint64_t)(uint32_t)tawc_getuid());
	p[i++] = '.';
	p[i++] = kind;
	p[i++] = '.';
	i += put_dec(p + i, cid);
	p[i++] = '.';
	i += put_dec(p + i, port);
	return (long)(sizeof(uint16_t) + i);
}

/* Parse a kernel-returned name; 1 when it is ours. */
static int vs_parse(const struct vs_sockaddr_un *un, long len, char *kind,
		    uint32_t *cid, uint32_t *port)
{
	long n = len - (long)sizeof(uint16_t);
	const char *p = un->sun_path;
	if (un->sun_family != AF_UNIX_FAMILY || n < 12 || n > 108 || p[0] != '\0')
		return 0;
	long i = 1;
	if (memcmp(p + i, "rhvs.", 5) != 0) return 0;
	i += 5;
	uint32_t uid;
	int k = parse_dec(p + i, n - i, &uid);
	if (!k || uid != (uint32_t)tawc_getuid()) return 0;
	i += k;
	if (i + 3 > n || p[i] != '.' || (p[i + 1] != 'l' && p[i + 1] != 'c') ||
	    p[i + 2] != '.')
		return 0;
	*kind = p[i + 1];
	i += 3;
	k = parse_dec(p + i, n - i, cid);
	if (!k) return 0;
	i += k;
	if (i >= n || p[i] != '.') return 0;
	i++;
	k = parse_dec(p + i, n - i, port);
	if (!k || i + k != n) return 0;
	return 1;
}

static long read_vm_addr(const tawcroot_syscall_args *args,
			 struct vs_sockaddr_vm *vm)
{
	const void *addr = (const void *)(uintptr_t)args->b;
	long len = (long)args->c;
	uint16_t fam;
	if (!addr || len < (long)sizeof fam) return 0;
	if (tawc_copy_from_guest(&fam, sizeof fam, addr) < 0) return 0;
	if (fam != AF_VSOCK_FAMILY) return 0;
	if (len < (long)sizeof *vm) return TAWC_EINVAL;
	if (tawc_copy_from_guest(vm, sizeof *vm, addr) < 0) return TAWC_EFAULT;
	return 1;
}

long tawcroot_vsock_socket(long domain, long type, long proto)
{
	if ((int)domain != AF_VSOCK_FAMILY || !vsock_on()) return TAWC_ENOSYS;
	/* Stream and seqpacket only, as over virtio; protocol 0 or PF_VSOCK. */
	int base = (int)type & 0xf;
	if (base != 1 /* SOCK_STREAM */ && base != 5 /* SOCK_SEQPACKET */)
		return TAWC_ENODEV;
	if (proto != 0 && proto != AF_VSOCK_FAMILY) return TAWC_EPROTONOSUPPORT;
	return TAWC_RAW(TAWC_SYS_socket, AF_UNIX_FAMILY, type, 0, 0, 0, 0);
}

static uint32_t g_seq;

/* Bind `fd` to a fresh name of `kind` under the local CID. */
static long bind_ephemeral(int fd, char kind, uint32_t *port_out)
{
	uint32_t pid = (uint32_t)TAWC_RAW(TAWC_SYS_getpid, 0, 0, 0, 0, 0, 0);
	for (int attempt = 0; attempt < 64; attempt++) {
		uint32_t seq = __atomic_fetch_add(&g_seq, 1, __ATOMIC_RELAXED);
		uint32_t port = 0x40000000u | ((pid & 0xFFFFFu) << 10) | (seq & 0x3FFu);
		struct vs_sockaddr_un un;
		long ul = vs_name(&un, kind, g_cid, port);
		long r = TAWC_RAW(TAWC_SYS_bind, fd, (long)&un, ul, 0, 0, 0);
		if (r == 0) {
			if (port_out) *port_out = port;
			return 0;
		}
		if (r != TAWC_EADDRINUSE) return r;
	}
	return TAWC_EADDRINUSE;
}

long tawcroot_vsock_bind(const tawcroot_syscall_args *args)
{
	if (!vsock_on()) return TAWC_ENOSYS;
	struct vs_sockaddr_vm vm;
	long t = read_vm_addr(args, &vm);
	if (t <= 0) return t == 0 ? TAWC_ENOSYS : t;
	if (vm.svm_cid != VMADDR_CID_ANY && vm.svm_cid != g_cid &&
	    vm.svm_cid != VMADDR_CID_LOCAL)
		return TAWC_EADDRNOTAVAIL;
	if (vm.svm_port == VMADDR_PORT_ANY)
		return bind_ephemeral((int)args->a, 'l', 0);
	struct vs_sockaddr_un un;
	long ul = vs_name(&un, 'l', g_cid, vm.svm_port);
	return TAWC_RAW(TAWC_SYS_bind, args->a, (long)&un, ul, 0, 0, 0);
}

long tawcroot_vsock_connect(const tawcroot_syscall_args *args)
{
	if (!vsock_on()) return TAWC_ENOSYS;
	struct vs_sockaddr_vm vm;
	long t = read_vm_addr(args, &vm);
	if (t <= 0) return t == 0 ? TAWC_ENOSYS : t;
	if (vm.svm_cid == VMADDR_CID_ANY) return TAWC_EINVAL;
	uint32_t cid = vm.svm_cid == VMADDR_CID_LOCAL ? g_cid : vm.svm_cid;

	/* Unnamed yet: take a client name carrying our CID. */
	struct vs_sockaddr_un cur;
	uint32_t cl = sizeof cur;
	memset(&cur, 0, sizeof cur);
	long g = TAWC_RAW(TAWC_SYS_getsockname, args->a, (long)&cur, (long)&cl,
			  0, 0, 0);
	if (g < 0) return g;
	if (cl <= sizeof(uint16_t)) {
		long b = bind_ephemeral((int)args->a, 'c', 0);
		if (b < 0) return b;
	}

	struct vs_sockaddr_un un;
	long ul = vs_name(&un, 'l', cid, vm.svm_port);
	long r = TAWC_RAW(TAWC_SYS_connect, args->a, (long)&un, ul, 0, 0, 0);
	if (r == TAWC_ECONNREFUSED || r == TAWC_ENOENT) return TAWC_ECONNRESET_;
	return r;
}

int tawcroot_vsock_rewrite_name(void *buf, long *lenp)
{
	if (!vsock_on()) return 0;
	char kind;
	uint32_t cid, port;
	if (!vs_parse((const struct vs_sockaddr_un *)buf, *lenp, &kind, &cid, &port))
		return 0;
	struct vs_sockaddr_vm vm;
	memset(&vm, 0, sizeof vm);
	vm.svm_family = AF_VSOCK_FAMILY;
	vm.svm_port = port;
	vm.svm_cid = cid;
	memcpy(buf, &vm, sizeof vm);
	*lenp = (long)sizeof vm;
	return 1;
}

/* The names are abstract, so any app on the device can connect to a port of
 * ours (a shell in the Terminal's case). An accept in an instance with a CID
 * costs one getsockopt; TCP peers read as uid -1. Other AF_UNIX listeners
 * take foreign peers as before (adb forward to Chrome's devtools socket). */
int tawcroot_vsock_peer_ok(int fd)
{
	if (!vsock_on()) return 1;
	struct { int32_t pid; uint32_t uid, gid; } cred = { 0, 0, 0 };
	uint32_t len = sizeof cred;
	long r = TAWC_RAW(TAWC_SYS_getsockopt, fd, 1 /*SOL_SOCKET*/, 17 /*SO_PEERCRED*/,
			  (long)&cred, (long)&len, 0);
	if (r == 0 && (cred.uid == g_uid || cred.uid == 0xFFFFFFFFu)) return 1;
	/* An accepted socket carries its listener's name. */
	struct vs_sockaddr_un un;
	uint32_t ul = sizeof un, cid, port;
	char kind;
	memset(&un, 0, sizeof un);
	if (TAWC_RAW(TAWC_SYS_getsockname, fd, (long)&un, (long)&ul, 0, 0, 0) < 0) return 0;
	return !vs_parse(&un, (long)ul, &kind, &cid, &port);
}

long tawcroot_vsock_ioctl(int fd, unsigned int cmd, long arg)
{
	if (cmd != IOCTL_VM_SOCKETS_GET_LOCAL_CID || !vsock_on()) return TAWC_ENOSYS;
	long ok = TAWC_RAW(TAWC_SYS_fcntl, fd, 1 /* F_GETFD */, 0, 0, 0, 0);
	if (ok < 0) return ok;
	if (!arg) return TAWC_EFAULT;
	uint32_t cid = g_cid;
	return tawc_copy_to_guest((void *)(uintptr_t)arg, &cid, sizeof cid) < 0
		? TAWC_EFAULT : 0;
}
