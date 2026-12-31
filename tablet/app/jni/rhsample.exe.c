// rhsample: where do the guest's threads wait? Samples /proc/*/task/*/stat and, for tasks in tracing stop (PRoot
// handling one of their system calls) or running, the system call number from /proc/.../syscall. Debug tool.
// Usage: librhsample.so [rounds] [interval_us]
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
struct ent { char key[48]; int n; };
static struct ent tab[4096]; static int ntab;
static void bump(const char *k) {
    for (int i = 0; i < ntab; i++) if (!strcmp(tab[i].key, k)) { tab[i].n++; return; }
    if (ntab < 4096) { snprintf(tab[ntab].key, sizeof tab[ntab].key, "%s", k); tab[ntab++].n = 1; }
}
static int rd(const char *p, char *b, int n) { int fd = open(p, O_RDONLY | O_CLOEXEC); if (fd < 0) return -1; int r = read(fd, b, n - 1); close(fd); if (r < 0) return -1; b[r] = 0; return r; }
static int cmp(const void *a, const void *b) { return ((const struct ent *)b)->n - ((const struct ent *)a)->n; }
int main(int argc, char **argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 500, us = argc > 2 ? atoi(argv[2]) : 2000; long total = 0;
    char p[128], b[512], k[64];
    for (int r = 0; r < rounds; r++) {
        DIR *d = opendir("/proc"); struct dirent *e;
        while (d && (e = readdir(d))) {
            if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
            snprintf(p, sizeof p, "/proc/%s/task", e->d_name); DIR *t = opendir(p); struct dirent *f;
            while (t && (f = readdir(t))) {
                if (f->d_name[0] < '1' || f->d_name[0] > '9') continue;
                snprintf(p, sizeof p, "/proc/%s/task/%s/stat", e->d_name, f->d_name);
                if (rd(p, b, sizeof b) < 0) continue;
                char *c = strrchr(b, ')'); if (!c || c[1] != ' ') continue; char st = c[2];
                if (st != 't' && st != 'R') continue;
                char *o = strchr(b, '('); char comm[20] = "?"; if (o && c > o) { int l = c - o - 1; if (l > 15) l = 15; memcpy(comm, o + 1, l); comm[l] = 0; }
                if (!strcmp(comm, "librhsample.so")) continue;
                snprintf(p, sizeof p, "/proc/%s/task/%s/syscall", e->d_name, f->d_name);
                char sc[64] = "-"; if (rd(p, sc, sizeof sc) > 0) { char *sp = strchr(sc, ' '); if (sp) *sp = 0; char *nl = strchr(sc, '\n'); if (nl) *nl = 0; }
                snprintf(k, sizeof k, "%c %s %s", st, sc, comm); bump(k);
                snprintf(k, sizeof k, "%c %s *", st, sc); bump(k); total++;
            }
            if (t) closedir(t);
        }
        if (d) closedir(d);
        usleep(us);
    }
    qsort(tab, ntab, sizeof tab[0], cmp);
    printf("samples %ld rounds %d\n", total, rounds);
    for (int i = 0; i < ntab && i < 60; i++) printf("%6d %s\n", tab[i].n, tab[i].key);
    return 0;
}
