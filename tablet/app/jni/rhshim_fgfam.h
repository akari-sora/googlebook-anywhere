// ro.rh.sched_fg_family: the broker (tools/tab/probe-r12/zygote_broker.cpp) writes the pids of the front
// app's children, one per line, to the guest's /data/rh/fg-family; the task-profile shim (rhshim_cg.c) asks
// fgfam_has() before it moves a process to the background. Header-only so the host test runs it as is.
#pragma once

static inline int fgfam_has(const char *buf, int pid) {
    if (!buf || pid <= 0) return 0;
    const char *s = buf;
    while (*s) {
        while (*s && (*s < '0' || *s > '9')) s++;
        long v = 0;
        int digits = 0;
        while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; digits++; }
        if (digits && v == pid) return 1;
    }
    return 0;
}
