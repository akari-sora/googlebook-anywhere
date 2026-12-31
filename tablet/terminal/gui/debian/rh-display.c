// SPDX-License-Identifier: Apache-2.0
/*
 * rh-display: the Debian side of the Terminal's display on rehost (no VM).
 *
 * In the VM, weston drives virtio-gpu and crosvm copies the scanout into the
 * Surface the Terminal app hands to its display service. Here there is no
 * GPU device to drive, so weston from the image runs nested
 * (--backend=wayland) inside this small parent compositor. Its frames are
 * wl_shm buffers; their pool memfds go over the presenter connection (vsock,
 * SCM_RIGHTS) once, and every commit sends the buffer's location and damage.
 * The presenter (rhdisplay in the Android guest) copies the damaged rows into
 * the Surface and answers RHD_DONE, which releases the buffer and completes
 * the frame callbacks, so weston is paced by the real Surface. Input from
 * the app's --input sockets comes back as evdev events and becomes wl_seat
 * events for the focused surface.
 *
 * Globals: wl_compositor 4, wl_shm 1, wl_output 3, wl_seat 7, xdg_wm_base 3.
 * The most recently mapped toplevel is shown; it is told it is fullscreen at
 * the display size. Enough for weston's wayland backend and for a single
 * fullscreen client (kiosk). Not a general desktop compositor.
 *
 * usage: rh-display [--socket NAME] [--size WxH] [--port P]
 *   NAME in $XDG_RUNTIME_DIR (default rh-display-0); presenter on vsock P.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <linux/vm_sockets.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server.h>
#include <xkbcommon/xkbcommon.h>

#include "xdg-shell-server-protocol.h"
#include "../rhd_proto.h"

/* ---------------------------------------------------------------- state */

struct pool {
	struct wl_resource *res;
	int fd;
	uint64_t size;
	uint32_t id;
	uint64_t sent_size;  /* size the presenter last mapped, 0 = never sent */
	int refs;            /* pool resource + buffers */
};

struct buffer {
	struct wl_resource *res;
	struct pool *pool;
	uint64_t offset;
	int32_t width, height, stride;
	uint32_t format;
	uint32_t id;
	int busy;            /* in flight at the presenter */
};

struct surface {
	struct wl_resource *res;
	struct buffer *pending, *current;
	bool pending_attached;
	struct rhd_rect damage[RHD_MAX_RECTS];
	int ndamage;
	bool damage_all;
	struct wl_list pending_frames;   /* wl_resource links */
	struct wl_list current_frames;
	int32_t scale;
	/* xdg */
	struct wl_resource *xdg_surface, *toplevel;
	bool configured, mapped;
	uint32_t last_serial;
	struct wl_list link;             /* all surfaces */
	struct wl_list cursor_link;      /* unused */
	bool is_cursor;
	int32_t hot_x, hot_y;
};

struct client_seat {
	struct wl_resource *res;
	struct wl_list link;
};

static struct {
	struct wl_display *dpy;
	struct wl_event_loop *loop;
	struct wl_list surfaces;
	struct wl_list pointers, keyboards, touches;   /* wl_resource links */
	struct wl_list outputs;
	struct surface *main;     /* shown surface (a mapped toplevel) */
	struct surface *focus;    /* surface the seat's focus was sent to */
	struct surface *cursor;   /* pointer cursor surface */
	uint32_t next_pool, next_buffer, frame_seq;
	int32_t width, height, dpi, refresh;
	/* presenter */
	int lfd, pfd;
	struct wl_event_source *lsrc, *psrc, *idle_timer, *stat_timer;
	bool visible;
	unsigned char rbuf[sizeof(struct rhd_hdr) + RHD_MAX_PAYLOAD + 4096];
	size_t rlen;
	/* input */
	struct xkb_context *xkb;
	struct xkb_keymap *keymap;
	struct xkb_state *xkbs;
	char *keymap_str;
	size_t keymap_size;
	double px, py;            /* pointer, output pixels */
	uint32_t buttons;
	int touch_slot, touch_x[16], touch_y[16], touch_id[16], touch_down[16], touch_dirty[16];
	int tp_slot, tp_x[16], tp_y[16], tp_id[16], tp_lastx, tp_lasty, tp_active, tp_fingers, tp_tracking;
	int rel_x, rel_y, wheel, hwheel;
	uint32_t mods_dep, mods_lat, mods_lock, group;
	/* stats */
	uint64_t frames, done, bytes_damage, stat_ticks;
	double t_stat;
} S;

static int verbose;
static void logf_(const char *fmt, ...)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	va_list ap;
	va_start(ap, fmt);
	fprintf(stderr, "%ld.%03ld rh-display: ", (long)ts.tv_sec, ts.tv_nsec / 1000000);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}

static uint64_t now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
static uint32_t now_ms(void) { return (uint32_t)(now_ns() / 1000000ull); }

static void res_unlink(struct wl_resource *r) { wl_list_remove(wl_resource_get_link(r)); }

/* ------------------------------------------------------------ presenter */

static void presenter_close(void);

static int send_msg(uint32_t type, const void *a, size_t alen, const void *b, size_t blen, int fd)
{
	if (S.pfd < 0) return -1;
	struct rhd_hdr h = { type, (uint32_t)(alen + blen) };
	struct iovec iov[3] = { { &h, sizeof h }, { (void *)a, alen }, { (void *)b, blen } };
	union { struct cmsghdr c; char b[CMSG_SPACE(sizeof(int))]; } u;
	struct msghdr m = { .msg_iov = iov, .msg_iovlen = 3 };
	if (fd >= 0) {
		memset(&u, 0, sizeof u);
		m.msg_control = u.b;
		m.msg_controllen = sizeof u.b;
		struct cmsghdr *c = CMSG_FIRSTHDR(&m);
		c->cmsg_level = SOL_SOCKET;
		c->cmsg_type = SCM_RIGHTS;
		c->cmsg_len = CMSG_LEN(sizeof(int));
		memcpy(CMSG_DATA(c), &fd, sizeof fd);
	}
	size_t total = sizeof h + alen + blen;
	ssize_t n = sendmsg(S.pfd, &m, MSG_NOSIGNAL);
	if (n < 0) {
		logf_("presenter send: %s", strerror(errno));
		presenter_close();
		return -1;
	}
	/* Short write on a stream: finish without the fd (it went with byte 0). */
	size_t done = (size_t)n;
	while (done < total) {
		size_t skip = done;
		int i = 0;
		while (i < 3 && skip >= iov[i].iov_len) skip -= iov[i++].iov_len;
		struct pollfd p = { S.pfd, POLLOUT, 0 };
		poll(&p, 1, 1000);
		ssize_t k = send(S.pfd, (char *)iov[i].iov_base + skip, iov[i].iov_len - skip, MSG_NOSIGNAL);
		if (k <= 0 && errno != EAGAIN && errno != EINTR) {
			presenter_close();
			return -1;
		}
		if (k > 0) done += (size_t)k;
	}
	return 0;
}

