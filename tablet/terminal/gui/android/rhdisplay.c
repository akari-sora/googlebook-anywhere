// SPDX-License-Identifier: Apache-2.0
/*
 * rhdisplay: the display side of rehost's crosvm stand-in (Android guest).
 *
 * The original Terminal shows the VM's display in a SurfaceView. It asks
 * virtualizationservice for the display service registered for its VM's CID
 * (IVirtualizationServiceInternal code 17, waitDisplayService(cid)) and
 * hands it the view's Surface (ICrosvmAndroidDisplayService.setSurface).
 * crosvm normally registers that service (code 16, setDisplayService(cid,
 * binder)) and copies the virtio-gpu scanout into the Surface.
 *
 * Here the stand-in (rhcrosvm) starts this helper with crosvm's own display
 * and input arguments. It registers the same service, takes the Surface,
 * and connects to rh-display in the Debian instance (emulated vsock,
 * terminal/gui/rhd_proto.h), whose frames it copies into the Surface; the
 * app's input sockets (--input ...[path=/proc/self/fd/N]) are read here and
 * forwarded as evdev events.
 *
 *   rhdisplay --android-display-service=cid:N [--gpu=...displays=[[mode=windowed[W,H],...]]]
 *             [--input KIND[path=/proc/self/fd/N,width=W,height=H]]...
 *
 * Built with -DRHD_HARNESS it is instead a JNI library for the AVD test app
 * (terminal/gui/android/harness): the Surface comes from the app's own
 * SurfaceView through a Parcel, input from the app's views.
 */
#define _GNU_SOURCE
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <linux/vm_sockets.h>
#include <time.h>
#include <unistd.h>

#include "../rhd_proto.h"

#define TAG "rhdisplay"

static void logf_(const char *fmt, ...)
{
	char line[768];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	__android_log_write(ANDROID_LOG_INFO, TAG, line);
#ifndef RHD_HARNESS
	/* virtmgr drops its children's stderr: keep a guest-side log too. */
	char b[900];
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	int n = snprintf(b, sizeof b, "%ld.%03ld rhdisplay[%d]: %s\n", (long)ts.tv_sec, ts.tv_nsec / 1000000,
			 (int)getpid(), line);
	int fd = open("/data/local/tmp/rhcrosvm.log", O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0666);
	if (fd >= 0) {
		(void)!write(fd, b, (size_t)(n < (int)sizeof b ? n : (int)sizeof b - 1));
		close(fd);
	}
#endif
}

static uint64_t now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* -------------------------------------------------------------- state */

#define MAXPOOL 64
#define MAXDEV 8

struct mpool {
	uint32_t id;
	int fd;
	void *map;
	uint64_t size;
};

struct indev {
	int fd;
	uint32_t kind, width, height;
	struct rhd_ev pend[RHD_MAX_EVENTS];
	uint32_t npend;
	unsigned char part[8];
	size_t partlen;
};

static struct {
	pthread_mutex_t mu;
	ANativeWindow *win, *cursor_win;
	int cursor_stream;
	int32_t win_w, win_h;           /* buffer geometry we last set */
	int32_t fmt;
	bool full_next;                 /* next frame: copy everything */
	uint32_t cid, port;
	const char *unix_name;          /* harness: abstract name instead of AF_VSOCK */
	int sfd;                        /* rh-display connection */
	int wake[2];                    /* poke the I/O loop */
	struct mpool pools[MAXPOOL];
	struct indev dev[MAXDEV];
	int ndev;
	uint32_t disp_w, disp_h, dpi, hz;
	int32_t hot_x, hot_y;
	/* stats */
	uint64_t frames, bytes, copy_ns, lock_ns, t0;
	uint64_t lat_sum, lat_max;
} G = { .mu = PTHREAD_MUTEX_INITIALIZER, .cursor_stream = -1, .sfd = -1, .wake = { -1, -1 },
	.disp_w = 1280, .disp_h = 720, .dpi = 160, .hz = 60, .port = RHD_PORT };

static void poke(void)
{
	if (G.wake[1] >= 0) (void)!write(G.wake[1], "x", 1);
}

/* --------------------------------------------------------- connection */

static int send_all(int fd, const void *buf, size_t n)
{
	const char *p = buf;
	while (n) {
		ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
		if (w < 0) {
			if (errno == EINTR) continue;
			if (errno == EAGAIN) {
				struct pollfd q = { fd, POLLOUT, 0 };
				poll(&q, 1, 100);
				continue;
			}
			return -1;
		}
		p += w;
		n -= (size_t)w;
	}
	return 0;
}

static void server_close(void);

