/* posix_spawn children (CLONE_VM|CLONE_VFORK with a new stack) under the
 * static runtime on aarch64. See src/vfork.c. */

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <ucontext.h>

#include "arch.h"

/* Clone handler for flags with CLONE_VM and CLONE_VFORK, not CLONE_THREAD.
 * Returns the clone result to the parent; the child resumes the guest
 * through the trap's own frame. */
long tawcroot_vfork_spawn(const tawcroot_syscall_args *a, ucontext_t *uc);

/* For the exec handler, right before its real execve: in a child started by
 * tawcroot_vfork_spawn, hand mappings that must survive until the execve
 * (they hold its argv/envp) to the parent, which unmaps them once the child
 * has exec'd; the child's mm is the parent's, so nothing else would. A no-op
 * anywhere else. tawcroot_vfork_defer_cancel: the execve failed and the
 * caller unmaps them itself. */
void tawcroot_vfork_defer_unmap(uintptr_t addr, size_t len);
void tawcroot_vfork_defer_cancel(void);
