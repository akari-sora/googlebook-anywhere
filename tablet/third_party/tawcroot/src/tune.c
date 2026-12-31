/* See include/tune.h. */

#include <stddef.h>
#include <stdint.h>
#include <fcntl.h>

#include "io.h"
#include "raw_sys.h"
#include "tune.h"

uint32_t tawcroot_tune = TAWC_TUNE_DEFAULT;
uint32_t tawcroot_tune_fp_min = 64;

static int word_is(const char *w, size_t n, const char *name)
{
	size_t k = 0;
	for (; name[k]; k++)
		if (k >= n || w[k] != name[k]) return 0;
	return k == n;
}

static void apply(const char *w, size_t n)
{
	static const struct { const char *name; uint32_t bit; } names[] = {
		{ "slot_gate",  TAWC_TUNE_SLOT_GATE },
		{ "ioctl_gate", TAWC_TUNE_IOCTL_GATE },
		{ "madv_gate",  TAWC_TUNE_MADV_GATE },
		{ "madv_fast",  TAWC_TUNE_MADV_FAST },
		{ "fastpath",   TAWC_TUNE_FASTPATH },
		{ "prctl_gate", TAWC_TUNE_PRCTL_GATE },
		{ "sendto_gate", TAWC_TUNE_SENDTO_GATE },
		{ "vfork_stack", TAWC_TUNE_VFORK_STACK },
		{ "fwmark_v2", TAWC_TUNE_FWMARK_V2 },
		{ "sigmask",    TAWC_TUNE_SIGMASK },
		{ "apps_ro",    TAWC_TUNE_APPS_RO },
		{ "owners_gone", TAWC_TUNE_OWNERS_GONE },
		{ "link_copy",  TAWC_TUNE_LINK_COPY },
		{ "user_dirs",  TAWC_TUNE_USER_DIRS },
		{ "fd_delete",  TAWC_TUNE_FD_DELETE },
	};
	if (n > 5 && word_is(w, 5, "tawc.")) { w += 5; n -= 5; }
	size_t key = 0;
	while (key < n && w[key] != '=') key++;
	unsigned long val = 1;
	if (key < n) {
		val = 0;
		for (size_t i = key + 1; i < n && w[i] >= '0' && w[i] <= '9'; i++)
			val = val * 10 + (unsigned long)(w[i] - '0');
	}
	if (word_is(w, key, "fp_min")) {
		if (val >= 1 && val <= 1000000) tawcroot_tune_fp_min = (uint32_t)val;
		return;
	}
	for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
		if (!word_is(w, key, names[i].name)) continue;
		if (val) tawcroot_tune |= names[i].bit;
		else tawcroot_tune &= ~names[i].bit;
	}
}

void tawcroot_tune_load(const char *store_host_path)
{
	tawcroot_tune = TAWC_TUNE_DEFAULT;
	tawcroot_tune_fp_min = 64;
	if (!store_host_path || store_host_path[0] != '/') return;
	/* Init-only (one thread): static keeps the frame under the cap. */
	static char path[1024];
	static char buf[512];
	size_t pos = 0;
	if (tawc_str_append(path, sizeof path, &pos, store_host_path) ||
	    tawc_str_append(path, sizeof path, &pos, "-tune"))
		return;
	long fd = tawc_openat(AT_FDCWD, path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW, 0);
	if (fd < 0) return;
	long got = tawc_read((int)fd, buf, sizeof buf - 1);
	tawc_close((int)fd);
	if (got <= 0) return;
	size_t len = (size_t)got, i = 0;
	while (i < len) {
		while (i < len && (buf[i] == ' ' || buf[i] == '\n' || buf[i] == '\t' ||
				   buf[i] == '\r' || buf[i] == ','))
			i++;
		size_t start = i;
		while (i < len && buf[i] != ' ' && buf[i] != '\n' && buf[i] != '\t' &&
		       buf[i] != '\r' && buf[i] != ',')
			i++;
		if (i > start && buf[start] != '#') apply(buf + start, i - start);
	}
}
