/*
 * Zero-copy probe (phase 2 design input), included by rhdisplay.c. Once per process, after the first main
 * Surface arrives, on its own thread; logs "zc-probe:" lines and changes nothing the copy path uses.
 *
 * It answers, on the device where it runs, the questions that pick the zero-copy design:
 *  - kernel release (dma-buf sync_file ioctls exist from Linux 6.0 unless backported);
 *  - can this process allocate AHardwareBuffers for GPU rendering + composition, and what does a buffer's
 *    handle carry over an AF_UNIX socket (AHardwareBuffer_sendHandleToUnixSocket): fds, their dma-buf
 *    exporter and size, ints;
 *  - can the first fd be mapped by another process, does DMA_BUF_IOCTL_EXPORT_SYNC_FILE work on it;
 *  - does KGSL import it (IOCTL_KGSL_GPUOBJ_IMPORT, type dma-buf: what Turnip does for an imported fd);
 *  - does ASurfaceControl_createFromWindow work on the Surface the app handed over.
 * In the AVD harness build (RHD_HARNESS) it also shows one buffer for 4 s through a child SurfaceControl,
 * written through the mapping of the received fd, as a foreign process would write it.
 * Guest build: off unless the guest property ro.rh.term_zc_probe=1 (a round's tune.prop), so probe A's first
 * frames run without it. The harness build always runs it.
 */
#include <sys/system_properties.h>
#include <sys/ioctl.h>
#include <sys/utsname.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <android/surface_control.h>

struct zc_kgsl_import { uint64_t priv, priv_len, flags; uint32_t type, id; };
struct zc_kgsl_import_dmabuf { int fd; };
struct zc_kgsl_info { uint64_t gpuaddr, flags, size, va_len, va_addr; uint32_t id; };
struct zc_kgsl_free { uint64_t flags, priv; uint32_t id, type, len; };
#define ZC_KGSL_IMPORT _IOWR(0x09, 0x48, struct zc_kgsl_import)
#define ZC_KGSL_INFO _IOWR(0x09, 0x47, struct zc_kgsl_info)
#define ZC_KGSL_FREE _IOW(0x09, 0x46, struct zc_kgsl_free)

static void zc_fdinfo(int fd, char *out, size_t n)
{
	char p[64], line[160];
	out[0] = 0;
	snprintf(p, sizeof p, "/proc/self/fdinfo/%d", fd);
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		if (strncmp(line, "exp_name:", 9) && strncmp(line, "size:", 5) && strncmp(line, "name:", 5)) continue;
		line[strcspn(line, "\n")] = 0;
		size_t l = strlen(out);
		snprintf(out + l, n - l, "%s%s", l ? ", " : "", line);
	}
	fclose(f);
}

/* Receive one handle sent by AHardwareBuffer_sendHandleToUnixSocket: bytes and fds, as a peer would. */
static int zc_recv_handle(int s, int *fds, int maxfds, int32_t *ints, int maxints, int *nints)
{
	char data[4096], cbuf[CMSG_SPACE(sizeof(int) * 16)];
	struct iovec iov = {data, sizeof data};
	struct msghdr m = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = cbuf, .msg_controllen = sizeof cbuf};
	ssize_t r = recvmsg(s, &m, MSG_CMSG_CLOEXEC);
	if (r < 0) return -errno;
	int nfd = 0;
	for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
		if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
		int k = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
		for (int i = 0; i < k; i++) {
			int fd;
			memcpy(&fd, CMSG_DATA(c) + i * sizeof(int), sizeof fd);
			if (nfd < maxfds) fds[nfd++] = fd; else close(fd);
		}
	}
	*nints = (int)(r / 4) < maxints ? (int)(r / 4) : maxints;
	memcpy(ints, data, (size_t)*nints * 4);
	logf_("zc-probe:   handle message %zd bytes, %d fds%s", r, nfd, (m.msg_flags & MSG_CTRUNC) ? " (truncated)" : "");
	return nfd;
}