static int send_msg(uint32_t type, const void *a, size_t alen, const void *b, size_t blen)
{
	if (G.sfd < 0) return -1;
	struct rhd_hdr h = { type, (uint32_t)(alen + blen) };
	unsigned char buf[sizeof h + sizeof(struct rhd_input) + RHD_MAX_EVENTS * sizeof(struct rhd_ev)];
	if (sizeof h + alen + blen <= sizeof buf) {
		memcpy(buf, &h, sizeof h);
		if (alen) memcpy(buf + sizeof h, a, alen);
		if (blen) memcpy(buf + sizeof h + alen, b, blen);
		if (send_all(G.sfd, buf, sizeof h + alen + blen) == 0) return 0;
	} else if (send_all(G.sfd, &h, sizeof h) == 0 && (!alen || send_all(G.sfd, a, alen) == 0) &&
		   (!blen || send_all(G.sfd, b, blen) == 0)) {
		return 0;
	}
	server_close();
	return -1;
}

static void unmap_pools(void)
{
	for (int i = 0; i < MAXPOOL; i++) {
		if (G.pools[i].map) munmap(G.pools[i].map, G.pools[i].size);
		if (G.pools[i].fd >= 0 && G.pools[i].id) close(G.pools[i].fd);
		memset(&G.pools[i], 0, sizeof G.pools[i]);
		G.pools[i].fd = -1;
	}
}

static void server_close(void)
{
	if (G.sfd < 0) return;
	logf_("rh-display connection closed");
	close(G.sfd);
	G.sfd = -1;
	unmap_pools();
}

static int connect_server(void)
{
	int fd;
	if (G.unix_name) {
		struct sockaddr_un a = { .sun_family = AF_UNIX };
		size_t n = strlen(G.unix_name);
		if (n + 1 > sizeof a.sun_path) return -1;
		memcpy(a.sun_path + 1, G.unix_name, n);
		fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (fd < 0) return -1;
		if (connect(fd, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n))) {
			close(fd);
			return -1;
		}
	} else {
		struct sockaddr_vm a = { .svm_family = AF_VSOCK, .svm_cid = G.cid, .svm_port = G.port };
		fd = socket(AF_VSOCK, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (fd < 0) return -1;
		if (connect(fd, (struct sockaddr *)&a, sizeof a)) {
			close(fd);
			return -1;
		}
	}
	return fd;
}

static void send_hello(uint32_t type)
{
	struct rhd_size s = { RHD_VERSION, G.disp_w, G.disp_h, G.dpi, G.hz };
	pthread_mutex_lock(&G.mu);
	if (G.win) {
		int w = ANativeWindow_getWidth(G.win), h = ANativeWindow_getHeight(G.win);
		if (w > 0 && h > 0) s.width = (uint32_t)w, s.height = (uint32_t)h;
	}
	pthread_mutex_unlock(&G.mu);
	send_msg(type, &s, sizeof s, NULL, 0);
}

/* ------------------------------------------------------------- frames */

static struct mpool *pool_get(uint32_t id)
{
	for (int i = 0; i < MAXPOOL; i++)
		if (G.pools[i].id == id) return &G.pools[i];
	return NULL;
}

static void pool_add(uint32_t id, uint64_t size, int fd)
{
	struct mpool *p = pool_get(id);
	if (!p) {
		for (int i = 0; i < MAXPOOL && !p; i++)
			if (!G.pools[i].id) p = &G.pools[i];
		if (!p) {
			logf_("too many pools");
			close(fd);
			return;
		}
	} else {
		if (p->map) munmap(p->map, p->size);
		if (p->fd >= 0 && p->fd != fd) close(p->fd);
	}
	p->id = id;
	p->fd = fd;
	p->size = size;
	p->map = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
	if (p->map == MAP_FAILED) {
		logf_("pool %u: mmap %llu: %s", id, (unsigned long long)size, strerror(errno));
		p->map = NULL;
	}
}

static void pool_drop(uint32_t id)
{
	struct mpool *p = pool_get(id);
	if (!p) return;
	if (p->map) munmap(p->map, p->size);
	close(p->fd);
	memset(p, 0, sizeof *p);
	p->fd = -1;
}

