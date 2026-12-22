#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# libmeminfo reads the GPU memory per process from this map and aborts its process (system_server) when it is missing.
# The map's program hangs on a tracepoint this kernel does not have; an empty map reads as "no GPU memory counted".
/usr/lib/gbos/bpfmap /sys/fs/bpf/map_gpuMem_gpu_mem_total_map 8 8 1024 2>&1 | while read l; do echo "$l" > /dev/kmsg; done
ls -l /sys/fs/bpf/map_gpuMem_gpu_mem_total_map 2>&1 | while read l; do echo "gbos-bpfmaps: $l" > /dev/kmsg; done
exit 0