static void zc_try_fd(int fd, uint64_t want)
{
	char info[256];
	zc_fdinfo(fd, info, sizeof info);
	off_t sz = lseek(fd, 0, SEEK_END);
	char link[128] = "";
	char p[64];
	snprintf(p, sizeof p, "/proc/self/fd/%d", fd);
	ssize_t l = readlink(p, link, sizeof link - 1);
	if (l > 0) link[l] = 0;
	logf_("zc-probe:   fd %d -> %s, size %lld, %s", fd, link, (long long)sz, info[0] ? info : "no dma-buf fdinfo");
	if (sz <= 0) sz = (off_t)want;
	void *m = mmap(NULL, (size_t)sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	logf_("zc-probe:   mmap rw %lld bytes: %s", (long long)sz, m == MAP_FAILED ? strerror(errno) : "ok");
	if (m != MAP_FAILED) munmap(m, (size_t)sz);
	struct dma_buf_export_sync_file ex = {.flags = DMA_BUF_SYNC_READ, .fd = -1};
	int r = ioctl(fd, DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &ex);
	logf_("zc-probe:   DMA_BUF_IOCTL_EXPORT_SYNC_FILE: %s", r ? strerror(errno) : "ok (kernel has dma-buf sync_file)");
	if (!r && ex.fd >= 0) close(ex.fd);
	int k = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC);
	if (k < 0) {
		logf_("zc-probe:   /dev/kgsl-3d0: %s", strerror(errno));
		return;
	}
	struct zc_kgsl_import_dmabuf d = {fd};
	struct zc_kgsl_import im = {.priv = (uintptr_t)&d, .priv_len = sizeof d, .type = 3 /* DMABUF */};
	if (ioctl(k, ZC_KGSL_IMPORT, &im)) {
		logf_("zc-probe:   KGSL import of the dma-buf: %s", strerror(errno));
	} else {
		struct zc_kgsl_info gi = {.id = im.id};
		int ir = ioctl(k, ZC_KGSL_INFO, &gi);
		logf_("zc-probe:   KGSL import ok: id %u, gpuaddr 0x%llx, size %llu (%s)", im.id,
		      (unsigned long long)gi.gpuaddr, (unsigned long long)gi.size, ir ? strerror(errno) : "info ok");
		struct zc_kgsl_free fr = {.id = im.id};
		ioctl(k, ZC_KGSL_FREE, &fr);
	}
	close(k);
}