/* wl_shm ARGB/XRGB8888 (B,G,R,A bytes) into an RGBA/RGBX window buffer. */
static void copy_rows(uint8_t *dst, int32_t dstride, const uint8_t *src, uint32_t sstride, int32_t x, int32_t y,
		      int32_t w, int32_t h, bool opaque)
{
	const uint32_t amask = opaque ? 0xff000000u : 0;
	for (int32_t r = 0; r < h; r++) {
		const uint32_t *s = (const uint32_t *)(src + (size_t)(y + r) * sstride) + x;
		uint32_t *d = (uint32_t *)(dst + (size_t)(y + r) * (size_t)dstride * 4) + x;
		for (int32_t i = 0; i < w; i++) {
			uint32_t p = s[i];
			d[i] = (p & 0xff00ff00u) | ((p >> 16) & 0xffu) | ((p & 0xffu) << 16) | amask;
		}
	}
}

static void handle_frame(const struct rhd_frame *f, const struct rhd_rect *rects)
{
	uint64_t t0 = now_ns();
	struct rhd_done done = { .buffer = f->buffer };
	struct mpool *p = pool_get(f->pool);
	pthread_mutex_lock(&G.mu);
	ANativeWindow *win = G.win;
	if (win && p && p->map && f->offset + (uint64_t)f->stride * f->height <= p->size) {
		bool opaque = f->format == RHD_FMT_XRGB8888;
		int32_t fmt = opaque ? AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM : AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
		bool full = G.full_next || f->nrect == 0;
		if ((int32_t)f->width != G.win_w || (int32_t)f->height != G.win_h || fmt != G.fmt) {
			/* The buffer takes the frame's size; SurfaceFlinger scales it to the view. */
			ANativeWindow_setBuffersGeometry(win, (int32_t)f->width, (int32_t)f->height, fmt);
			G.win_w = (int32_t)f->width, G.win_h = (int32_t)f->height, G.fmt = fmt;
			full = true;
		}
		ARect dirty = { 0, 0, (int32_t)f->width, (int32_t)f->height };
		if (!full) {
			int32_t l = INT32_MAX, t = INT32_MAX, r = 0, b = 0;
			for (uint32_t i = 0; i < f->nrect; i++) {
				const struct rhd_rect *q = &rects[i];
				if (q->w <= 0 || q->h <= 0) continue;
				if (q->x < l) l = q->x;
				if (q->y < t) t = q->y;
				if (q->x + q->w > r) r = q->x + q->w;
				if (q->y + q->h > b) b = q->y + q->h;
			}
			if (r > l && b > t) dirty = (ARect){ l < 0 ? 0 : l, t < 0 ? 0 : t, r, b };
		}
		if (dirty.right > (int32_t)f->width) dirty.right = (int32_t)f->width;
		if (dirty.bottom > (int32_t)f->height) dirty.bottom = (int32_t)f->height;
		ANativeWindow_Buffer buf;
		uint64_t tl = now_ns();
		if (ANativeWindow_lock(win, &buf, &dirty) == 0) {
			uint64_t tc = now_ns();
			if (full)
				logf_("frame %u: %ux%u fmt %u -> window buffer %dx%d stride %d format %d, dirty %d,%d-%d,%d",
				      f->seq, f->width, f->height, f->format, buf.width, buf.height, buf.stride, buf.format,
				      dirty.left, dirty.top, dirty.right, dirty.bottom);
			/* lock may widen the dirty rect (no copy-back): honour it. */
			if (buf.width == (int32_t)f->width && buf.height == (int32_t)f->height) {
				const uint8_t *src = (const uint8_t *)p->map + f->offset;
				copy_rows(buf.bits, buf.stride, src, f->stride, dirty.left, dirty.top,
					  dirty.right - dirty.left, dirty.bottom - dirty.top, opaque);
				G.bytes += (uint64_t)(dirty.right - dirty.left) * (uint64_t)(dirty.bottom - dirty.top) * 4;
			}
			uint64_t te = now_ns();
			ANativeWindow_unlockAndPost(win);
			G.full_next = false;
			G.frames++;
			G.lock_ns += tc - tl;
			G.copy_ns += te - tc;
			uint64_t lat = now_ns() - f->commit_ns;
			G.lat_sum += lat;
			if (lat > G.lat_max) G.lat_max = lat;
		} else {
			logf_("ANativeWindow_lock failed");
			G.full_next = true;
		}
	}
	pthread_mutex_unlock(&G.mu);
	done.post_ns = now_ns();
	(void)t0;
	send_msg(RHD_DONE, &done, sizeof done, NULL, 0);
}

