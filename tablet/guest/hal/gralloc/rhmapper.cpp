// mapper.rehost.so: stable-C AIMapper v5 for the rehost boundary vendor layer, over the HOST gralloc1 module.
// libui loads it through sphal in every guest process that touches graphics buffers (SurfaceFlinger, system_server,
// apps). Settable metadata (dataspace, blend mode, crop, HDR blobs, name) is kept per process: gralloc1 has no store.
#include <cutils/native_handle.h>
#include "g1.h"
#include <android/hardware/graphics/mapper/IMapper.h>
#include <android/hardware/graphics/mapper/utils/IMapperMetadataTypes.h>
#include <android/log.h>
#include <mutex>
#include <string.h>
#include <unordered_map>

using namespace android::hardware::graphics::mapper;
using aidl::android::hardware::graphics::common::StandardMetadataType;
using aidl::android::hardware::graphics::common::Smpte2086;
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "RhMapper", __VA_ARGS__)

namespace {
rh_g1_t g;
std::mutex mu;
struct Meta {
    bool cloned = false;
    std::string name;
    Dataspace dataspace = Dataspace::UNKNOWN;
    BlendMode blend = BlendMode::INVALID;
    std::vector<Rect> crop;
    std::optional<Smpte2086> smpte2086;
    std::optional<Cta861_3> cta861;
    std::optional<std::vector<uint8_t>> s2094_10, s2094_40;
};
std::unordered_map<buffer_handle_t, Meta> metas;

AIMapper_Error e1(int32_t r) {   // gralloc1 and AIMapper share most error numbers
    switch (r) { case 0: return AIMAPPER_ERROR_NONE; case 1: return AIMAPPER_ERROR_BAD_DESCRIPTOR; case 2: return AIMAPPER_ERROR_BAD_BUFFER;
        case 3: return AIMAPPER_ERROR_BAD_VALUE; case 5: return AIMAPPER_ERROR_NO_RESOURCES; case 7: return AIMAPPER_ERROR_UNSUPPORTED;
        default: return AIMAPPER_ERROR_NO_RESOURCES; }
}
native_handle_t* cloneHandle(const native_handle_t* h) {
    auto* c = (native_handle_t*)malloc(sizeof(native_handle_t) + sizeof(int) * (h->numFds + h->numInts));
    if (!c) return nullptr;
    c->version = sizeof(native_handle_t); c->numFds = h->numFds; c->numInts = h->numInts;
    for (int i = 0; i < h->numFds; i++) c->data[i] = dup(h->data[i]);
    memcpy(c->data + h->numFds, h->data + h->numFds, sizeof(int) * h->numInts);
    return c;
}
void deleteHandle(native_handle_t* h) { for (int i = 0; i < h->numFds; i++) close(h->data[i]); free(h); }

int bppOf(int32_t f) {
    switch (f) { case 1: case 2: case 5: case 0x2b: return 4; case 3: return 3; case 4: return 2; case 0x16: return 8; case 0x21: case 0x38: return 1; default: return 0; }
}
uint32_t fourccOf(int32_t f) {
    switch (f) { case 1: return 0x34324241; case 2: return 0x34324258; case 5: return 0x34325241; case 4: return 0x36314752; case 3: return 0x34324742;
        case 0x16: return 0x48344241; case 0x2b: return 0x30334241; case 0x38: return 0x20203852; default: return 0; }
}
ExtendableType ext(const char* name, int64_t v) { ExtendableType t; t.name = name; t.value = v; return t; }
PlaneLayoutComponent comp(int64_t type, int64_t off, int64_t size) {
    PlaneLayoutComponent c; c.type = ext("android.hardware.graphics.common.PlaneLayoutComponentType", type); c.offsetInBits = off; c.sizeInBits = size; return c;
}
bool planeLayouts(int32_t f, uint32_t w, uint32_t h, uint32_t stride, std::vector<PlaneLayout>* out) {
    const int64_t R = 1 << 10, G = 1 << 11, B = 1 << 12, A = 1LL << 30, RAW = 1 << 20;
    int bpp = bppOf(f); if (!bpp) return false;
    PlaneLayout p;
    switch (f) {
        case 1: p.components = {comp(R, 0, 8), comp(G, 8, 8), comp(B, 16, 8), comp(A, 24, 8)}; break;
        case 2: p.components = {comp(R, 0, 8), comp(G, 8, 8), comp(B, 16, 8)}; break;
        case 5: p.components = {comp(B, 0, 8), comp(G, 8, 8), comp(R, 16, 8), comp(A, 24, 8)}; break;
        case 3: p.components = {comp(R, 0, 8), comp(G, 8, 8), comp(B, 16, 8)}; break;
        case 4: p.components = {comp(B, 0, 5), comp(G, 5, 6), comp(R, 11, 5)}; break;
        case 0x16: p.components = {comp(R, 0, 16), comp(G, 16, 16), comp(B, 32, 16), comp(A, 48, 16)}; break;
        case 0x2b: p.components = {comp(R, 0, 10), comp(G, 10, 10), comp(B, 20, 10), comp(A, 30, 2)}; break;
        case 0x38: p.components = {comp(R, 0, 8)}; break;
        default: p.components = {comp(RAW, 0, 8)}; break;   // BLOB
    }
    p.offsetInBytes = 0; p.sampleIncrementInBits = bpp * 8; p.strideInBytes = int64_t(stride) * bpp;
    p.widthInSamples = w; p.heightInSamples = h; p.totalSizeInBytes = p.strideInBytes * h;
    p.horizontalSubsampling = 1; p.verticalSubsampling = 1;
    out->push_back(p); return true;
}
uint64_t usageOf(buffer_handle_t b) {
    uint64_t p = 0, c = 0;
    if (g.getProducerUsage) g.getProducerUsage(g.dev, b, &p);
    if (g.getConsumerUsage) g.getConsumerUsage(g.dev, b, &c);
    uint64_t u = (p | c) & ~(0xfULL | 0xf0ULL | (1ULL << 24));
    if ((c & 6) == 6 || (p & 6) == 6) u |= 3; else if ((c | p) & 2) u |= 2;
    if ((p & 0x60) == 0x60) u |= 0x30; else if (p & 0x20) u |= 0x20;
    if (c & (1ULL << 24)) u |= 1ULL << 24;
    return u;
}

AIMapper_Error importBuffer(const native_handle_t* h, buffer_handle_t* out) {
    if (!h) return AIMAPPER_ERROR_BAD_BUFFER;
    std::lock_guard<std::mutex> l(mu);
    Meta m;
    if (g.importBuffer) {
        int32_t r = g.importBuffer(g.dev, h, out); if (r) return e1(r);
    } else {
        native_handle_t* c = cloneHandle(h); if (!c) return AIMAPPER_ERROR_NO_RESOURCES;
        int32_t r = g.retain(g.dev, c); if (r) { deleteHandle(c); return e1(r); }
        *out = c; m.cloned = true;
    }
    metas[*out] = std::move(m);
    return AIMAPPER_ERROR_NONE;
}
AIMapper_Error freeBuffer(buffer_handle_t b) {
    std::lock_guard<std::mutex> l(mu);
    auto it = metas.find(b); if (it == metas.end()) return AIMAPPER_ERROR_BAD_BUFFER;
    bool cloned = it->second.cloned; metas.erase(it);
    int32_t r = g.release(g.dev, b);
    if (cloned) deleteHandle(const_cast<native_handle_t*>(b));
    return e1(r);
}
AIMapper_Error getTransportSize(buffer_handle_t b, uint32_t* fds, uint32_t* ints) {
    if (g.getTransportSize && !g.getTransportSize(g.dev, b, fds, ints)) return AIMAPPER_ERROR_NONE;
    *fds = b->numFds; *ints = b->numInts; return AIMAPPER_ERROR_NONE;
}
AIMapper_Error lock(buffer_handle_t b, uint64_t usage, ARect r, int acquireFence, void** out) {
    uint64_t p, c; rh_g1_usage(usage, &p, &c);
    rh_g1_rect_t rect = {r.left, r.top, r.right - r.left, r.bottom - r.top};
    if (rect.width <= 0 || rect.height <= 0) {   // an empty region means the whole buffer
        uint32_t w = 0, h = 0; if (g.getDimensions) g.getDimensions(g.dev, b, &w, &h);
        rect = {0, 0, int32_t(w), int32_t(h)};
    }
    return e1(g.lock(g.dev, b, p, c, &rect, out, acquireFence));   // gralloc1 takes the fence
}
AIMapper_Error unlock(buffer_handle_t b, int* releaseFence) { *releaseFence = -1; return e1(g.unlock(g.dev, b, releaseFence)); }
AIMapper_Error noop(buffer_handle_t) { return AIMAPPER_ERROR_NONE; }

int32_t getStandard(buffer_handle_t b, int64_t type, void* dst, size_t size) {
    uint32_t w = 0, h = 0, stride = 0, layers = 1; int32_t fmt = 0; uint64_t id = 0;
    if (g.getDimensions && g.getDimensions(g.dev, b, &w, &h)) return -AIMAPPER_ERROR_BAD_BUFFER;
    if (g.getFormat) g.getFormat(g.dev, b, &fmt);
    g.getStride(g.dev, b, &stride);
    if (g.getLayerCount) g.getLayerCount(g.dev, b, &layers);
    std::lock_guard<std::mutex> l(mu);
    auto it = metas.find(b); if (it == metas.end()) return -AIMAPPER_ERROR_BAD_BUFFER;
    const Meta& m = it->second;
    switch (StandardMetadataType(type)) {
#define ENC(T, v) case StandardMetadataType::T: return StandardMetadata<StandardMetadataType::T>::value::encode(v, dst, size)
        case StandardMetadataType::BUFFER_ID: if (g.getBackingStore) g.getBackingStore(g.dev, b, &id);
            return StandardMetadata<StandardMetadataType::BUFFER_ID>::value::encode(id, dst, size);
        ENC(NAME, std::string_view(m.name));
        ENC(WIDTH, uint64_t(w));
        ENC(HEIGHT, uint64_t(h));
        ENC(LAYER_COUNT, uint64_t(layers));
        ENC(PIXEL_FORMAT_REQUESTED, PixelFormat(fmt));
        ENC(PIXEL_FORMAT_FOURCC, fourccOf(fmt));
        ENC(PIXEL_FORMAT_MODIFIER, uint64_t(0));
        ENC(USAGE, BufferUsage(usageOf(b)));
        case StandardMetadataType::ALLOCATION_SIZE: {
            off_t s = b->numFds > 0 ? lseek(b->data[0], 0, SEEK_END) : -1;
            if (s < 0) s = off_t(stride) * h * (bppOf(fmt) ? bppOf(fmt) : 4);
            return StandardMetadata<StandardMetadataType::ALLOCATION_SIZE>::value::encode(uint64_t(s), dst, size);
        }
        ENC(PROTECTED_CONTENT, uint64_t((usageOf(b) & 0x4000) ? 1 : 0));
        ENC(COMPRESSION, ext("android.hardware.graphics.common.Compression", 0));
        ENC(INTERLACED, ext("android.hardware.graphics.common.Interlaced", 0));
        ENC(CHROMA_SITING, ext("android.hardware.graphics.common.ChromaSiting", 0));
        case StandardMetadataType::PLANE_LAYOUTS: {
            std::vector<PlaneLayout> pl; if (!planeLayouts(fmt, w, h, stride, &pl)) return -AIMAPPER_ERROR_UNSUPPORTED;
            return StandardMetadata<StandardMetadataType::PLANE_LAYOUTS>::value::encode(pl, dst, size);
        }
        case StandardMetadataType::CROP: {
            std::vector<Rect> c = m.crop; if (c.empty()) { Rect r; r.left = 0; r.top = 0; r.right = w; r.bottom = h; c.push_back(r); }
            return StandardMetadata<StandardMetadataType::CROP>::value::encode(c, dst, size);
        }
        ENC(DATASPACE, m.dataspace);
        ENC(BLEND_MODE, m.blend);
        ENC(SMPTE2086, m.smpte2086);
        ENC(CTA861_3, m.cta861);
        ENC(SMPTE2094_10, m.s2094_10);
        ENC(SMPTE2094_40, m.s2094_40);
        ENC(STRIDE, stride);
#undef ENC
        default: return -AIMAPPER_ERROR_UNSUPPORTED;
    }
}
AIMapper_Error setStandard(buffer_handle_t b, int64_t type, const void* v, size_t size) {
    std::lock_guard<std::mutex> l(mu);
    auto it = metas.find(b); if (it == metas.end()) return AIMAPPER_ERROR_BAD_BUFFER;
    Meta& m = it->second;
#define DEC(T, field) case StandardMetadataType::T: { auto x = StandardMetadata<StandardMetadataType::T>::value::decode(v, size); \
        if (!x) return AIMAPPER_ERROR_BAD_VALUE; m.field = std::move(*x); return AIMAPPER_ERROR_NONE; }
    switch (StandardMetadataType(type)) {
        DEC(NAME, name) DEC(DATASPACE, dataspace) DEC(BLEND_MODE, blend) DEC(CROP, crop)
        DEC(SMPTE2086, smpte2086) DEC(CTA861_3, cta861) DEC(SMPTE2094_10, s2094_10) DEC(SMPTE2094_40, s2094_40)
        default: return AIMAPPER_ERROR_UNSUPPORTED;
    }
#undef DEC
}
int32_t getMeta(buffer_handle_t b, AIMapper_MetadataType t, void* dst, size_t size) {
    if (t.name && !strcmp(t.name, "android.hardware.graphics.common.StandardMetadataType")) return getStandard(b, t.value, dst, size);
    return -AIMAPPER_ERROR_UNSUPPORTED;
}
AIMapper_Error setMeta(buffer_handle_t b, AIMapper_MetadataType t, const void* v, size_t size) {
    if (t.name && !strcmp(t.name, "android.hardware.graphics.common.StandardMetadataType")) return setStandard(b, t.value, v, size);
    return AIMAPPER_ERROR_UNSUPPORTED;
}
const int64_t kGettable[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23};
const int64_t kSettable[] = {2, 16, 17, 18, 19, 20, 21, 22};
AIMapper_Error listTypes(const AIMapper_MetadataTypeDescription** out, size_t* n) {
    static std::vector<AIMapper_MetadataTypeDescription> list = [] {
        std::vector<AIMapper_MetadataTypeDescription> v;
        for (int64_t t : kGettable) {
            AIMapper_MetadataTypeDescription d{}; d.metadataType = {"android.hardware.graphics.common.StandardMetadataType", t};
            d.isGettable = true; for (int64_t s : kSettable) if (s == t) d.isSettable = true; v.push_back(d);
        }
        return v;
    }();
    *out = list.data(); *n = list.size(); return AIMAPPER_ERROR_NONE;
}
AIMapper_Error dumpBuffer(buffer_handle_t b, AIMapper_DumpBufferCallback cb, void* ctx) {
    std::vector<uint8_t> buf(4096);
    for (int64_t t : kGettable) {
        int32_t n = getStandard(b, t, buf.data(), buf.size());
        if (n > int32_t(buf.size())) { buf.resize(n); n = getStandard(b, t, buf.data(), buf.size()); }
        if (n > 0) cb(ctx, {"android.hardware.graphics.common.StandardMetadataType", t}, buf.data(), n);
    }
    return AIMAPPER_ERROR_NONE;
}
AIMapper_Error dumpAll(AIMapper_BeginDumpBufferCallback begin, AIMapper_DumpBufferCallback cb, void* ctx) {
    std::vector<buffer_handle_t> all;
    { std::lock_guard<std::mutex> l(mu); for (auto& [h, m] : metas) all.push_back(h); }
    for (auto h : all) { begin(ctx); dumpBuffer(h, cb, ctx); }
    return AIMAPPER_ERROR_NONE;
}
AIMapper_Error reserved(buffer_handle_t, void** out, uint64_t* size) { *out = nullptr; *size = 0; return AIMAPPER_ERROR_NONE; }

AIMapper gMapper;
}  // namespace

extern "C" __attribute__((visibility("default"))) AIMapper_Error AIMapper_loadIMapper(AIMapper** out) {
    static AIMapper_Error st = [] {
        if (rh_g1_open(&g)) { LOGE("cannot open the host gralloc1 module"); return AIMAPPER_ERROR_NO_RESOURCES; }
        gMapper.version = AIMAPPER_VERSION_5;
        gMapper.v5 = {importBuffer, freeBuffer, getTransportSize, lock, unlock, noop, noop, getMeta, getStandard, setMeta, setStandard,
                      listTypes, dumpBuffer, dumpAll, reserved};
        return AIMAPPER_ERROR_NONE;
    }();
    if (st == AIMAPPER_ERROR_NONE) *out = &gMapper;
    return st;
}
