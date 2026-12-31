// Force-included by build-boot.sh: the Note9 host is Android 10 (API 29) whose libc lacks some newer wrappers.
#pragma once
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <sys/syscall.h>
#include <unistd.h>
#include <sys/mman.h>
#if __ANDROID_API__ < 30
static inline int rh_memfd_create(const char *n, unsigned f) { return (int)syscall(__NR_memfd_create, n, f); }
#define memfd_create rh_memfd_create
#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 1U
#define MFD_ALLOW_SEALING 2U
#endif
#endif
