// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// file-cache.c: what of a file is in the computer's memory, and how to put it out, without root and without touching other programs' files. macOS.
//   cc -O2 -o file-cache web/bench/file-cache.c
//   file-cache drop PATH...        puts these files (of a folder: all in it) out of the file cache; prints how much of them was in it before and after
//   file-cache held DIR BYTES...   of the files in DIR that have exactly one of these lengths: how many, their size on the disk, how much of them is in memory
#include <fcntl.h>
#include <fts.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
static size_t pg, files, disk, was, is;
static size_t in_memory(void *p, size_t n) {
	size_t k = (n + pg - 1) / pg, c = 0; char *v = malloc(k); if (!v || mincore(p, n, v)) { perror("mincore"); exit(1); }
	for (size_t i = 0; i < k; i++) c += v[i] & 1; free(v); return c * pg;
}
int main(int n, char **a) {
	int drop = n > 2 && !strcmp(a[1], "drop"); if (!drop && !(n > 3 && !strcmp(a[1], "held"))) return fprintf(stderr, "file-cache drop PATH... | held DIR BYTES...\n"), 2;
	pg = getpagesize(); char *one[] = { a[2], 0 }; FTS *f = fts_open(drop ? a + 2 : one, FTS_PHYSICAL | FTS_NOCHDIR, 0); FTSENT *e;
	while (f && (e = fts_read(f))) {
		size_t s = e->fts_info == FTS_F ? e->fts_statp->st_size : 0; int want = drop; for (int i = 3; !drop && i < n; i++) want |= strtoull(a[i], 0, 10) == s; if (!s || !want) continue;
		int d = open(e->fts_accpath, O_RDONLY); if (d < 0) { perror(e->fts_path); return 1; } void *p = mmap(0, s, PROT_READ, MAP_SHARED, d, 0); if (p == MAP_FAILED) { perror(e->fts_path); return 1; }
		files++; disk += e->fts_statp->st_blocks * 512; was += in_memory(p, s); if (drop) { fsync(d); msync(p, s, MS_INVALIDATE); is += in_memory(p, s); } munmap(p, s); close(d);
	}
	if (drop) printf("%zu files, in memory before %zu bytes, after %zu bytes\n", files, was, is); else printf("%zu %zu %zu\n", files, disk, was);
	return 0;
}