static void handle_cursor(const struct rhd_cursor *c, const uint32_t *px)
{
	pthread_mutex_lock(&G.mu);
	G.hot_x = c->hot_x, G.hot_y = c->hot_y;
	ANativeWindow *cw = G.cursor_win;
	if (cw && c->width && c->height) {
		ANativeWindow_setBuffersGeometry(cw, (int32_t)c->width, (int32_t)c->height,
						 AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM);
		ANativeWindow_Buffer b;
		if (ANativeWindow_lock(cw, &b, NULL) == 0) {
			copy_rows(b.bits, b.stride, (const uint8_t *)px, c->width * 4, 0, 0, (int32_t)c->width,
				  (int32_t)c->height, false);
			ANativeWindow_unlockAndPost(cw);
		}
	}
	pthread_mutex_unlock(&G.mu);
}

static void handle_cursor_pos(const struct rhd_cursor_pos *cp)
{
	pthread_mutex_lock(&G.mu);
	int s = G.cursor_stream;
	int32_t xy[2] = { cp->x - G.hot_x, cp->y - G.hot_y };
	pthread_mutex_unlock(&G.mu);
	if (s >= 0) (void)!send(s, xy, sizeof xy, MSG_NOSIGNAL | MSG_DONTWAIT);
}

/* Messages from rh-display. Header first (fds ride on it), then the payload. */
static unsigned char rbuf[sizeof(struct rhd_hdr) + RHD_MAX_PAYLOAD + 64];

static int recv_exact(int fd, void *buf, size_t n, int *gotfd)
{
	size_t off = 0;
	while (off < n) {
		union { struct cmsghdr c; char b[CMSG_SPACE(sizeof(int) * 4)]; } u;
		struct iovec io = { (char *)buf + off, n - off };
		struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = u.b, .msg_controllen = sizeof u.b };
		ssize_t r = recvmsg(fd, &m, MSG_CMSG_CLOEXEC);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return -1;
		for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
			if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
				int nfd = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
				int fds[4];
				memcpy(fds, CMSG_DATA(c), (size_t)nfd * sizeof(int));
				for (int i = 0; i < nfd; i++) {
					if (gotfd && *gotfd < 0) *gotfd = fds[i];
					else close(fds[i]);
				}
			}
		}
		off += (size_t)r;
	}
	return 0;
}

static void server_readable(void)
{
	int fd = -1;
	struct rhd_hdr h;
	if (recv_exact(G.sfd, &h, sizeof h, &fd) || h.len > RHD_MAX_PAYLOAD ||
	    (h.len && recv_exact(G.sfd, rbuf, h.len, NULL))) {
		if (fd >= 0) close(fd);
		server_close();
		return;
	}
	switch (h.type) {
	case RHD_POOL: {
		struct rhd_pool m;
		memcpy(&m, rbuf, sizeof m);
		if (fd < 0) {
			logf_("pool %u without fd", m.pool);
			break;
		}
		pool_add(m.pool, m.size, fd);
		fd = -1;
		break;
	}
	case RHD_POOL_GONE: {
		struct rhd_pool m;
		memcpy(&m, rbuf, sizeof m);
		pool_drop(m.pool);
		break;
	}
	case RHD_FRAME: {
		struct rhd_frame f;
		memcpy(&f, rbuf, sizeof f);
		if (f.nrect > RHD_MAX_RECTS || sizeof f + f.nrect * sizeof(struct rhd_rect) > h.len) break;
		handle_frame(&f, (const struct rhd_rect *)(rbuf + sizeof f));
		break;
	}
	case RHD_CURSOR: {
		struct rhd_cursor c;
		memcpy(&c, rbuf, sizeof c);
		if ((uint64_t)c.width * c.height * 4 + sizeof c > h.len) break;
		handle_cursor(&c, (const uint32_t *)(rbuf + sizeof c));
		break;
	}
	case RHD_CURSOR_POS: {
		struct rhd_cursor_pos cp;
		memcpy(&cp, rbuf, sizeof cp);
		handle_cursor_pos(&cp);
		break;
	}
	default:
		logf_("unknown message %u", h.type);
	}
	if (fd >= 0) close(fd);
}

/* -------------------------------------------------------------- input */

static void dev_flush(struct indev *d)
{
	if (!d->npend) return;
	struct rhd_input in = { d->kind, d->npend, d->width, d->height };
	send_msg(RHD_INPUT, &in, sizeof in, d->pend, d->npend * sizeof(struct rhd_ev));
	d->npend = 0;
}

static void dev_push(struct indev *d, const struct rhd_ev *e)
{
	d->pend[d->npend++] = *e;
	if (e->type == 0 /* EV_SYN */ || d->npend == RHD_MAX_EVENTS) dev_flush(d);
}