#ifdef RHD_HARNESS
static void zc_show(ANativeWindow *win, AHardwareBuffer *b, const AHardwareBuffer_Desc *dd, int fd)
{
	void *a = dlopen("libandroid.so", RTLD_NOW);
	if (!a) return;
	ASurfaceControl *(*mk)(ANativeWindow *, const char *) = dlsym(a, "ASurfaceControl_createFromWindow");
	void (*rel)(ASurfaceControl *) = dlsym(a, "ASurfaceControl_release");
	ASurfaceTransaction *(*tc)(void) = dlsym(a, "ASurfaceTransaction_create");
	void (*tdel)(ASurfaceTransaction *) = dlsym(a, "ASurfaceTransaction_delete");
	void (*tap)(ASurfaceTransaction *) = dlsym(a, "ASurfaceTransaction_apply");
	void (*sbuf)(ASurfaceTransaction *, ASurfaceControl *, AHardwareBuffer *, int) =
		dlsym(a, "ASurfaceTransaction_setBuffer");
	void (*sgeo)(ASurfaceTransaction *, ASurfaceControl *, const ARect *, const ARect *, int32_t) =
		dlsym(a, "ASurfaceTransaction_setGeometry");
	void (*svis)(ASurfaceTransaction *, ASurfaceControl *, int8_t) = dlsym(a, "ASurfaceTransaction_setVisibility");
	void (*sz)(ASurfaceTransaction *, ASurfaceControl *, int32_t) = dlsym(a, "ASurfaceTransaction_setZOrder");
	if (!mk || !rel || !tc || !tdel || !tap || !sbuf || !sgeo || !svis || !sz) return;
	/* Write a pattern through the received fd's mapping (the way the Debian side would), else lock. */
	size_t len = (size_t)dd->stride * dd->height * 4;
	uint32_t *px = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	const char *how = "dma-buf mmap of the received fd";
	if (px == MAP_FAILED) {
		px = NULL;
		how = "AHardwareBuffer_lock";
		if (AHardwareBuffer_lock(b, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, -1, NULL, (void **)&px)) px = NULL;
	}
	if (!px) return;
	for (uint32_t y = 0; y < dd->height; y++)
		for (uint32_t x = 0; x < dd->width; x++)
			px[(size_t)y * dd->stride + x] = 0xff000000u | (((x / 40 + y / 40) & 1) ? 0x00ff8800u : 0x002060ffu);
	if (strcmp(how, "AHardwareBuffer_lock")) munmap(px, len); else AHardwareBuffer_unlock(b, NULL);
	ASurfaceControl *sc = mk(win, "rh-zc-probe");
	if (!sc) return;
	ASurfaceTransaction *t = tc();
	ARect src = {0, 0, (int32_t)dd->width, (int32_t)dd->height}, dst = {100, 300, 100 + (int32_t)dd->width, 300 + (int32_t)dd->height};
	sbuf(t, sc, b, -1);
	sgeo(t, sc, &src, &dst, 0);
	sz(t, sc, 10);
	svis(t, sc, 1);
	tap(t);
	tdel(t);
	logf_("zc-probe: harness: buffer shown through a child SurfaceControl for 4 s (written by %s)", how);
	sleep(4);
	t = tc();
	svis(t, sc, 0);
	tap(t);
	tdel(t);
	rel(sc);
}
#endif

/* What Turnip on KGSL allocates exportable memory from, as this uid: dma-heap allocation and the kernel's
 * dma-buf sync_file ioctls on a buffer that is certainly a dma-buf. */
static void zc_heaps(void)
{
	static const char *heaps[] = {"/dev/dma_heap/system", "/dev/dma_heap/qcom,system"};
	for (unsigned i = 0; i < sizeof heaps / sizeof heaps[0]; i++) {
		int h = open(heaps[i], O_RDONLY | O_CLOEXEC);
		if (h < 0) {
			logf_("zc-probe: %s: %s", heaps[i], strerror(errno));
			continue;
		}
		struct dma_heap_allocation_data ad = {.len = 1 << 20, .fd_flags = O_RDWR | O_CLOEXEC};
		if (ioctl(h, DMA_HEAP_IOCTL_ALLOC, &ad)) {
			logf_("zc-probe: %s: allocate 1 MiB: %s", heaps[i], strerror(errno));
		} else {
			int fd = (int)ad.fd;
			struct dma_buf_export_sync_file ex = {.flags = DMA_BUF_SYNC_READ, .fd = -1};
			int r = ioctl(fd, DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &ex);
			char info[256];
			zc_fdinfo(fd, info, sizeof info);
			logf_("zc-probe: %s: 1 MiB ok (%s); EXPORT_SYNC_FILE %s", heaps[i], info,
			      r ? strerror(errno) : "ok (kernel has dma-buf sync_file)");
			if (!r && ex.fd >= 0) close(ex.fd);
			close(fd);
		}
		close(h);
	}
}

