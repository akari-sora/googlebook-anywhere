#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/auxv.h>

/* tawcroot_slot_cfg.host_auxv for a caller with a libc: what the guest's loader
 * passes on from this process (CPU features, vDSO, page size). Without AT_CLKTCK
 * sysconf(_SC_CLK_TCK) is 0 in the guest, system_server divides by it and dies. */
static inline const uint64_t *tawcroot_slot_host_auxv(void)
{
	static const uint64_t types[] = {
		6 /* AT_PAGESZ */, 8 /* AT_FLAGS */, 16 /* AT_HWCAP */, 17 /* AT_CLKTCK */,
		26 /* AT_HWCAP2 */, 33 /* AT_SYSINFO_EHDR */, 51 /* AT_MINSIGSTKSZ */,
	};
	static uint64_t aux[2 * (sizeof types / sizeof *types) + 2];
	size_t n = 0;
	for (size_t i = 0; i < sizeof types / sizeof *types; i++) {
		aux[n++] = types[i];
		aux[n++] = getauxval(types[i]);
	}
	return aux;
}