static void dev_readable(struct indev *d)
{
	unsigned char b[4096];
	ssize_t n = read(d->fd, b, sizeof b);
	if (n <= 0) {
		if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
			logf_("input %u closed", d->kind);
			close(d->fd);
			d->fd = -1;
		}
		return;
	}
	size_t off = 0;
	if (d->partlen) {
		size_t k = 8 - d->partlen < (size_t)n ? 8 - d->partlen : (size_t)n;
		memcpy(d->part + d->partlen, b, k);
		d->partlen += k;
		off = k;
		if (d->partlen == 8) {
			struct rhd_ev e;
			memcpy(&e, d->part, 8);
			if (G.sfd >= 0) dev_push(d, &e);
			d->partlen = 0;
		}
	}
	for (; off + 8 <= (size_t)n; off += 8) {
		struct rhd_ev e;
		memcpy(&e, b + off, 8);
		if (G.sfd >= 0) dev_push(d, &e);
	}
	if (off < (size_t)n) memcpy(d->part, b + off, (size_t)n - off), d->partlen = (size_t)n - off;
}

/* ------------------------------------------------------------ I/O loop */

static void stats(void)
{
	uint64_t t = now_ns();
	if (!G.t0) G.t0 = t;
	if (t - G.t0 < 5000000000ull) return;
	double s = (double)(t - G.t0) / 1e9;
	if (G.frames)
		logf_("posted %.1f fps (%llu frames in %.1f s), copy %.2f ms/frame, lock %.2f ms/frame, %.1f MB/s, "
		      "commit->post avg %.2f ms max %.2f ms, window %dx%d",
		      G.frames / s, (unsigned long long)G.frames, s, G.copy_ns / 1e6 / G.frames,
		      G.lock_ns / 1e6 / G.frames, G.bytes / 1e6 / s, G.lat_sum / 1e6 / G.frames, G.lat_max / 1e6,
		      G.win_w, G.win_h);
	G.frames = G.bytes = G.copy_ns = G.lock_ns = G.lat_sum = G.lat_max = 0;
	G.t0 = t;
}

static void *io_loop(void *arg)
{
	(void)arg;
	uint64_t next_try = 0;
	bool had_win = false;
	for (;;) {
		pthread_mutex_lock(&G.mu);
		bool have_win = G.win != NULL;
		pthread_mutex_unlock(&G.mu);
		/* Connect while a Surface is shown; the server starts with the
		 * user's session (enable_display), possibly after the Surface. */
		if (G.sfd < 0 && have_win && now_ns() >= next_try) {
			G.sfd = connect_server();
			if (G.sfd >= 0) {
				logf_("connected to rh-display (%s)", G.unix_name ? G.unix_name : "vsock");
				G.full_next = true;
				send_hello(RHD_HELLO);
				had_win = true;
			} else {
				static int last_err;
				if (errno != last_err) logf_("rh-display not reachable yet: %s", strerror(errno));
				last_err = errno;
				next_try = now_ns() + 500000000ull;
			}
		}
		if (G.sfd >= 0 && have_win != had_win) {
			struct rhd_visible v = { have_win };
			send_msg(RHD_VISIBLE, &v, sizeof v, NULL, 0);
			if (have_win) send_hello(RHD_RESIZE);
			had_win = have_win;
		}
		struct pollfd p[2 + MAXDEV];
		int n = 0;
		p[n++] = (struct pollfd){ G.wake[0], POLLIN, 0 };
		int sidx = -1;
		if (G.sfd >= 0) sidx = n, p[n++] = (struct pollfd){ G.sfd, POLLIN, 0 };
		int didx[MAXDEV];
		for (int i = 0; i < G.ndev; i++) {
			didx[i] = -1;
			if (G.dev[i].fd >= 0) didx[i] = n, p[n++] = (struct pollfd){ G.dev[i].fd, POLLIN, 0 };
		}
		int r = poll(p, (nfds_t)n, G.sfd < 0 && have_win ? 500 : 1000);
		if (r < 0 && errno != EINTR) break;
		if (p[0].revents & POLLIN) {
			char x[64];
			(void)!read(G.wake[0], x, sizeof x);
		}
		if (sidx >= 0 && (p[sidx].revents & (POLLIN | POLLHUP | POLLERR))) server_readable();
		for (int i = 0; i < G.ndev; i++)
			if (didx[i] >= 0 && (p[didx[i]].revents & (POLLIN | POLLHUP | POLLERR))) dev_readable(&G.dev[i]);
		stats();
	}
	return NULL;
}

#include "zc_probe.h"   /* phase-2 design input: once per process when ro.rh.term_zc_probe=1, logs only */

