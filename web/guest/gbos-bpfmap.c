// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// gbos-bpfmap PATH KEY VALUE ENTRIES : create an empty BPF hash map with these sizes and pin it at PATH (readable by
// everyone, writable by root). For a reader that treats a missing map as fatal while the program that would fill the map
// cannot load on this kernel (no tracepoints): the reader finds a map without entries, which means "nothing measured".
#include <errno.h>
#include <fcntl.h>
#include <linux/bpf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

static int say(const char *what, const char *path, int bad) {
    char l[256];
    int n = snprintf(l, sizeof l, "gbos-bpfmap: %s %s%s%s\n", what, path, bad ? ": " : "", bad ? strerror(errno) : ""), fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    return (fd < 0 || write(fd, l, n) != n) | bad;
}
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
    if (fd < 0) return say("create", argv[1], 1);
    memset(&a, 0, sizeof a);
    a.pathname = (__u64)(unsigned long)argv[1];
    a.bpf_fd = fd;
    if (bpf(BPF_OBJ_PIN, &a) < 0) return say("pin", argv[1], 1);
    if (chmod(argv[1], 0644)) return say("chmod", argv[1], 1);
    return say("empty map at", argv[1], 0);
}
