/* Rehost hardware keyboard (googlebook-rehost, rehost-term; guest switch ro.rh.term_hwkbd=1).
 *
 * Host-forwarded keys used to reach the guest as injected events from the virtual keyboard (device -1). The guest
 * then has no physical keyboard (Configuration.keyboard NOKEYS), so the first key makes Gboard show itself
 * (SHOW_SOFT_INPUT_FROM_IME) and the freeform window moves; under load that transition loses the following keys.
 * A Googlebook has a built-in keyboard; this gives the guest one: opening /dev/input/event9 (a placeholder file the
 * slot script creates only with the switch) connects a stream socket to the host app's abstract server
 * "dev.iml1s.googlebook.rehostboot.kbd" (sf_present_r12.cpp), which writes struct input_event records. The evdev
 * ioctls ('E', already trapped by the filter) get the answers of an external (USB) full keyboard. No server -> ENOSYS, the
 * ordinary open of the placeholder follows and EventHub drops it (its first ioctl fails). */
#include <stddef.h>
#include <stdint.h>
#include <linux/input.h>
#include "rhkbd.h"
#include "errno_neg.h"
#include "io.h"
#include "raw_sys.h"
#include "sysnr.h"
#include "tawc_string.h"
#include "tawc_uapi.h"
#include "usercopy.h"

#define AF_UNIX 1
#define SOCK_STREAM 1
#define SOCK_CLOEXEC 02000000
struct address { unsigned short family; char path[108]; };
static const char kname[] = "dev.iml1s.googlebook.rehostboot.kbd";
#define KADDR_LEN ((unsigned int)(offsetof(struct address, path) + sizeof(kname)))

static void kaddr(struct address *a)
{
    memset(a, 0, sizeof(*a));
    a->family = AF_UNIX;
    memcpy(a->path + 1, kname, sizeof(kname) - 1);  /* abstract: path[0] = 0 */
}

long tawcroot_rhkbd_open(int dirfd, const char *path, int flags)
{
    (void)dirfd;
    if (!tawc_streq(path, "/dev/input/event9")) return TAWC_ENOSYS;
    long fd = TAWC_RAW(TAWC_SYS_socket, AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, 0, 0, 0);
    if (fd < 0) return TAWC_ENOSYS;
    struct address addr;
    kaddr(&addr);
    if (TAWC_RAW(TAWC_SYS_connect, fd, (long)&addr, KADDR_LEN, 0, 0, 0) < 0) {
        tawc_close((int)fd);
        return TAWC_ENOSYS;
    }
    if (!(flags & O_CLOEXEC)) TAWC_RAW(TAWC_SYS_fcntl, fd, F_SETFD, 0, 0, 0, 0);
    if (flags & O_NONBLOCK) TAWC_RAW(TAWC_SYS_fcntl, fd, F_SETFL, O_NONBLOCK, 0, 0, 0);
    return fd;
}

static int is_kbd_fd(int fd)
{
    struct address addr, want;
    unsigned int length = sizeof(addr);
    memset(&addr, 0, sizeof(addr));
    if (TAWC_RAW(TAWC_SYS_getpeername, fd, (long)&addr, (long)&length, 0, 0, 0) != 0) return 0;
    if (length != KADDR_LEN || addr.family != AF_UNIX || addr.path[0]) return 0;
    kaddr(&want);
    return memcmp(addr.path, want.path, sizeof(kname)) == 0;
}

static void setbit(unsigned char *bits, unsigned int bit) { bits[bit / 8] |= (unsigned char)(1u << (bit % 8)); }

long tawcroot_rhkbd_ioctl(int fd, unsigned int command, long argument)
{
    if (_IOC_TYPE(command) != 'E' || !is_kbd_fd(fd)) return TAWC_ENOSYS;
    unsigned int nr = _IOC_NR(command), size = _IOC_SIZE(command), dir = _IOC_DIR(command);
    unsigned char data[96];
    unsigned int count = 0;
    memset(data, 0, sizeof(data));
    if (dir == _IOC_WRITE) {
        /* EVIOCSREP (EventHub turns kernel repeat off), EVIOCSCLOCKID, EVIOCGRAB, EVIOCSMASK: accepted. */
        if (nr == 0x03 || nr == 0xa0 || nr == 0x90 || nr == 0x93) return 0;
        return TAWC_EINVAL;
    }
    if (command == EVIOCGVERSION) { int v = EV_VERSION; memcpy(data, &v, 4); count = 4; }
    else if (command == EVIOCGID) {
        /* External (USB): the Googlebook desktop's DesktopInputDeviceController disables internal input devices
         * while the device state says the lid is closed (state 0, as the rehost reports; AVD 12-19). */
        struct input_id id = { BUS_USB, 0x18d1, 0x5248, 0x0001 };
        memcpy(data, &id, sizeof(id)); count = sizeof(id);
    } else if (command == EVIOCGREP) { unsigned int rep[2] = { 400, 33 }; memcpy(data, rep, 8); count = 8; }
    else if (nr == 0x06 || nr == 0x07) {           /* EVIOCGNAME / EVIOCGPHYS */
        const char *s = nr == 0x06 ? "Googlebook Rehost Keyboard" : "rehost/kbd0";
        count = (unsigned int)tawc_strlen(s) + 1; memcpy(data, s, count);
    } else if (nr == 0x08) return TAWC_ENOENT;     /* EVIOCGUNIQ: none (as the kernel answers) */
    else if (nr == 0x09 || nr == 0x18 || nr == 0x19 || nr == 0x1a || nr == 0x1b) {
        count = sizeof(data);                      /* PROP / KEY / LED / SND / SW state: all clear */
    } else if (nr >= 0x20 && nr < 0x40) {          /* EVIOCGBIT(type) */
        unsigned int type = nr - 0x20;
        if (type == 0) { setbit(data, EV_SYN); setbit(data, EV_KEY); setbit(data, EV_REP); }
        else if (type == EV_KEY) for (unsigned int k = KEY_ESC; k <= KEY_COMPOSE; k++) setbit(data, k);
        count = sizeof(data);
    } else if (command == EVIOCGEFFECTS) { int n = 0; memcpy(data, &n, 4); count = 4; }
    else if (nr >= 0x40 && nr < 0x80) return TAWC_EINVAL;  /* EVIOCGABS: no axes */
    else return TAWC_ENOTTY;
    if (count > size) count = size;
    long rv = tawc_copy_to_guest((void *)(uintptr_t)argument, data, count);
    if (rv < 0) return rv;
    /* The kernel returns the copied length for the string and bitmap queries, 0 for the struct ones. */
    return (nr >= 0x06 && nr <= 0x09) || (nr >= 0x18 && nr < 0x40) ? (long)count : 0;
}
