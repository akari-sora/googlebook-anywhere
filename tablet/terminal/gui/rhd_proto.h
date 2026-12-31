// SPDX-License-Identifier: Apache-2.0
/*
 * Wire format between the Android-side presenter (rhdisplay: the crosvm
 * stand-in's display service, or the AVD harness) and the Debian-side display
 * server (rh-display, the parent Wayland compositor that weston runs nested
 * in). One SOCK_STREAM connection: AF_VSOCK to (instance CID, RHD_PORT) from
 * inside a tawcroot instance, or the emulation's abstract name from outside.
 *
 * Every message is a struct rhd_hdr followed by `len` payload bytes. File
 * descriptors (SCM_RIGHTS) ride on the sendmsg that carries the header; the
 * reader takes exactly sizeof(struct rhd_hdr) first, so they arrive with it.
 * Little-endian, both ends are arm64.
 */
#ifndef RHD_PROTO_H
#define RHD_PROTO_H
#include <stdint.h>

#define RHD_PORT 7690u
#define RHD_VERSION 1u

enum rhd_type {
	/* presenter -> server */
	RHD_HELLO = 1,      /* struct rhd_size: the Surface's buffer size */
	RHD_RESIZE = 2,     /* struct rhd_size */
	RHD_INPUT = 3,      /* struct rhd_input + count * struct rhd_ev */
	RHD_DONE = 4,       /* struct rhd_done: frame copied and posted, buffer free */
	RHD_VISIBLE = 5,    /* struct rhd_visible: a Surface is attached (1) or gone (0) */
	/* server -> presenter */
	RHD_POOL = 16,      /* struct rhd_pool, fd: the client's wl_shm pool memfd */
	RHD_POOL_GONE = 17, /* struct rhd_pool */
	RHD_FRAME = 18,     /* struct rhd_frame + nrect * struct rhd_rect */
	RHD_CURSOR = 19,    /* struct rhd_cursor + w*h*4 bytes ARGB (w == 0: hide) */
	RHD_CURSOR_POS = 20,/* struct rhd_cursor_pos */
};

struct rhd_hdr {
	uint32_t type;
	uint32_t len;
};

struct rhd_size {
	uint32_t version;
	uint32_t width, height;   /* buffer pixels */
	uint32_t dpi, refresh_hz;
};

/* Device kinds, as virtmgr hands them to crosvm (--input KIND[path=...]). */
enum rhd_dev { RHD_DEV_TOUCH = 1, RHD_DEV_KEYBOARD = 2, RHD_DEV_MOUSE = 3, RHD_DEV_TRACKPAD = 4 };

/* One virtio_input_event, as android.system.virtualmachine.VirtualMachine
 * writes it into the --input sockets: evdev type, code, value. */
struct rhd_ev {
	uint16_t type, code;
	int32_t value;
};

struct rhd_input {
	uint32_t dev;     /* enum rhd_dev */
	uint32_t count;   /* struct rhd_ev that follow */
	uint32_t width, height;   /* the device's absolute range (touch, trackpad), 0 if relative */
};

struct rhd_done {
	uint32_t buffer;  /* rhd_frame.buffer */
	uint32_t pad;
	uint64_t post_ns; /* CLOCK_MONOTONIC after ANativeWindow_unlockAndPost */
};

struct rhd_visible {
	uint32_t visible;
};

struct rhd_pool {
	uint32_t pool;
	uint32_t pad;
	uint64_t size;
};

/* wl_shm formats (DRM fourcc values for everything except these two). */
#define RHD_FMT_ARGB8888 0u
#define RHD_FMT_XRGB8888 1u

struct rhd_rect {
	int32_t x, y, w, h;
};

struct rhd_frame {
	uint32_t buffer;  /* wl_buffer id, echoed in RHD_DONE */
	uint32_t pool;
	uint64_t offset;
	uint32_t width, height, stride, format;
	uint32_t nrect;   /* damage in buffer coordinates; 0 = whole buffer */
	uint32_t seq;
	uint64_t commit_ns; /* CLOCK_MONOTONIC when the client committed */
};

struct rhd_cursor {
	uint32_t width, height;
	int32_t hot_x, hot_y;
};

struct rhd_cursor_pos {
	int32_t x, y;     /* pointer position in buffer pixels (hotspot not applied) */
};

#define RHD_MAX_RECTS 32
#define RHD_MAX_EVENTS 128
#define RHD_MAX_PAYLOAD (64 * 64 * 4 + 64)

#endif