static void set_window(ANativeWindow *w, bool cursor)
{
	pthread_mutex_lock(&G.mu);
	ANativeWindow **slot = cursor ? &G.cursor_win : &G.win;
	if (*slot) ANativeWindow_release(*slot);
	*slot = w;
	if (!cursor) {
		G.win_w = G.win_h = 0;
		G.full_next = true;
	}
	pthread_mutex_unlock(&G.mu);
	if (w)
		logf_("%s surface set: %dx%d format %d", cursor ? "cursor" : "main", ANativeWindow_getWidth(w),
		      ANativeWindow_getHeight(w), ANativeWindow_getFormat(w));
	else
		logf_("%s surface removed", cursor ? "cursor" : "main");
	poke();
	if (w && !cursor) zc_probe_once(w);
}

static void start_io(void)
{
	if (pipe2(G.wake, O_CLOEXEC | O_NONBLOCK)) return;
	for (int i = 0; i < MAXPOOL; i++) G.pools[i].fd = -1;
	pthread_t t;
	pthread_create(&t, NULL, io_loop, NULL);
	pthread_detach(t);
}

#ifndef RHD_HARNESS
/* ------------------------------------------------- binder (guest only) */

#include <android/binder_ibinder.h>
#include <android/binder_parcel.h>
#include <android/binder_status.h>
#include <android/native_window_aidl.h>

/* Not in the NDK (apex / LL-NDK API of libbinder_ndk): resolved at run time. */
static AIBinder *(*p_waitForService)(const char *);
static AIBinder *(*p_checkService)(const char *);
static void (*p_startThreadPool)(void);
static bool (*p_setThreadPoolMaxThreadCount)(uint32_t);
static void (*p_joinThreadPool)(void);

#define DISPLAY_DESCRIPTOR "android.crosvm.ICrosvmAndroidDisplayService"
#define VSI_DESCRIPTOR "android.system.virtualizationservice_internal.IVirtualizationServiceInternal"
#define VSI_SET_DISPLAY_SERVICE 16   /* setDisplayService(int cid, IBinder): crosvm's own proxy uses 16 */

static void *on_create(void *a) { return a; }
static void on_destroy(void *u) { (void)u; }

static binder_status_t reply_ok(AParcel *out)
{
	AStatus *st = AStatus_newOk();
	binder_status_t r = AParcel_writeStatusHeader(out, st);
	AStatus_delete(st);
	return r;
}

static binder_status_t display_transact(AIBinder *b, transaction_code_t code, const AParcel *in, AParcel *out)
{
	(void)b;
	switch (code) {
	case 1: { /* setSurface(in Surface surface, boolean forCursor) */
		int32_t nonnull = 0;
		ANativeWindow *w = NULL;
		bool cursor = false;
		binder_status_t r = AParcel_readInt32(in, &nonnull);
		if (r == STATUS_OK && nonnull) r = ANativeWindow_readFromParcel(in, &w);
		if (r == STATUS_OK) r = AParcel_readBool(in, &cursor);
		if (r != STATUS_OK) {
			logf_("setSurface: parcel read failed (%d)", r);
			if (w) ANativeWindow_release(w);
			return r;
		}
		set_window(w, cursor);
		return reply_ok(out);
	}
	case 2: { /* setCursorStream(in ParcelFileDescriptor stream) */
		int32_t nonnull = 0;
		int fd = -1;
		binder_status_t r = AParcel_readInt32(in, &nonnull);
		if (r == STATUS_OK && nonnull) r = AParcel_readParcelFileDescriptor(in, &fd);
		if (r != STATUS_OK) return r;
		pthread_mutex_lock(&G.mu);
		if (G.cursor_stream >= 0) close(G.cursor_stream);
		G.cursor_stream = fd;
		pthread_mutex_unlock(&G.mu);
		logf_("cursor stream fd %d", fd);
		return reply_ok(out);
	}
	case 3: { /* removeSurface(boolean forCursor) */
		bool cursor = false;
		binder_status_t r = AParcel_readBool(in, &cursor);
		if (r != STATUS_OK) return r;
		set_window(NULL, cursor);
		return reply_ok(out);
	}
	default:
		logf_("display service: transaction %u not handled", code);
		return STATUS_UNKNOWN_TRANSACTION;
	}
}

static binder_status_t vsi_transact(AIBinder *b, transaction_code_t c, const AParcel *i, AParcel *o)
{
	(void)b; (void)c; (void)i; (void)o;
	return STATUS_UNKNOWN_TRANSACTION;
}

