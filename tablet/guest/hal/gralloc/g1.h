// g1.h: minimal loader for a host gralloc1 module (here: the Note9's ARM gralloc1, gralloc.exynos9810.so) from a
// guest process. Used by both the allocator service and the stable-C mapper (mapper.rehost.so).
#pragma once
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#ifndef RH_HAVE_NATIVE_HANDLE
typedef struct native_handle { int version, numFds, numInts; int data[0]; } native_handle_t;
typedef const native_handle_t *buffer_handle_t;
#endif
struct hw_module_t; struct hw_device_t;
typedef struct { int (*open)(const struct hw_module_t *, const char *, struct hw_device_t **); } rh_hw_module_methods_t;
typedef struct hw_module_t { uint32_t tag; uint16_t module_api_version, hal_api_version; const char *id, *name, *author; rh_hw_module_methods_t *methods; void *dso; uint64_t reserved[25]; } rh_hw_module_t;
typedef struct hw_device_t { uint32_t tag, version; rh_hw_module_t *module; uint64_t reserved[12]; int (*close)(struct hw_device_t *); } rh_hw_device_t;
typedef struct rh_g1_device { rh_hw_device_t common; void (*getCapabilities)(struct rh_g1_device *, uint32_t *, int32_t *); void *(*getFunction)(struct rh_g1_device *, int32_t); } rh_g1_device_t;
typedef struct { int32_t left, top, width, height; } rh_g1_rect_t;
enum { G1_CREATE_DESCRIPTOR = 2, G1_DESTROY_DESCRIPTOR, G1_SET_CONSUMER_USAGE, G1_SET_DIMENSIONS, G1_SET_FORMAT, G1_SET_PRODUCER_USAGE,
       G1_GET_BACKING_STORE, G1_GET_CONSUMER_USAGE, G1_GET_DIMENSIONS, G1_GET_FORMAT, G1_GET_PRODUCER_USAGE, G1_GET_STRIDE, G1_ALLOCATE,
       G1_RETAIN, G1_RELEASE, G1_GET_NUM_FLEX_PLANES, G1_LOCK, G1_LOCK_FLEX, G1_UNLOCK, G1_SET_LAYER_COUNT, G1_GET_LAYER_COUNT,
       G1_VALIDATE_BUFFER_SIZE, G1_GET_TRANSPORT_SIZE, G1_IMPORT_BUFFER };
typedef struct {
    rh_g1_device_t *dev;
    int32_t (*createDescriptor)(rh_g1_device_t *, uint64_t *);
    int32_t (*destroyDescriptor)(rh_g1_device_t *, uint64_t);
    int32_t (*setConsumerUsage)(rh_g1_device_t *, uint64_t, uint64_t);
    int32_t (*setDimensions)(rh_g1_device_t *, uint64_t, uint32_t, uint32_t);
    int32_t (*setFormat)(rh_g1_device_t *, uint64_t, int32_t);
    int32_t (*setProducerUsage)(rh_g1_device_t *, uint64_t, uint64_t);
    int32_t (*setLayerCount)(rh_g1_device_t *, uint64_t, uint32_t);
    int32_t (*getBackingStore)(rh_g1_device_t *, buffer_handle_t, uint64_t *);
    int32_t (*getConsumerUsage)(rh_g1_device_t *, buffer_handle_t, uint64_t *);
    int32_t (*getDimensions)(rh_g1_device_t *, buffer_handle_t, uint32_t *, uint32_t *);
    int32_t (*getFormat)(rh_g1_device_t *, buffer_handle_t, int32_t *);
    int32_t (*getProducerUsage)(rh_g1_device_t *, buffer_handle_t, uint64_t *);
    int32_t (*getStride)(rh_g1_device_t *, buffer_handle_t, uint32_t *);
    int32_t (*getLayerCount)(rh_g1_device_t *, buffer_handle_t, uint32_t *);
    int32_t (*allocate)(rh_g1_device_t *, uint32_t, const uint64_t *, buffer_handle_t *);
    int32_t (*retain)(rh_g1_device_t *, buffer_handle_t);
    int32_t (*release)(rh_g1_device_t *, buffer_handle_t);
    int32_t (*lock)(rh_g1_device_t *, buffer_handle_t, uint64_t, uint64_t, const rh_g1_rect_t *, void **, int32_t);
    int32_t (*unlock)(rh_g1_device_t *, buffer_handle_t, int32_t *);
    int32_t (*getTransportSize)(rh_g1_device_t *, buffer_handle_t, uint32_t *, uint32_t *);
    int32_t (*importBuffer)(rh_g1_device_t *, buffer_handle_t, buffer_handle_t *);
} rh_g1_t;