static void complete_frames(struct surface *s, uint32_t ms)
{
	struct wl_resource *cb, *tmp;
	wl_resource_for_each_safe(cb, tmp, &s->current_frames) {
		wl_callback_send_done(cb, ms);
		wl_resource_destroy(cb);
	}
}

static void buffer_done(struct buffer *b)
{
	if (!b || !b->busy) return;
	b->busy = 0;
	if (b->res) wl_buffer_send_release(b->res);
}

/* Release whatever the presenter holds (it went away or a newer frame won). */
static void release_all_busy(void)
{
	struct surface *s;
	wl_list_for_each(s, &S.surfaces, link) {
		if (s->current && s->current->busy) buffer_done(s->current);
	}
}

static void send_size_to_toplevel(struct surface *s);

static void handle_presenter_msg(const struct rhd_hdr *h, const unsigned char *p);

static int presenter_readable(int fd, uint32_t mask, void *data)
{
	(void)data;
	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
		presenter_close();
		return 0;
	}
	ssize_t n = recv(fd, S.rbuf + S.rlen, sizeof S.rbuf - S.rlen, MSG_DONTWAIT);
	if (n <= 0) {
		if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
		presenter_close();
		return 0;
	}
	S.rlen += (size_t)n;
	size_t off = 0;
	while (S.rlen - off >= sizeof(struct rhd_hdr)) {
		struct rhd_hdr h;
		memcpy(&h, S.rbuf + off, sizeof h);
		if (h.len > RHD_MAX_PAYLOAD) {
			logf_("presenter: bad length %u", h.len);
			presenter_close();
			return 0;
		}
		if (S.rlen - off < sizeof h + h.len) break;
		handle_presenter_msg(&h, S.rbuf + off + sizeof h);
		if (S.pfd < 0) return 0;
		off += sizeof h + h.len;
	}
	memmove(S.rbuf, S.rbuf + off, S.rlen - off);
	S.rlen -= off;
	return 0;
}

static void presenter_close(void)
{
	if (S.pfd < 0) return;
	logf_("presenter gone");
	wl_event_source_remove(S.psrc);
	S.psrc = NULL;
	close(S.pfd);
	S.pfd = -1;
	S.visible = false;
	S.rlen = 0;
	struct surface *s;
	wl_list_for_each(s, &S.surfaces, link) {
		if (s->current && s->current->pool) s->current->pool->sent_size = 0;
	}
	/* Pools must be sent again to the next presenter. */
	release_all_busy();
}

static void resend_pools_reset(void);

static int presenter_accept(int fd, uint32_t mask, void *data)
{
	(void)mask;
	(void)data;
	int c = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
	if (c < 0) return 0;
	if (S.pfd >= 0) {
		logf_("new presenter replaces the old one");
		presenter_close();
	}
	S.pfd = c;
	S.rlen = 0;
	resend_pools_reset();
	S.psrc = wl_event_loop_add_fd(S.loop, c, WL_EVENT_READABLE, presenter_readable, NULL);
	logf_("presenter connected");
	return 0;
}

/* -------------------------------------------------------------- shm */

static struct wl_list all_pools_dummy;
#define MAXPOOLS 256
static struct pool *pools[MAXPOOLS];

static void resend_pools_reset(void)
{
	for (int i = 0; i < MAXPOOLS; i++)
		if (pools[i]) pools[i]->sent_size = 0;
}

static void pool_unref(struct pool *p)
{
	if (--p->refs > 0) return;
	struct rhd_pool m = { .pool = p->id, .size = p->size };
	if (p->sent_size) send_msg(RHD_POOL_GONE, &m, sizeof m, NULL, 0, -1);
	for (int i = 0; i < MAXPOOLS; i++)
		if (pools[i] == p) pools[i] = NULL;
	close(p->fd);
	free(p);
}

static void buffer_destroy_res(struct wl_resource *r)
{
	struct buffer *b = wl_resource_get_user_data(r);
	struct surface *s;
	wl_list_for_each(s, &S.surfaces, link) {
		if (s->pending == b) s->pending = NULL;
		if (s->current == b) s->current = NULL;
	}
	pool_unref(b->pool);
	free(b);
}

static void buffer_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_buffer_interface buffer_impl = { .destroy = buffer_destroy };

static void pool_create_buffer(struct wl_client *client, struct wl_resource *res, uint32_t id, int32_t offset,
			       int32_t width, int32_t height, int32_t stride, uint32_t format)
{
	struct pool *p = wl_resource_get_user_data(res);
	if (format != WL_SHM_FORMAT_ARGB8888 && format != WL_SHM_FORMAT_XRGB8888) {
		wl_resource_post_error(res, WL_SHM_ERROR_INVALID_FORMAT, "format %u", format);
		return;
	}
	if (width <= 0 || height <= 0 || stride < width * 4 || offset < 0 ||
	    (uint64_t)offset + (uint64_t)stride * (uint64_t)height > p->size) {
		wl_resource_post_error(res, WL_SHM_ERROR_INVALID_STRIDE, "bad buffer geometry");
		return;
	}
	struct buffer *b = calloc(1, sizeof *b);
	b->res = wl_resource_create(client, &wl_buffer_interface, 1, id);
	b->pool = p;
	p->refs++;
	b->offset = (uint64_t)offset;
	b->width = width;
	b->height = height;
	b->stride = stride;
	b->format = format;
	b->id = ++S.next_buffer;
	wl_resource_set_implementation(b->res, &buffer_impl, b, buffer_destroy_res);
}

static void pool_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void pool_resize(struct wl_client *c, struct wl_resource *r, int32_t size)
{
	(void)c;
	struct pool *p = wl_resource_get_user_data(r);
	if (size < (int64_t)p->size) {
		wl_resource_post_error(r, WL_SHM_ERROR_INVALID_FD, "shrinking pool");
		return;
	}
	p->size = (uint64_t)size;
}
static const struct wl_shm_pool_interface pool_impl = { pool_create_buffer, pool_destroy, pool_resize };

static void pool_res_destroy(struct wl_resource *r)
{
	struct pool *p = wl_resource_get_user_data(r);
	p->res = NULL;
	pool_unref(p);
}

static void shm_create_pool(struct wl_client *client, struct wl_resource *res, uint32_t id, int32_t fd, int32_t size)
{
	if (size <= 0) {
		wl_resource_post_error(res, WL_SHM_ERROR_INVALID_STRIDE, "bad pool size");
		close(fd);
		return;
	}
	struct pool *p = calloc(1, sizeof *p);
	p->fd = fd;
	p->size = (uint64_t)size;
	p->id = ++S.next_pool;
	p->refs = 1;
	for (int i = 0; i < MAXPOOLS; i++)
		if (!pools[i]) {
			pools[i] = p;
			break;
		}
	p->res = wl_resource_create(client, &wl_shm_pool_interface, wl_resource_get_version(res), id);
	wl_resource_set_implementation(p->res, &pool_impl, p, pool_res_destroy);
}

static const struct wl_shm_interface shm_impl = { .create_pool = shm_create_pool };