static int register_display_service(uint32_t cid)
{
	void *h = dlopen("libbinder_ndk.so", RTLD_NOW | RTLD_NOLOAD);
	if (!h) h = dlopen("libbinder_ndk.so", RTLD_NOW);
	if (!h) {
		logf_("libbinder_ndk: %s", dlerror());
		return -1;
	}
	p_waitForService = (AIBinder * (*)(const char *))dlsym(h, "AServiceManager_waitForService");
	p_checkService = (AIBinder * (*)(const char *))dlsym(h, "AServiceManager_checkService");
	p_startThreadPool = (void (*)(void))dlsym(h, "ABinderProcess_startThreadPool");
	p_setThreadPoolMaxThreadCount = (bool (*)(uint32_t))dlsym(h, "ABinderProcess_setThreadPoolMaxThreadCount");
	p_joinThreadPool = (void (*)(void))dlsym(h, "ABinderProcess_joinThreadPool");
	if (!p_startThreadPool || (!p_waitForService && !p_checkService)) {
		logf_("libbinder_ndk: service manager / thread pool symbols missing");
		return -1;
	}
	if (p_setThreadPoolMaxThreadCount) p_setThreadPoolMaxThreadCount(2);
	p_startThreadPool();

	AIBinder_Class *dc = AIBinder_Class_define(DISPLAY_DESCRIPTOR, on_create, on_destroy, display_transact);
	AIBinder *svc = AIBinder_new(dc, NULL);
	AIBinder_Class *vc = AIBinder_Class_define(VSI_DESCRIPTOR, on_create, on_destroy, vsi_transact);
	uint64_t t0 = now_ns();
	AIBinder *vs = p_waitForService ? p_waitForService("android.system.virtualizationservice")
					: p_checkService("android.system.virtualizationservice");
	if (!vs) {
		logf_("virtualizationservice not found");
		return -1;
	}
	if (!AIBinder_associateClass(vs, vc)) {
		logf_("virtualizationservice: descriptor mismatch");
		return -1;
	}
	AParcel *in = NULL, *out = NULL;
	binder_status_t r = AIBinder_prepareTransaction(vs, &in);
	if (r == STATUS_OK) r = AParcel_writeInt32(in, (int32_t)cid);
	if (r == STATUS_OK) r = AParcel_writeStrongBinder(in, svc);
	if (r == STATUS_OK) r = AIBinder_transact(vs, VSI_SET_DISPLAY_SERVICE, &in, &out, 0);
	AStatus *st = NULL;
	if (r == STATUS_OK) r = AParcel_readStatusHeader(out, &st);
	bool ok = r == STATUS_OK && st && AStatus_isOk(st);
	logf_("setDisplayService(cid %u) %s (binder %d, status %s) after %.1f ms", cid, ok ? "ok" : "FAILED", r,
	      st ? AStatus_getDescription(st) : "-", (now_ns() - t0) / 1e6);
	if (st) AStatus_delete(st);
	if (out) AParcel_delete(out);
	/* svc stays referenced for the life of the process. */
	return ok ? 0 : -1;
}

