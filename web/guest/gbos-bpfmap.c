// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// gbos-bpfmap PATH KEY VALUE ENTRIES : create an empty BPF hash map with these sizes and pin it at PATH (readable by
// everyone, writable by root). For a reader that treats a missing map as fatal while the program that would fill the map
// cannot load on this kernel (no tracepoints): the reader finds a map without entries, which means "nothing measured".
#include <errno.h>
#include <linux/bpf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

static long bpf(int cmd, union bpf_attr *a) { return syscall(__NR_bpf, cmd, a, sizeof *a); }

int main(int argc, char **argv) {
    if (argc != 5) return fprintf(stderr, "usage: gbos-bpfmap PATH KEY VALUE ENTRIES\n"), 2;
    if (access(argv[1], F_OK) == 0) return 0;
    union bpf_attr a;
    memset(&a, 0, sizeof a);
    a.map_type = BPF_MAP_TYPE_HASH;
    a.key_size = atoi(argv[2]);
    a.value_size = atoi(argv[3]);
    a.max_entries = atoi(argv[4]);
    int fd = bpf(BPF_MAP_CREATE, &a);
    if (fd < 0) return fprintf(stderr, "gbos-bpfmap: create: %s\n", strerror(errno)), 1;
    memset(&a, 0, sizeof a);
    a.pathname = (__u64)(unsigned long)argv[1];
    a.bpf_fd = fd;
    if (bpf(BPF_OBJ_PIN, &a) < 0) return fprintf(stderr, "gbos-bpfmap: pin %s: %s\n", argv[1], strerror(errno)), 1;
    chmod(argv[1], 0644);
    return 0;
}
