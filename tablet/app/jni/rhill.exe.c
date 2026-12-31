// rhill: run a program under ptrace and report SIGILL/SIGSEGV/SIGBUS: pc, instruction word, mapping. Debug tool.
// Usage: rhill CPUMASK_HEX PROGRAM ARGS...
#define _GNU_SOURCE
#include <errno.h>
#include <linux/elf.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>
int main(int argc, char **argv) {
    unsigned long m = strtoul(argv[1], NULL, 16); cpu_set_t cs; CPU_ZERO(&cs); for (int i = 0; i < 64; i++) if (m >> i & 1) CPU_SET(i, &cs);
    sched_setaffinity(0, sizeof cs, &cs);
    pid_t c = fork();
    if (!c) { if (getenv("RHILL_LDLP")) setenv("LD_LIBRARY_PATH", getenv("RHILL_LDLP"), 1); ptrace(PTRACE_TRACEME, 0, 0, 0); raise(SIGSTOP); execv(argv[2], &argv[2]); _exit(127); }
    int st; waitpid(c, &st, 0); ptrace(PTRACE_SETOPTIONS, c, 0, PTRACE_O_EXITKILL | PTRACE_O_TRACEFORK | PTRACE_O_TRACECLONE); ptrace(PTRACE_CONT, c, 0, 0);
    for (;;) {
        pid_t w = waitpid(-1, &st, __WALL); if (w < 0) break;
        if (WIFEXITED(st) || WIFSIGNALED(st)) { if (w == c) { printf("rhill: exit %d sig %d\n", WIFEXITED(st) ? WEXITSTATUS(st) : -1, WIFSIGNALED(st) ? WTERMSIG(st) : 0); break; } continue; }
        int sig = WSTOPSIG(st);
        if (sig == SIGILL || sig == SIGSEGV || sig == SIGBUS) {
            struct user_pt_regs r; struct iovec io = { &r, sizeof r }; ptrace(PTRACE_GETREGSET, w, (void *)NT_PRSTATUS, &io);
            long ins = ptrace(PTRACE_PEEKTEXT, w, (void *)r.pc, 0);
            char p[64], line[512]; snprintf(p, sizeof p, "/proc/%d/maps", w); FILE *f = fopen(p, "r"); char hit[512] = "?";
            while (f && fgets(line, sizeof line, f)) { unsigned long s, e, off; char perm[8]; if (sscanf(line, "%lx-%lx %7s %lx", &s, &e, perm, &off) == 4 && r.pc >= s && r.pc < e) { snprintf(hit, sizeof hit, "%s (+%#lx file off %#lx)", strchr(line, '/') ? strchr(line, '/') : line, r.pc - s, r.pc - s + off); } }
            if (f) fclose(f);
            unsigned cpu = 0; { char sp[64]; snprintf(sp, sizeof sp, "/proc/%d/stat", w); FILE *g = fopen(sp, "r"); if (g) { char b[1024]; if (fgets(b, sizeof b, g)) { char *q = strrchr(b, ')'); int fld = 2; for (; q && *q; q++) if (*q == ' ' && ++fld == 39) { cpu = atoi(q + 1); break; } } fclose(g); } }
            printf("rhill: pid %d sig %d pc %#llx insn %08x cpu %u in %s", w, sig, r.pc, (unsigned)ins, cpu, hit);
            ptrace(PTRACE_CONT, w, 0, (void *)(long)sig); continue;
        }
        ptrace(PTRACE_CONT, w, 0, (void *)(long)((sig == SIGSTOP || sig == SIGTRAP) ? 0 : sig));
    }
    return 0;
}
