/* Rehost-specific syscall compatibility kept outside upstream modules. */
#pragma once

#include <stddef.h>
#include <stdint.h>

void tawcroot_rehost_register(void);

/* Give the raw-syscall stub's page an anonymous copy at the same address,
 * so that no file stands behind the pc of a call that the guard lets
 * through. The guard looks at the range, this at the caller; both are
 * on in every guest, and neither can be left out. Called before the
 * guest runs; children inherit the page.
 *
 * If the page cannot be made, this logs one line with the failed step and
 * exits with 87. Going on is no option: with the library's own page the
 * kernel can crash, and without the call the guest reads old data where
 * MADV_DONTNEED promised zeros. */
void tawcroot_svc_page_setup(void);

/* Host-kernel compatibility used both before the filter is installed and
 * from the trapped guest path. */
long tawcroot_rehost_madvise(void *address, size_t length, int advice);

/* Apply MADV_WIPEONFORK semantics after a trapped non-CLONE_VM clone. */
void tawcroot_rehost_fork_child(void);

/* The guest dynamic linker's load range in this process ([0,0) for a
 * static guest), recorded by the loader at every exec. madv_fast keeps
 * the /proc/self/maps scan for MADV_DONTNEED issued from it: the linker's
 * padding release is the call that the guard is there for. */
void tawcroot_rehost_set_linker(uintptr_t base, uintptr_t span);