static void *zc_probe_thread(void *arg)
{
	ANativeWindow *win = arg;
	struct utsname u;
	if (!uname(&u)) logf_("zc-probe: kernel %s", u.release);
	zc_heaps();
	void *a = dlopen("libandroid.so", RTLD_NOW);
	ASurfaceControl *(*mk)(ANativeWindow *, const char *) = a ? dlsym(a, "ASurfaceControl_createFromWindow") : NULL;
	void (*rel)(ASurfaceControl *) = a ? dlsym(a, "ASurfaceControl_release") : NULL;
	ASurfaceControl *sc = mk ? mk(win, "rh-zc-probe") : NULL;
	logf_("zc-probe: ASurfaceControl_createFromWindow on the app's Surface: %s", sc ? "ok" : "failed");
	if (sc && rel) rel(sc);
	void *nw = dlopen("libnativewindow.so", RTLD_NOW);
	logf_("zc-probe: libnativewindow ANativeWindow_dequeueBuffer %s, AHardwareBuffer_getNativeHandle %s",
	      nw && dlsym(nw, "ANativeWindow_dequeueBuffer") ? "present" : "absent",
	      nw && dlsym(nw, "AHardwareBuffer_getNativeHandle") ? "present" : "absent");
	static const struct { const char *name; uint64_t usage; } kinds[] = {
		{"gpu render+compose", AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
		 AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY},
		{"gpu render+compose+cpu write", AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT |
		 AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY |
		 AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN},
	};
	for (unsigned i = 0; i < sizeof kinds / sizeof kinds[0]; i++) {
		AHardwareBuffer_Desc d = {.width = 1280, .height = 720, .layers = 1,
					  .format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, .usage = kinds[i].usage};
		AHardwareBuffer *b = NULL;
		int r = AHardwareBuffer_allocate(&d, &b);
		if (r || !b) {
			logf_("zc-probe: AHB %s 1280x720 RGBA8888: allocate failed %d", kinds[i].name, r);
			continue;
		}
		AHardwareBuffer_Desc dd;
		AHardwareBuffer_describe(b, &dd);
		logf_("zc-probe: AHB %s 1280x720 RGBA8888: ok, stride %u px", kinds[i].name, dd.stride);
		int sv[2];
		if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) == 0) {
			int fds[16], nints = 0;
			int32_t ints[48];
			r = AHardwareBuffer_sendHandleToUnixSocket(b, sv[0]);
			int nfd = r ? 0 : zc_recv_handle(sv[1], fds, 16, ints, 48, &nints);
			if (r) logf_("zc-probe:   sendHandleToUnixSocket: %d", r);
			char hx[48 * 11 + 1] = "";
			for (int k = 0; k < nints && k < 24; k++)
				snprintf(hx + strlen(hx), sizeof hx - strlen(hx), "%x ", (unsigned)ints[k]);
			if (nints) logf_("zc-probe:   handle words: %s", hx);
			for (int k = 0; k < nfd; k++) {
				if (k == 0) zc_try_fd(fds[k], (uint64_t)dd.stride * dd.height * 4);
				else {
					char info[256];
					zc_fdinfo(fds[k], info, sizeof info);
					logf_("zc-probe:   fd #%d: size %lld, %s", k, (long long)lseek(fds[k], 0, SEEK_END),
					      info[0] ? info : "no dma-buf fdinfo");
				}
			}
#ifdef RHD_HARNESS
			if (i == 1 && nfd > 0) zc_show(win, b, &dd, fds[0]);
#endif
			for (int k = 0; k < nfd; k++) close(fds[k]);
			close(sv[0]);
			close(sv[1]);
		}
		AHardwareBuffer_release(b);
	}
	ANativeWindow_release(win);
	logf_("zc-probe: done");
	return NULL;
}

static void zc_probe_once(ANativeWindow *win)
{
	static int done;
	if (done || !win) return;
	done = 1;
#ifndef RHD_HARNESS
	char v[PROP_VALUE_MAX] = "";
	if (__system_property_get("ro.rh.term_zc_probe", v) <= 0 || strcmp(v, "1")) return;
#endif
	ANativeWindow_acquire(win);
	pthread_t t;
	if (pthread_create(&t, NULL, zc_probe_thread, win)) {
		ANativeWindow_release(win);
		return;
	}
	pthread_detach(t);
}