static void bind_shm(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	(void)data;
	struct wl_resource *r = wl_resource_create(client, &wl_shm_interface, version > 1 ? 1 : version, id);
	wl_resource_set_implementation(r, &shm_impl, NULL, NULL);
	wl_shm_send_format(r, WL_SHM_FORMAT_ARGB8888);
	wl_shm_send_format(r, WL_SHM_FORMAT_XRGB8888);
}

/* ------------------------------------------------------------- output */

static void send_output(struct wl_resource *r)
{
	int mm_w = S.dpi > 0 ? (int)(S.width * 25.4 / S.dpi) : 0, mm_h = S.dpi > 0 ? (int)(S.height * 25.4 / S.dpi) : 0;
	wl_output_send_geometry(r, 0, 0, mm_w, mm_h, WL_OUTPUT_SUBPIXEL_UNKNOWN, "rehost", "Terminal display",
				WL_OUTPUT_TRANSFORM_NORMAL);
	wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED, S.width, S.height,
			    S.refresh * 1000);
	if (wl_resource_get_version(r) >= 2) {
		wl_output_send_scale(r, 1);
		wl_output_send_done(r);
	}
}

static void output_release(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_output_interface output_impl = { .release = output_release };

static void bind_output(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	(void)data;
	struct wl_resource *r = wl_resource_create(client, &wl_output_interface, version > 3 ? 3 : version, id);
	wl_resource_set_implementation(r, &output_impl, NULL, NULL);
	wl_resource_set_destructor(r, res_unlink);
	wl_list_insert(&S.outputs, wl_resource_get_link(r));
	send_output(r);
}

/* ------------------------------------------------------------ surfaces */

static void region_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void region_add(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h)
{ (void)c; (void)r; (void)x; (void)y; (void)w; (void)h; }
static const struct wl_region_interface region_impl = { region_destroy, region_add, region_add };

static void add_damage(struct surface *s, int32_t x, int32_t y, int32_t w, int32_t h)
{
	if (s->damage_all) return;
	if (s->ndamage == RHD_MAX_RECTS) {
		s->damage_all = true;
		return;
	}
	s->damage[s->ndamage++] = (struct rhd_rect){ x, y, w, h };
}

static void surf_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void surf_attach(struct wl_client *c, struct wl_resource *r, struct wl_resource *buf, int32_t x, int32_t y)
{
	(void)c; (void)x; (void)y;
	struct surface *s = wl_resource_get_user_data(r);
	s->pending = buf ? wl_resource_get_user_data(buf) : NULL;
	s->pending_attached = true;
}
static void surf_damage(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h)
{
	(void)c;
	struct surface *s = wl_resource_get_user_data(r);
	int sc = s->scale > 0 ? s->scale : 1;
	add_damage(s, x * sc, y * sc, w * sc, h * sc);
}
static void surf_damage_buffer(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h)
{
	(void)c;
	add_damage(wl_resource_get_user_data(r), x, y, w, h);
}
static void frame_res_destroy(struct wl_resource *r) { wl_list_remove(wl_resource_get_link(r)); }
static void surf_frame(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	struct surface *s = wl_resource_get_user_data(r);
	struct wl_resource *cb = wl_resource_create(c, &wl_callback_interface, 1, id);
	wl_resource_set_implementation(cb, NULL, NULL, frame_res_destroy);
	wl_list_insert(s->pending_frames.prev, wl_resource_get_link(cb));
}
static void surf_set_region(struct wl_client *c, struct wl_resource *r, struct wl_resource *reg)
{ (void)c; (void)r; (void)reg; }
static void surf_set_transform(struct wl_client *c, struct wl_resource *r, int32_t t) { (void)c; (void)r; (void)t; }
static void surf_set_scale(struct wl_client *c, struct wl_resource *r, int32_t sc)
{
	(void)c;
	((struct surface *)wl_resource_get_user_data(r))->scale = sc;
}
static void surf_offset(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y) { (void)c; (void)r; (void)x; (void)y; }

static void send_cursor(struct surface *s);
static void present(struct surface *s);
static void focus_surface(struct surface *s);

static void surf_commit(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	struct surface *s = wl_resource_get_user_data(r);
	/* Frame callbacks move to current; a still-busy buffer keeps the older ones pending until DONE. */
	wl_list_insert_list(s->current_frames.prev, &s->pending_frames);
	wl_list_init(&s->pending_frames);
	if (s->pending_attached) {
		if (s->current && s->current != s->pending && s->current->busy) {
			/* The presenter has not taken the previous frame yet; it is
			 * superseded (the presenter copies the newest one). */
			buffer_done(s->current);
		}
		s->current = s->pending;
		s->pending = NULL;
		s->pending_attached = false;
	}
	if (s->is_cursor) {
		send_cursor(s);
		if (s->current && !s->current->busy) wl_buffer_send_release(s->current->res);
		complete_frames(s, now_ms());
		s->ndamage = 0;
		s->damage_all = false;
		return;
	}
	if (s->toplevel && !s->mapped && s->current && s->configured) {
		s->mapped = true;
		S.main = s;
		logf_("toplevel mapped %dx%d", s->current->width, s->current->height);
		focus_surface(s);
	}
	if (s == S.main && s->current) present(s);
	else if (s->current) {
		/* Not shown: release at once so the client is never stuck. */
		wl_buffer_send_release(s->current->res);
		complete_frames(s, now_ms());
	} else {
		complete_frames(s, now_ms());
	}
	s->ndamage = 0;
	s->damage_all = false;
}

static const struct wl_surface_interface surface_impl = {
	.destroy = surf_destroy, .attach = surf_attach, .damage = surf_damage, .frame = surf_frame,
	.set_opaque_region = surf_set_region, .set_input_region = surf_set_region, .commit = surf_commit,
	.set_buffer_transform = surf_set_transform, .set_buffer_scale = surf_set_scale,
	.damage_buffer = surf_damage_buffer, .offset = surf_offset,
};

static void surface_res_destroy(struct wl_resource *r)
{
	struct surface *s = wl_resource_get_user_data(r);
	struct wl_resource *cb, *tmp;
	wl_resource_for_each_safe(cb, tmp, &s->pending_frames) wl_resource_destroy(cb);
	wl_resource_for_each_safe(cb, tmp, &s->current_frames) wl_resource_destroy(cb);
	if (S.main == s) {
		S.main = NULL;
		/* Fall back to another mapped toplevel, newest first. */
		struct surface *o;
		wl_list_for_each(o, &S.surfaces, link)
			if (o != s && o->mapped) S.main = o;
	}
	if (S.focus == s) S.focus = NULL;
	if (S.cursor == s) S.cursor = NULL;
	wl_list_remove(&s->link);
	free(s);
	if (S.main) focus_surface(S.main);
}

static void comp_create_surface(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct surface *s = calloc(1, sizeof *s);
	s->res = wl_resource_create(client, &wl_surface_interface, wl_resource_get_version(res), id);
	s->scale = 1;
	wl_list_init(&s->pending_frames);
	wl_list_init(&s->current_frames);
	wl_list_insert(S.surfaces.prev, &s->link);
	wl_resource_set_implementation(s->res, &surface_impl, s, surface_res_destroy);
}
static void comp_create_region(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(client, &wl_region_interface, wl_resource_get_version(res), id);
	wl_resource_set_implementation(r, &region_impl, NULL, NULL);
}
static const struct wl_compositor_interface compositor_impl = { comp_create_surface, comp_create_region };

static void bind_compositor(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	(void)data;
	struct wl_resource *r = wl_resource_create(client, &wl_compositor_interface, version > 5 ? 5 : version, id);
	wl_resource_set_implementation(r, &compositor_impl, NULL, NULL);
}

/* Hand the committed buffer of the shown surface to the presenter. */
static void present(struct surface *s)
{
	struct buffer *b = s->current;
	if (S.pfd < 0 || !S.visible) {
		/* Nobody is looking: release now, pace the client at 10 Hz. */
		wl_buffer_send_release(b->res);
		if (!wl_event_source_timer_update(S.idle_timer, 100)) {}
		return;
	}
	struct pool *p = b->pool;
	if (p->sent_size != p->size) {
		struct rhd_pool m = { .pool = p->id, .size = p->size };
		if (send_msg(RHD_POOL, &m, sizeof m, NULL, 0, p->fd)) goto fail;
		p->sent_size = p->size;
	}
	struct rhd_frame f = {
		.buffer = b->id, .pool = p->id, .offset = b->offset, .width = (uint32_t)b->width,
		.height = (uint32_t)b->height, .stride = (uint32_t)b->stride,
		.format = b->format == WL_SHM_FORMAT_ARGB8888 ? RHD_FMT_ARGB8888 : RHD_FMT_XRGB8888,
		.nrect = s->damage_all ? 0 : (uint32_t)s->ndamage, .seq = ++S.frame_seq, .commit_ns = now_ns(),
	};
	if (s->ndamage == 0) f.nrect = 0;
	uint64_t area = 0;
	for (uint32_t i = 0; i < f.nrect; i++) area += (uint64_t)s->damage[i].w * (uint64_t)s->damage[i].h * 4;
	S.bytes_damage += f.nrect ? area : (uint64_t)b->height * (uint64_t)b->stride;
	b->busy = 1;
	if (send_msg(RHD_FRAME, &f, sizeof f, s->damage, f.nrect * sizeof(struct rhd_rect), -1)) goto fail;
	S.frames++;
	return;
fail:
	b->busy = 0;
	wl_buffer_send_release(b->res);
	complete_frames(s, now_ms());
}

/* Pacing when no presenter shows the surface. */
static int idle_tick(void *data)
{
	(void)data;
	struct surface *s;
	wl_list_for_each(s, &S.surfaces, link) complete_frames(s, now_ms());
	return 0;
}

static void send_cursor(struct surface *s)
{
	if (S.cursor != s) return;
	struct buffer *b = s->current;
	struct rhd_cursor c = { 0, 0, s->hot_x, s->hot_y };
	if (!b || b->width > 64 || b->height > 64) {
		send_msg(RHD_CURSOR, &c, sizeof c, NULL, 0, -1);
		return;
	}
	void *m = mmap(NULL, b->pool->size, PROT_READ, MAP_SHARED, b->pool->fd, 0);
	if (m == MAP_FAILED) return;
	uint32_t px[64 * 64];
	for (int y = 0; y < b->height; y++)
		memcpy(px + y * b->width, (char *)m + b->offset + (uint64_t)y * (uint64_t)b->stride, (size_t)b->width * 4);
	munmap(m, b->pool->size);
	c.width = (uint32_t)b->width;
	c.height = (uint32_t)b->height;
	send_msg(RHD_CURSOR, &c, sizeof c, px, (size_t)b->width * (size_t)b->height * 4, -1);
}

/* ---------------------------------------------------------------- xdg */

static void positioner_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void pos_noop_ii(struct wl_client *c, struct wl_resource *r, int32_t a, int32_t b) { (void)c; (void)r; (void)a; (void)b; }
static void pos_noop_iiii(struct wl_client *c, struct wl_resource *r, int32_t a, int32_t b, int32_t d, int32_t e)
{ (void)c; (void)r; (void)a; (void)b; (void)d; (void)e; }
static void pos_noop_u(struct wl_client *c, struct wl_resource *r, uint32_t a) { (void)c; (void)r; (void)a; }
static void pos_noop(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static const struct xdg_positioner_interface positioner_impl = {
	.destroy = positioner_destroy, .set_size = pos_noop_ii, .set_anchor_rect = pos_noop_iiii,
	.set_anchor = pos_noop_u, .set_gravity = pos_noop_u, .set_constraint_adjustment = pos_noop_u,
	.set_offset = pos_noop_ii, .set_reactive = pos_noop, .set_parent_size = pos_noop_ii,
	.set_parent_configure = pos_noop_u,
};

static void send_size_to_toplevel(struct surface *s)
{
	if (!s->toplevel) return;
	struct wl_array states;
	wl_array_init(&states);
	uint32_t *st = wl_array_add(&states, sizeof(uint32_t) * 2);
	st[0] = XDG_TOPLEVEL_STATE_FULLSCREEN;
	st[1] = XDG_TOPLEVEL_STATE_ACTIVATED;
	xdg_toplevel_send_configure(s->toplevel, S.width, S.height, &states);
	wl_array_release(&states);
	s->last_serial = wl_display_next_serial(S.dpy);
	xdg_surface_send_configure(s->xdg_surface, s->last_serial);
}

static void toplevel_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void tl_noop_r(struct wl_client *c, struct wl_resource *r, struct wl_resource *o) { (void)c; (void)r; (void)o; }
static void tl_title(struct wl_client *c, struct wl_resource *r, const char *t)
{
	(void)c; (void)r;
	if (verbose) logf_("toplevel title %s", t);
}
static void tl_menu(struct wl_client *c, struct wl_resource *r, struct wl_resource *seat, uint32_t serial, int32_t x, int32_t y)
{ (void)c; (void)r; (void)seat; (void)serial; (void)x; (void)y; }
static void tl_move(struct wl_client *c, struct wl_resource *r, struct wl_resource *seat, uint32_t serial)
{ (void)c; (void)r; (void)seat; (void)serial; }
static void tl_resize(struct wl_client *c, struct wl_resource *r, struct wl_resource *seat, uint32_t serial, uint32_t e)
{ (void)c; (void)r; (void)seat; (void)serial; (void)e; }
static void tl_noop(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void tl_fullscreen(struct wl_client *c, struct wl_resource *r, struct wl_resource *o)
{
	(void)c; (void)o;
	struct surface *s = wl_resource_get_user_data(r);
	if (s) send_size_to_toplevel(s);
}
static const struct xdg_toplevel_interface toplevel_impl = {
	.destroy = toplevel_destroy, .set_parent = tl_noop_r, .set_title = tl_title, .set_app_id = tl_title,
	.show_window_menu = tl_menu, .move = tl_move, .resize = tl_resize, .set_max_size = pos_noop_ii,
	.set_min_size = pos_noop_ii, .set_maximized = tl_noop, .unset_maximized = tl_noop,
	.set_fullscreen = tl_fullscreen, .unset_fullscreen = tl_noop, .set_minimized = tl_noop,
};

static void toplevel_res_destroy(struct wl_resource *r)
{
	struct surface *s = wl_resource_get_user_data(r);
	if (!s) return;
	s->toplevel = NULL;
	s->mapped = false;
	if (S.main == s) S.main = NULL;
}

static void xs_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void popup_grab(struct wl_client *c, struct wl_resource *r, struct wl_resource *seat, uint32_t serial)
{ (void)c; (void)r; (void)seat; (void)serial; }
static void popup_reposition(struct wl_client *c, struct wl_resource *r, struct wl_resource *pos, uint32_t token)
{ (void)c; (void)r; (void)pos; (void)token; }
static const struct xdg_popup_interface popup_impl = { .destroy = xs_destroy, .grab = popup_grab, .reposition = popup_reposition };
static void xs_get_toplevel(struct wl_client *client, struct wl_resource *r, uint32_t id)
{
	struct surface *s = wl_resource_get_user_data(r);
	s->toplevel = wl_resource_create(client, &xdg_toplevel_interface, wl_resource_get_version(r), id);
	wl_resource_set_implementation(s->toplevel, &toplevel_impl, s, toplevel_res_destroy);
	send_size_to_toplevel(s);
}
static void xs_get_popup(struct wl_client *client, struct wl_resource *r, uint32_t id, struct wl_resource *parent,
			 struct wl_resource *pos)
{
	(void)parent; (void)pos;
	/* No popups on this single-surface display: dismiss at once. */
	struct wl_resource *p = wl_resource_create(client, &xdg_popup_interface, wl_resource_get_version(r), id);
	wl_resource_set_implementation(p, &popup_impl, NULL, NULL);
	xdg_popup_send_popup_done(p);
}
static void xs_geometry(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h)
{ (void)c; (void)r; (void)x; (void)y; (void)w; (void)h; }
static void xs_ack(struct wl_client *c, struct wl_resource *r, uint32_t serial)
{
	(void)c; (void)serial;
	struct surface *s = wl_resource_get_user_data(r);
	s->configured = true;
}
static const struct xdg_surface_interface xdg_surface_impl = {
	xs_destroy, xs_get_toplevel, xs_get_popup, xs_geometry, xs_ack,
};
static void xdg_surface_res_destroy(struct wl_resource *r)
{
	struct surface *s = wl_resource_get_user_data(r);
	if (s) s->xdg_surface = NULL;
}

static void wm_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void wm_create_positioner(struct wl_client *client, struct wl_resource *r, uint32_t id)
{
	struct wl_resource *p = wl_resource_create(client, &xdg_positioner_interface, wl_resource_get_version(r), id);
	wl_resource_set_implementation(p, &positioner_impl, NULL, NULL);
}
static void wm_get_xdg_surface(struct wl_client *client, struct wl_resource *r, uint32_t id, struct wl_resource *surf)
{
	struct surface *s = wl_resource_get_user_data(surf);
	s->xdg_surface = wl_resource_create(client, &xdg_surface_interface, wl_resource_get_version(r), id);
	wl_resource_set_implementation(s->xdg_surface, &xdg_surface_impl, s, xdg_surface_res_destroy);
}
static void wm_pong(struct wl_client *c, struct wl_resource *r, uint32_t serial) { (void)c; (void)r; (void)serial; }
static const struct xdg_wm_base_interface wm_impl = { wm_destroy, wm_create_positioner, wm_get_xdg_surface, wm_pong };

static void bind_wm(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	(void)data;
	struct wl_resource *r = wl_resource_create(client, &xdg_wm_base_interface, version > 3 ? 3 : version, id);
	wl_resource_set_implementation(r, &wm_impl, NULL, NULL);
}

/* ---------------------------------------------------------------- seat */

static void ptr_set_cursor(struct wl_client *c, struct wl_resource *r, uint32_t serial, struct wl_resource *surf,
			   int32_t hx, int32_t hy)
{
	(void)c; (void)r; (void)serial;
	struct surface *s = surf ? wl_resource_get_user_data(surf) : NULL;
	if (S.cursor && S.cursor != s) S.cursor->is_cursor = false;
	S.cursor = s;
	if (s) {
		s->is_cursor = true;
		s->hot_x = hx;
		s->hot_y = hy;
		send_cursor(s);
	} else {
		struct rhd_cursor cur = { 0 };
		send_msg(RHD_CURSOR, &cur, sizeof cur, NULL, 0, -1);
	}
}
static void ptr_release(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_pointer_interface pointer_impl = { ptr_set_cursor, ptr_release };
static void kb_release(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_keyboard_interface keyboard_impl = { kb_release };
static void touch_release(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_touch_interface touch_impl = { touch_release };

static bool same_client(struct wl_resource *a, struct surface *s)
{
	return s && wl_resource_get_client(a) == wl_resource_get_client(s->res);
}

static void send_keymap(struct wl_resource *k)
{
	int fd = memfd_create("rh-keymap", MFD_CLOEXEC);
	if (fd < 0) return;
	if (write(fd, S.keymap_str, S.keymap_size) != (ssize_t)S.keymap_size) {
		close(fd);
		return;
	}
	wl_keyboard_send_keymap(k, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t)S.keymap_size);
	close(fd);
	if (wl_resource_get_version(k) >= 4) wl_keyboard_send_repeat_info(k, 25, 400);
}

static void enter_one_pointer(struct wl_resource *p, struct surface *s)
{
	wl_pointer_send_enter(p, wl_display_next_serial(S.dpy), s->res, wl_fixed_from_double(S.px),
			      wl_fixed_from_double(S.py));
	if (wl_resource_get_version(p) >= 5) wl_pointer_send_frame(p);
}

static void enter_one_keyboard(struct wl_resource *k, struct surface *s)
{
	struct wl_array keys;
	wl_array_init(&keys);
	wl_keyboard_send_enter(k, wl_display_next_serial(S.dpy), s->res, &keys);
	wl_array_release(&keys);
	wl_keyboard_send_modifiers(k, wl_display_next_serial(S.dpy), S.mods_dep, S.mods_lat, S.mods_lock, S.group);
}

static void focus_surface(struct surface *s)
{
	if (S.focus == s) return;
	struct wl_resource *r;
	if (S.focus) {
		wl_resource_for_each(r, &S.pointers) if (same_client(r, S.focus)) {
			wl_pointer_send_leave(r, wl_display_next_serial(S.dpy), S.focus->res);
			if (wl_resource_get_version(r) >= 5) wl_pointer_send_frame(r);
		}
		wl_resource_for_each(r, &S.keyboards) if (same_client(r, S.focus))
			wl_keyboard_send_leave(r, wl_display_next_serial(S.dpy), S.focus->res);
	}
	S.focus = s;
	if (!s) return;
	wl_resource_for_each(r, &S.pointers) if (same_client(r, s)) enter_one_pointer(r, s);
	wl_resource_for_each(r, &S.keyboards) if (same_client(r, s)) enter_one_keyboard(r, s);
}

static void seat_get_pointer(struct wl_client *client, struct wl_resource *seat, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(client, &wl_pointer_interface, wl_resource_get_version(seat), id);
	wl_resource_set_implementation(r, &pointer_impl, NULL, res_unlink);
	wl_list_insert(&S.pointers, wl_resource_get_link(r));
	if (same_client(r, S.focus)) enter_one_pointer(r, S.focus);
}
static void seat_get_keyboard(struct wl_client *client, struct wl_resource *seat, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(client, &wl_keyboard_interface, wl_resource_get_version(seat), id);
	wl_resource_set_implementation(r, &keyboard_impl, NULL, res_unlink);
	wl_list_insert(&S.keyboards, wl_resource_get_link(r));
	send_keymap(r);
	if (same_client(r, S.focus)) enter_one_keyboard(r, S.focus);
}
static void seat_get_touch(struct wl_client *client, struct wl_resource *seat, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(client, &wl_touch_interface, wl_resource_get_version(seat), id);
	wl_resource_set_implementation(r, &touch_impl, NULL, res_unlink);
	wl_list_insert(&S.touches, wl_resource_get_link(r));
}
static void seat_release(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_seat_interface seat_impl = { seat_get_pointer, seat_get_keyboard, seat_get_touch, seat_release };

static void bind_seat(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	(void)data;
	struct wl_resource *r = wl_resource_create(client, &wl_seat_interface, version > 7 ? 7 : version, id);
	wl_resource_set_implementation(r, &seat_impl, NULL, NULL);
	wl_seat_send_capabilities(r, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD | WL_SEAT_CAPABILITY_TOUCH);
	if (version >= 2) wl_seat_send_name(r, "rehost");
}

/* ---------------------------------------------------------------- input */

static void pointer_motion(void)
{
	if (S.px < 0) S.px = 0;
	if (S.py < 0) S.py = 0;
	if (S.px > S.width - 1) S.px = S.width - 1;
	if (S.py > S.height - 1) S.py = S.height - 1;
	struct wl_resource *r;
	uint32_t t = now_ms();
	wl_resource_for_each(r, &S.pointers) if (same_client(r, S.focus)) {
		wl_pointer_send_motion(r, t, wl_fixed_from_double(S.px), wl_fixed_from_double(S.py));
		if (wl_resource_get_version(r) >= 5) wl_pointer_send_frame(r);
	}
	struct rhd_cursor_pos cp = { (int32_t)S.px, (int32_t)S.py };
	send_msg(RHD_CURSOR_POS, &cp, sizeof cp, NULL, 0, -1);
}

static void pointer_button(uint32_t code, int pressed)
{
	struct wl_resource *r;
	uint32_t t = now_ms();
	wl_resource_for_each(r, &S.pointers) if (same_client(r, S.focus)) {
		wl_pointer_send_button(r, wl_display_next_serial(S.dpy), t, code,
				       pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
		if (wl_resource_get_version(r) >= 5) wl_pointer_send_frame(r);
	}
}

static void pointer_axis(uint32_t axis, int steps)
{
	struct wl_resource *r;
	uint32_t t = now_ms();
	wl_resource_for_each(r, &S.pointers) if (same_client(r, S.focus)) {
		if (wl_resource_get_version(r) >= 8) wl_pointer_send_axis_value120(r, axis, steps * 120);
		else if (wl_resource_get_version(r) >= 5) wl_pointer_send_axis_discrete(r, axis, steps);
		wl_pointer_send_axis(r, t, axis, wl_fixed_from_int(steps * 10));
		if (wl_resource_get_version(r) >= 5) wl_pointer_send_frame(r);
	}
}

static void keyboard_key(uint32_t code, int value)
{
	if (!code) {   /* the app forwards KeyEvent.getScanCode(); injected keys may carry none */
		static unsigned dropped;
		if (dropped++ % 50 == 0) logf_("key without a scancode dropped (%u so far)", dropped);
		return;
	}
	if (value == 2) return;   /* autorepeat: the client repeats */
	xkb_state_update_key(S.xkbs, code + 8, value ? XKB_KEY_DOWN : XKB_KEY_UP);
	uint32_t dep = xkb_state_serialize_mods(S.xkbs, XKB_STATE_MODS_DEPRESSED);
	uint32_t lat = xkb_state_serialize_mods(S.xkbs, XKB_STATE_MODS_LATCHED);
	uint32_t lck = xkb_state_serialize_mods(S.xkbs, XKB_STATE_MODS_LOCKED);
	uint32_t grp = xkb_state_serialize_layout(S.xkbs, XKB_STATE_LAYOUT_EFFECTIVE);
	bool mods_changed = dep != S.mods_dep || lat != S.mods_lat || lck != S.mods_lock || grp != S.group;
	S.mods_dep = dep, S.mods_lat = lat, S.mods_lock = lck, S.group = grp;
	struct wl_resource *r;
	uint32_t t = now_ms();
	wl_resource_for_each(r, &S.keyboards) if (same_client(r, S.focus)) {
		wl_keyboard_send_key(r, wl_display_next_serial(S.dpy), t, code,
				     value ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
		if (mods_changed) wl_keyboard_send_modifiers(r, wl_display_next_serial(S.dpy), dep, lat, lck, grp);
	}
}

static void touch_frame(const struct rhd_input *in)
{
	struct wl_resource *r;
	uint32_t t = now_ms();
	/* VirtualMachine.sendMultiTouchEvent scales x and y by the same factor,
	 * displayConfig.width / view.width: the device range is width x
	 * (view height * that factor), not the --input height. One factor. */
	double sx = in->width ? (double)S.width / in->width : 1, sy = sx;
	for (int i = 0; i < 16; i++) {
		if (!S.touch_dirty[i]) continue;
		S.touch_dirty[i] = 0;
		wl_fixed_t x = wl_fixed_from_double(S.touch_x[i] * sx), y = wl_fixed_from_double(S.touch_y[i] * sy);
		wl_resource_for_each(r, &S.touches) if (same_client(r, S.focus)) {
			if (S.touch_down[i] == 1)
				wl_touch_send_down(r, wl_display_next_serial(S.dpy), t, S.focus->res, i, x, y);
			else if (S.touch_down[i] == 2)
				wl_touch_send_motion(r, t, i, x, y);
			else
				wl_touch_send_up(r, wl_display_next_serial(S.dpy), t, i);
		}
		if (S.touch_down[i] == 1) S.touch_down[i] = 2;
		else if (S.touch_down[i] == 3) S.touch_down[i] = 0;
	}
	wl_resource_for_each(r, &S.touches) if (same_client(r, S.focus)) wl_touch_send_frame(r);
}

static void handle_input(const struct rhd_input *in, const struct rhd_ev *ev)
{
	for (uint32_t i = 0; i < in->count; i++) {
		const struct rhd_ev *e = &ev[i];
		switch (in->dev) {
		case RHD_DEV_KEYBOARD:
			if (e->type == EV_KEY) keyboard_key(e->code, e->value);
			break;
		case RHD_DEV_MOUSE:
			if (e->type == EV_REL) {
				if (e->code == REL_X) S.rel_x += e->value;
				else if (e->code == REL_Y) S.rel_y += e->value;
				else if (e->code == REL_WHEEL) S.wheel += e->value;
				else if (e->code == REL_HWHEEL) S.hwheel += e->value;
			} else if (e->type == EV_KEY && e->code >= BTN_LEFT && e->code <= BTN_TASK) {
				pointer_button(e->code, e->value);
			} else if (e->type == EV_SYN) {
				if (S.rel_x || S.rel_y) {
					S.px += S.rel_x;
					S.py += S.rel_y;
					S.rel_x = S.rel_y = 0;
					pointer_motion();
				}
				if (S.wheel) pointer_axis(WL_POINTER_AXIS_VERTICAL_SCROLL, -S.wheel), S.wheel = 0;
				if (S.hwheel) pointer_axis(WL_POINTER_AXIS_HORIZONTAL_SCROLL, S.hwheel), S.hwheel = 0;
			}
			break;
		case RHD_DEV_TOUCH:
			if (e->type == EV_ABS && e->code == ABS_MT_SLOT) {
				S.touch_slot = e->value >= 0 && e->value < 16 ? e->value : 0;
			} else if (e->type == EV_ABS && e->code == ABS_MT_TRACKING_ID) {
				int sl = S.touch_slot;
				if (e->value >= 0) S.touch_down[sl] = 1, S.touch_id[sl] = e->value;
				else if (S.touch_down[sl]) S.touch_down[sl] = 3;
				S.touch_dirty[sl] = 1;
			} else if (e->type == EV_ABS && e->code == ABS_MT_POSITION_X) {
				S.touch_x[S.touch_slot] = e->value, S.touch_dirty[S.touch_slot] = 1;
			} else if (e->type == EV_ABS && e->code == ABS_MT_POSITION_Y) {
				S.touch_y[S.touch_slot] = e->value, S.touch_dirty[S.touch_slot] = 1;
			} else if (e->type == EV_SYN) {
				touch_frame(in);
			}
			break;
		case RHD_DEV_TRACKPAD:
			/* One finger moves the pointer (relative), the pad click is a
			 * button, two fingers scroll (40 pad units per step). */
			if (e->type == EV_ABS && e->code == ABS_MT_SLOT) {
				S.tp_slot = e->value >= 0 && e->value < 16 ? e->value : 0;
			} else if (e->type == EV_ABS && e->code == ABS_MT_TRACKING_ID) {
				S.tp_id[S.tp_slot] = e->value;
			} else if (e->type == EV_ABS && e->code == ABS_MT_POSITION_X) {
				S.tp_x[S.tp_slot] = e->value;
			} else if (e->type == EV_ABS && e->code == ABS_MT_POSITION_Y) {
				S.tp_y[S.tp_slot] = e->value;
			} else if (e->type == EV_KEY && (e->code == BTN_LEFT || e->code == BTN_RIGHT)) {
				pointer_button(e->code, e->value);
			} else if (e->type == EV_SYN) {
				int n = 0, first = -1;
				for (int k = 0; k < 16; k++)
					if (S.tp_id[k] >= 0) n++, first = first < 0 ? k : first;
				if (n && S.tp_tracking && n == S.tp_fingers) {
					int dx = S.tp_x[first] - S.tp_lastx, dy = S.tp_y[first] - S.tp_lasty;
					if (n == 1) {
						double k = in->width ? (double)S.width / in->width * 1.5 : 1;
						S.px += dx * k;
						S.py += dy * k;
						pointer_motion();
					} else {
						S.tp_active += dy;
						int steps = S.tp_active / 40;
						if (steps) pointer_axis(WL_POINTER_AXIS_VERTICAL_SCROLL, -steps), S.tp_active -= steps * 40;
					}
				}
				if (!n || n != S.tp_fingers) S.tp_active = 0;
				S.tp_tracking = n > 0, S.tp_fingers = n;
				if (first >= 0) S.tp_lastx = S.tp_x[first], S.tp_lasty = S.tp_y[first];
			}
			break;
		}
	}
}

static void apply_size(uint32_t w, uint32_t h, uint32_t dpi, uint32_t hz)
{
	if (!w || !h) return;
	bool changed = (int32_t)w != S.width || (int32_t)h != S.height;
	S.width = (int32_t)w;
	S.height = (int32_t)h;
	if (dpi) S.dpi = (int32_t)dpi;
	if (hz) S.refresh = (int32_t)hz;
	if (!changed) return;
	logf_("display size %ux%u dpi %d", w, h, S.dpi);
	struct wl_resource *r;
	wl_resource_for_each(r, &S.outputs) send_output(r);
	struct surface *s;
	wl_list_for_each(s, &S.surfaces, link) if (s->toplevel) send_size_to_toplevel(s);
}

static void handle_presenter_msg(const struct rhd_hdr *h, const unsigned char *p)
{
	switch (h->type) {
	case RHD_HELLO:
	case RHD_RESIZE: {
		struct rhd_size sz = { 0 };
		memcpy(&sz, p, h->len < sizeof sz ? h->len : sizeof sz);
		apply_size(sz.width, sz.height, sz.dpi, sz.refresh_hz);
		if (h->type == RHD_HELLO) {
			S.visible = true;
			/* Show the current picture right away. */
			if (S.main && S.main->current) {
				S.main->damage_all = true;
				present(S.main);
			}
		}
		break;
	}
	case RHD_VISIBLE: {
		struct rhd_visible v = { 0 };
		memcpy(&v, p, h->len < sizeof v ? h->len : sizeof v);
		S.visible = v.visible != 0;
		if (!S.visible) release_all_busy();
		else if (S.main && S.main->current) {
			S.main->damage_all = true;
			present(S.main);
		}
		break;
	}
	case RHD_INPUT: {
		struct rhd_input in;
		if (h->len < sizeof in) break;
		memcpy(&in, p, sizeof in);
		if (in.count > RHD_MAX_EVENTS || sizeof in + in.count * sizeof(struct rhd_ev) > h->len) break;
		struct rhd_ev ev[RHD_MAX_EVENTS];
		memcpy(ev, p + sizeof in, in.count * sizeof(struct rhd_ev));
		handle_input(&in, ev);
		break;
	}
	case RHD_DONE: {
		struct rhd_done d;
		if (h->len < sizeof d) break;
		memcpy(&d, p, sizeof d);
		S.done++;
		struct surface *s;
		wl_list_for_each(s, &S.surfaces, link) {
			if (s->current && s->current->id == d.buffer) {
				buffer_done(s->current);
				complete_frames(s, (uint32_t)(d.post_ns / 1000000ull));
			}
		}
		break;
	}
	default:
		logf_("presenter: unknown message %u", h->type);
	}
	wl_display_flush_clients(S.dpy);
}

/* ---------------------------------------------------------------- main */

static int listen_presenter(unsigned port)
{
	int l = socket(AF_VSOCK, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_vm a = { .svm_family = AF_VSOCK, .svm_cid = VMADDR_CID_ANY, .svm_port = port };
	if (l >= 0 && bind(l, (struct sockaddr *)&a, sizeof a) == 0 && listen(l, 4) == 0) return l;
	logf_("vsock port %u: %s", port, strerror(errno));
	if (l >= 0) close(l);
	return -1;
}

static int on_dump(int sig, void *data);

static int stats_tick(void *data)
{
	(void)data;
	if (access("/tmp/rh-display.dump", F_OK) == 0) {
		unlink("/tmp/rh-display.dump");
		on_dump(0, NULL);
	}
	S.stat_ticks++;
	if (S.stat_ticks % 5) {
		wl_event_source_timer_update(S.stat_timer, 1000);
		return 0;
	}
	if (S.frames)
		logf_("5 s: %llu frames sent, %llu posted, %.1f MB damage, presenter %s", (unsigned long long)S.frames,
		      (unsigned long long)S.done, S.bytes_damage / 1e6, S.pfd >= 0 ? (S.visible ? "visible" : "hidden") : "none");
	S.frames = S.done = S.bytes_damage = 0;
	wl_event_source_timer_update(S.stat_timer, 1000);
	return 0;
}

/* A crash report for the session log (gdb cannot attach under tawcroot). */
static void on_crash(int sig)
{
	void *pc[48];
	int n = backtrace(pc, 48);
	char b[64];
	int k = snprintf(b, sizeof b, "rh-display: signal %d, backtrace:\n", sig);
	(void)!write(2, b, (size_t)k);
	backtrace_symbols_fd(pc, n, 2);
	signal(sig, SIG_DFL);
	raise(sig);
}

/* Write the shown buffer to /tmp/rh-display-frame.ppm when /tmp/rh-display.dump
 * exists (diagnostics; checked every second, signals are unreliable under tawcroot). */
static int on_dump(int sig, void *data)
{
	(void)sig; (void)data;
	struct buffer *b = S.main ? S.main->current : NULL;
	if (!b) return 0;
	void *m = mmap(NULL, b->pool->size, PROT_READ, MAP_SHARED, b->pool->fd, 0);
	if (m == MAP_FAILED) return 0;
	FILE *f = fopen("/tmp/rh-display-frame.ppm", "w");
	if (f) {
		fprintf(f, "P6\n%d %d\n255\n", b->width, b->height);
		for (int y = 0; y < b->height; y++) {
			const uint8_t *row = (const uint8_t *)m + b->offset + (uint64_t)y * (uint64_t)b->stride;
			for (int x = 0; x < b->width; x++) {
				uint8_t rgb[3] = { row[x * 4 + 2], row[x * 4 + 1], row[x * 4] };
				fwrite(rgb, 1, 3, f);
			}
		}
		fclose(f);
		logf_("frame %dx%d written to /tmp/rh-display-frame.ppm", b->width, b->height);
	}
	munmap(m, b->pool->size);
	return 0;
}

static int on_signal(int sig, void *data)
{
	(void)data;
	logf_("signal %d: exiting", sig);
	wl_display_terminate(S.dpy);
	return 0;
}

int main(int argc, char **argv)
{
	const char *sock = "rh-display-0";
	unsigned port = RHD_PORT;
	S.width = 1280, S.height = 720, S.dpi = 160, S.refresh = 60;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--socket") && i + 1 < argc) sock = argv[++i];
		else if (!strcmp(argv[i], "--port") && i + 1 < argc) port = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &S.width, &S.height);
		else if (!strcmp(argv[i], "-v")) verbose = 1;
		else {
			fprintf(stderr, "usage: rh-display [--socket NAME] [--size WxH] [--port P] [-v]\n");
			return 2;
		}
	}
	signal(SIGPIPE, SIG_IGN);
	signal(SIGSEGV, on_crash);
	signal(SIGBUS, on_crash);
	signal(SIGABRT, on_crash);
	S.pfd = -1;
	wl_list_init(&S.surfaces);
	wl_list_init(&S.pointers);
	wl_list_init(&S.keyboards);
	wl_list_init(&S.touches);
	wl_list_init(&S.outputs);
	(void)all_pools_dummy;
	for (int i = 0; i < 16; i++) S.tp_id[i] = -1;

	S.xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_rule_names names = { .rules = "evdev", .model = "pc105", .layout = getenv("RHD_XKB_LAYOUT") ? getenv("RHD_XKB_LAYOUT") : "us" };
	S.keymap = S.xkb ? xkb_keymap_new_from_names(S.xkb, &names, XKB_KEYMAP_COMPILE_NO_FLAGS) : NULL;
	if (!S.keymap) {
		logf_("no xkb keymap (xkb-data installed?)");
		return 1;
	}
	S.xkbs = xkb_state_new(S.keymap);
	S.keymap_str = xkb_keymap_get_as_string(S.keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
	S.keymap_size = strlen(S.keymap_str) + 1;

	S.dpy = wl_display_create();
	S.loop = wl_display_get_event_loop(S.dpy);
	if (wl_display_add_socket(S.dpy, sock)) {
		logf_("wayland socket %s: %s (XDG_RUNTIME_DIR set?)", sock, strerror(errno));
		return 1;
	}
	wl_global_create(S.dpy, &wl_compositor_interface, 5, NULL, bind_compositor);
	wl_global_create(S.dpy, &wl_shm_interface, 1, NULL, bind_shm);
	wl_global_create(S.dpy, &wl_output_interface, 3, NULL, bind_output);
	wl_global_create(S.dpy, &wl_seat_interface, 7, NULL, bind_seat);
	wl_global_create(S.dpy, &xdg_wm_base_interface, 3, NULL, bind_wm);

	S.lfd = listen_presenter(port);
	if (S.lfd < 0) return 1;
	S.lsrc = wl_event_loop_add_fd(S.loop, S.lfd, WL_EVENT_READABLE, presenter_accept, NULL);
	S.idle_timer = wl_event_loop_add_timer(S.loop, idle_tick, NULL);
	S.stat_timer = wl_event_loop_add_timer(S.loop, stats_tick, NULL);
	wl_event_source_timer_update(S.stat_timer, 1000);
	wl_event_loop_add_signal(S.loop, SIGTERM, on_signal, NULL);
	wl_event_loop_add_signal(S.loop, SIGINT, on_signal, NULL);
	logf_("wayland socket %s, presenter on vsock port %u, %dx%d", sock, port, S.width, S.height);
	/* Readiness for the starter script. */
	if (getenv("RHD_READY_FD")) {
		int fd = atoi(getenv("RHD_READY_FD"));
		(void)!write(fd, "ready\n", 6);
		close(fd);
	}
	wl_display_run(S.dpy);
	wl_display_destroy_clients(S.dpy);
	wl_display_destroy(S.dpy);
	return 0;
}