/* "KIND[path=/proc/self/fd/N,width=W,height=H]" */
static void parse_input(const char *v)
{
	if (G.ndev >= MAXDEV) return;
	struct indev *d = &G.dev[G.ndev];
	memset(d, 0, sizeof *d);
	d->fd = -1;
	if (!strncmp(v, "multi-touch-trackpad", 20)) d->kind = RHD_DEV_TRACKPAD;
	else if (!strncmp(v, "multi-touch", 11) || !strncmp(v, "single-touch", 12)) d->kind = RHD_DEV_TOUCH;
	else if (!strncmp(v, "keyboard", 8)) d->kind = RHD_DEV_KEYBOARD;
	else if (!strncmp(v, "mouse", 5)) d->kind = RHD_DEV_MOUSE;
	else return;
	const char *s;
	if ((s = strstr(v, "path="))) {
		const char *f = strstr(s, "/fd/");
		d->fd = f ? atoi(f + 4) : -1;
		if (!f) {
			char path[256];
			size_t n = strcspn(s + 5, ",]");
			snprintf(path, sizeof path, "%.*s", (int)n, s + 5);
			d->fd = open(path, O_RDWR | O_CLOEXEC);
		}
	}
	if ((s = strstr(v, "width="))) d->width = (uint32_t)atoi(s + 6);
	if ((s = strstr(v, "height="))) d->height = (uint32_t)atoi(s + 7);
	if (d->fd >= 0) {
		fcntl(d->fd, F_SETFL, fcntl(d->fd, F_GETFL) | O_NONBLOCK);
		fcntl(d->fd, F_SETFD, FD_CLOEXEC);
		logf_("input %u fd %d %ux%u", d->kind, d->fd, d->width, d->height);
		G.ndev++;
	}
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	uint32_t cid = 0;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
		if (!strncmp(a, "--android-display-service=", 26)) {
			const char *c = strstr(a, "cid:");
			cid = c ? (uint32_t)atoi(c + 4) : 0;
		} else if (!strncmp(a, "--gpu=", 6) || !strcmp(a, "--gpu")) {
			const char *g = a[5] == '=' ? a + 6 : v;
			const char *m = strstr(g, "windowed[");
			if (m) sscanf(m + 9, "%u,%u", &G.disp_w, &G.disp_h);
			if ((m = strstr(g, "dpi=["))) sscanf(m + 5, "%u", &G.dpi);
			if ((m = strstr(g, "refresh-rate="))) sscanf(m + 13, "%u", &G.hz);
		} else if (!strcmp(a, "--input") && i + 1 < argc) {
			parse_input(argv[++i]);
		} else if (!strncmp(a, "--input=", 8)) {
			parse_input(a + 8);
		} else if (!strcmp(a, "--rh-cid") && i + 1 < argc) {
			G.cid = (uint32_t)atoi(argv[++i]);
		}
	}
	if (!cid) {
		logf_("no --android-display-service=cid:N");
		return 1;
	}
	if (!G.cid) G.cid = cid;   /* the Debian instance has the VM's CID */
	logf_("display %ux%u dpi %u %u Hz, %d input devices, rh-display at vsock %u:%u", G.disp_w, G.disp_h, G.dpi,
	      G.hz, G.ndev, G.cid, G.port);
	start_io();
	if (register_display_service(cid)) return 1;
	/* Live as long as the stand-in (our parent) does. */
	for (;;) {
		if (getppid() == 1) break;
		sleep(1);
	}
	logf_("stand-in gone: exiting");
	return 0;
}

#else
/* ------------------------------------------------- AVD harness (JNI) */

#include <android/binder_parcel_jni.h>
#include <android/native_window_aidl.h>
#include <jni.h>

static int harness_dev(uint32_t kind, uint32_t w, uint32_t h)
{
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv)) return -1;
	struct indev *d = &G.dev[G.ndev++];
	memset(d, 0, sizeof *d);
	d->fd = sv[0];
	d->kind = kind, d->width = w, d->height = h;
	fcntl(sv[0], F_SETFL, O_NONBLOCK);
	return sv[1];
}

/* Java writes the Surface into a Parcel with writeTypedObject, exactly as the
 * Terminal's ICrosvmAndroidDisplayService proxy does; read it the way the
 * guest service does. Returns the input socket fds (touch, keyboard, mouse). */
JNIEXPORT jintArray JNICALL Java_dev_iml1s_googlebook_rehostgui_GuiActivity_nStart(JNIEnv *env, jclass cls,
										      jstring name)
{
	(void)cls;
	static bool started;
	static jint fds[3];
	if (!started) {
		const char *n = (*env)->GetStringUTFChars(env, name, NULL);
		G.unix_name = strdup(n);
		(*env)->ReleaseStringUTFChars(env, name, n);
		fds[0] = harness_dev(RHD_DEV_TOUCH, 0, 0);
		fds[1] = harness_dev(RHD_DEV_KEYBOARD, 0, 0);
		fds[2] = harness_dev(RHD_DEV_MOUSE, 0, 0);
		start_io();
		started = true;
	}
	jintArray a = (*env)->NewIntArray(env, 3);
	(*env)->SetIntArrayRegion(env, a, 0, 3, fds);
	return a;
}

JNIEXPORT jint JNICALL Java_dev_iml1s_googlebook_rehostgui_GuiActivity_nSetSurface(JNIEnv *env, jclass cls,
										    jobject parcel, jint w, jint h)
{
	(void)cls;
	if (!parcel) {
		set_window(NULL, false);
		return 0;
	}
	AParcel *p = AParcel_fromJavaParcel(env, parcel);
	int32_t nonnull = 0;
	ANativeWindow *win = NULL;
	binder_status_t r = AParcel_readInt32(p, &nonnull);
	if (r == STATUS_OK && nonnull) r = ANativeWindow_readFromParcel(p, &win);
	AParcel_delete(p);
	logf_("harness: Surface from parcel: status %d window %p", r, (void *)win);
	if (r != STATUS_OK || !win) return r ? r : -1;
	/* As virtmgr's --input multi-touch[width=1280,height=720]: the harness
	 * scales touches like the app (InputForwarder). */
	(void)w; (void)h;
	G.dev[0].width = 1280, G.dev[0].height = 720;
	set_window(win, false);
	return 0;
}
#endif