#ifndef RH_G1_MODULE
#define RH_G1_MODULE "/vendor/lib64/hw/gralloc.exynos9810.so"
#endif
// returns 0 on success; prints the reason to stderr otherwise
static inline int rh_g1_open(rh_g1_t *g) {
    const char *path = getenv("RH_GRALLOC_MODULE") ? getenv("RH_GRALLOC_MODULE") : RH_G1_MODULE;
    void *h = dlopen(path, RTLD_NOW); if (!h) { fprintf(stderr, "rh_g1: dlopen %s: %s\n", path, dlerror()); return -1; }
    rh_hw_module_t *m = (rh_hw_module_t *)dlsym(h, "HMI"); if (!m) { fprintf(stderr, "rh_g1: no HMI\n"); return -1; }
    if ((m->module_api_version >> 8) != 1) { fprintf(stderr, "rh_g1: module api 0x%x is not gralloc1\n", m->module_api_version); return -1; }
    rh_hw_device_t *d = 0; int r = m->methods->open(m, "gralloc", &d);
    if (r || !d) { fprintf(stderr, "rh_g1: open gralloc -> %d\n", r); return -1; }
    g->dev = (rh_g1_device_t *)d;
#define F(field, id) *(void **)&g->field = g->dev->getFunction(g->dev, id)
    F(createDescriptor, G1_CREATE_DESCRIPTOR); F(destroyDescriptor, G1_DESTROY_DESCRIPTOR); F(setConsumerUsage, G1_SET_CONSUMER_USAGE);
    F(setDimensions, G1_SET_DIMENSIONS); F(setFormat, G1_SET_FORMAT); F(setProducerUsage, G1_SET_PRODUCER_USAGE); F(setLayerCount, G1_SET_LAYER_COUNT);
    F(getBackingStore, G1_GET_BACKING_STORE); F(getConsumerUsage, G1_GET_CONSUMER_USAGE); F(getDimensions, G1_GET_DIMENSIONS);
    F(getFormat, G1_GET_FORMAT); F(getProducerUsage, G1_GET_PRODUCER_USAGE); F(getStride, G1_GET_STRIDE); F(getLayerCount, G1_GET_LAYER_COUNT);
    F(allocate, G1_ALLOCATE); F(retain, G1_RETAIN); F(release, G1_RELEASE); F(lock, G1_LOCK); F(unlock, G1_UNLOCK);
    F(getTransportSize, G1_GET_TRANSPORT_SIZE); F(importBuffer, G1_IMPORT_BUFFER);
#undef F
    if (!g->createDescriptor || !g->allocate || !g->release || !g->lock || !g->unlock || !g->getStride) { fprintf(stderr, "rh_g1: missing core functions\n"); return -1; }
    return 0;
}
// android BufferUsage -> gralloc1 producer/consumer usage (same rule as the AOSP mapper 2.0 Gralloc1Hal)
static inline void rh_g1_usage(uint64_t usage, uint64_t *prod, uint64_t *cons) {
    const uint64_t cpuR = 0xf, cpuW = 0xf0, gpuData = 1ull << 24;
    *prod = *cons = usage & ~(cpuR | cpuW | gpuData);
    switch (usage & cpuR) { case 2: *prod |= 1ull << 1; *cons |= 1ull << 1; break; case 3: *prod |= 3ull << 1; *cons |= 3ull << 1; break; }
    switch (usage & cpuW) { case 0x20: *prod |= 1ull << 5; break; case 0x30: *prod |= 3ull << 5; break; }
    if (usage & gpuData) *cons |= gpuData;
}
