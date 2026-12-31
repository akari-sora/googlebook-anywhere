// Stable-C Mapper 5 entry point over the Tab's stock, in-process HIDL Mapper 4.
// Buffer handles, plane layouts and compression metadata stay under the stock mapper's ownership.
#include <android/hardware/graphics/mapper/4.0/IMapper.h>
#include <android/hardware/graphics/mapper/IMapper.h>
#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <climits>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "rhmapper_tab_metadata.h"

using android::hardware::hidl_handle;
using android::hardware::hidl_vec;
using android::hardware::Return;
using android::hardware::graphics::mapper::V4_0::Error;
using android::hardware::graphics::mapper::V4_0::IMapper;

namespace {
using rh_tab::kStandard;
using rh_tab::kStride;
constexpr char kVendorMapper[] =
        "/mnt/rh-host-vendor/lib64/hw/android.hardware.graphics.mapper@4.0-impl-qti-display.so";
IMapper* mapper = nullptr;

AIMapper_Error convert(Error status) {
    return static_cast<AIMapper_Error>(static_cast<int32_t>(status));
}

AIMapper_Error convert(const Return<Error>& status) {
    return status.isOk() ? convert(static_cast<Error>(status)) : AIMAPPER_ERROR_NO_RESOURCES;
}

void* opaque(buffer_handle_t handle) {
    return const_cast<native_handle_t*>(handle);
}

template <typename Receive>
AIMapper_Error readStock(buffer_handle_t buffer, AIMapper_MetadataType key, Receive receive) {
    AIMapper_Error result = AIMAPPER_ERROR_NO_RESOURCES;
    auto call = mapper->get(opaque(buffer), {key.name, key.value},
                            [&](Error error, const hidl_vec<uint8_t>& bytes) {
        result = convert(error);
        if (error == Error::NONE) {
            const char* data = bytes.size() == 0 ? "" : reinterpret_cast<const char*>(bytes.data());
            receive(std::string_view(data, bytes.size()));
        }
    });
    return call.isOk() ? result : AIMAPPER_ERROR_NO_RESOURCES;
}

#ifdef RH_TAB_MAPPER_METADATA_TRACE
// Stock responses for offline contract replay. Keep tracing off in the normal build.
void traceStock(buffer_handle_t buffer) {
    const char* program = getprogname();
    if (std::strcmp(program, "surfaceflinger") != 0 && std::strcmp(program, "bootanimation") != 0) return;
    int64_t width = 0, height = 0;
    int32_t format = 0;
    auto readScalar = [&](int64_t type, auto& value) {
        readStock(buffer, {kStandard, type}, [&](std::string_view reply) {
            if (rh_tab::takeHeader(reply, type) && reply.size() == sizeof(value)) {
                std::memcpy(&value, reply.data(), sizeof(value));
            }
        });
    };
    static std::atomic_flag rgba = ATOMIC_FLAG_INIT, rgbx = ATOMIC_FLAG_INIT, padded = ATOMIC_FLAG_INIT;
    readScalar(3, width);
    readScalar(4, height);
    const bool panel = width == 2560 && height == 1600;
    if (!panel && (width <= 0 || width >= 128)) return;
    readScalar(6, format);
    if ((panel ? (format == 1 ? rgba : rgbx) : padded).test_and_set(std::memory_order_relaxed)) return;
    for (int64_t type = 1; type <= 24; ++type) {
        size_t size = 0;
        const AIMapper_Error status = readStock(buffer, {kStandard, type}, [&](std::string_view reply) {
            constexpr char digits[] = "0123456789abcdef";
            size = reply.size();
            constexpr size_t chunk = 240;
            for (size_t offset = 0; offset < size && offset < 2048; offset += chunk) {
                std::string bytes;
                for (unsigned char byte : reply.substr(offset, chunk)) {
                    bytes.push_back(digits[byte >> 4]);
                    bytes.push_back(digits[byte & 15]);
                }
                __android_log_print(ANDROID_LOG_INFO, "RhMapperTab",
                                    "Stock metadata chunk %lldx%lld fmt=%d type=%lld offset=%zu bytes=%s",
                                    static_cast<long long>(width), static_cast<long long>(height), format,
                                    static_cast<long long>(type), offset, bytes.c_str());
            }
        });
        __android_log_print(ANDROID_LOG_INFO, "RhMapperTab",
                            "Stock metadata %lldx%lld fmt=%d type=%lld status=%d size=%zu",
                            static_cast<long long>(width), static_cast<long long>(height), format,
                            static_cast<long long>(type), status, size);
    }
}
#endif

AIMapper_Error importBuffer(const native_handle_t* handle, buffer_handle_t* out) {
    AIMapper_Error error = AIMAPPER_ERROR_NO_RESOURCES;
    auto call = mapper->importBuffer(hidl_handle(handle), [&](Error status, void* buffer) {
        error = convert(status);
        if (status == Error::NONE) *out = static_cast<buffer_handle_t>(buffer);
    });
    if (!call.isOk()) return AIMAPPER_ERROR_NO_RESOURCES;
    if (error == AIMAPPER_ERROR_NONE) {
        static std::atomic_flag firstImport = ATOMIC_FLAG_INIT;
        if (!firstImport.test_and_set(std::memory_order_relaxed)) {
            __android_log_print(ANDROID_LOG_INFO, "RhMapperTab", "First buffer imported (%d FDs, %d ints)",
                                handle->numFds, handle->numInts);
        }
#ifdef RH_TAB_MAPPER_METADATA_TRACE
        traceStock(*out);
#endif
    } else {
        __android_log_print(ANDROID_LOG_ERROR, "RhMapperTab", "Buffer import failed (%d)", error);
    }
    return error;
}

AIMapper_Error freeBuffer(buffer_handle_t buffer) {
    return convert(mapper->freeBuffer(opaque(buffer)));
}

AIMapper_Error transportSize(buffer_handle_t buffer, uint32_t* fds, uint32_t* ints) {
    AIMapper_Error error = AIMAPPER_ERROR_NO_RESOURCES;
    auto call = mapper->getTransportSize(opaque(buffer), [&](Error status, uint32_t nf, uint32_t ni) {
        error = convert(status);
        if (status == Error::NONE) { *fds = nf; *ints = ni; }
    });
    return call.isOk() ? error : AIMAPPER_ERROR_NO_RESOURCES;
}

AIMapper_Error lock(buffer_handle_t buffer, uint64_t usage, ARect rect, int acquireFence, void** out) {
    std::unique_ptr<native_handle_t, decltype(&native_handle_delete)> fence(nullptr, native_handle_delete);
    if (acquireFence >= 0) {
        fence.reset(native_handle_create(1, 0));
        if (!fence) {
            close(acquireFence);
            return AIMAPPER_ERROR_NO_RESOURCES;
        }
        fence->data[0] = acquireFence;
    }
    // AIMapper transfers the fd to us. HIDL borrows the acquire fd for the duration of the call.
    int64_t width = int64_t(rect.right) - rect.left, height = int64_t(rect.bottom) - rect.top;
    AIMapper_Error error = AIMAPPER_ERROR_BAD_VALUE;
    if (width >= 0 && width <= INT32_MAX && height >= 0 && height <= INT32_MAX) {
        IMapper::Rect region{rect.left, rect.top, int32_t(width), int32_t(height)};
        auto call = mapper->lock(opaque(buffer), usage, region, hidl_handle(fence.get()),
                                 [&](Error status, void* data) {
            error = convert(status);
            if (status == Error::NONE) *out = data;
        });
        if (!call.isOk()) error = AIMAPPER_ERROR_NO_RESOURCES;
    }
    if (acquireFence >= 0) close(acquireFence);
    return error;
}

AIMapper_Error unlock(buffer_handle_t buffer, int* releaseFence) {
    *releaseFence = -1;
    AIMapper_Error error = AIMAPPER_ERROR_NO_RESOURCES;
    auto call = mapper->unlock(opaque(buffer), [&](Error status, const hidl_handle& release) {
        error = convert(status);
        const auto* handle = release.getNativeHandle();
        if (status == Error::NONE && handle && handle->numFds == 1) {
            *releaseFence = fcntl(handle->data[0], F_DUPFD_CLOEXEC, 0);
            if (*releaseFence < 0) error = AIMAPPER_ERROR_NO_RESOURCES;
        }
    });
    return call.isOk() ? error : AIMAPPER_ERROR_NO_RESOURCES;
}

AIMapper_Error flush(buffer_handle_t buffer) {
    AIMapper_Error error = AIMAPPER_ERROR_NO_RESOURCES;
    auto call = mapper->flushLockedBuffer(opaque(buffer), [&](Error status, const hidl_handle& release) {
        error = convert(status);
        const auto* handle = release.getNativeHandle();
        if (status == Error::NONE && handle && handle->numFds == 1) {
            pollfd fence{handle->data[0], POLLIN, 0};
            int ready;
            do ready = poll(&fence, 1, 3000); while (ready < 0 && errno == EINTR);
            if (ready != 1 || !(fence.revents & POLLIN)) error = AIMAPPER_ERROR_NO_RESOURCES;
        }
    });
    return call.isOk() ? error : AIMAPPER_ERROR_NO_RESOURCES;
}

AIMapper_Error reread(buffer_handle_t buffer) {
    return convert(mapper->rereadLockedBuffer(opaque(buffer)));
}

int32_t get(buffer_handle_t buffer, AIMapper_MetadataType key, void* dest, size_t size) {
#ifdef RH_TAB_MAPPER_CALL_TRACE
    Dl_info caller{};
    const void* address = __builtin_return_address(0);
    dladdr(address, &caller);
    __android_log_print(ANDROID_LOG_INFO, "RhMapperTab",
                        "Mapper5 get name=%s value=%lld caller=%s+%td",
                        key.name ? key.name : "(null)", static_cast<long long>(key.value),
                        caller.dli_fname ? caller.dli_fname : "?",
                        caller.dli_saddr
                            ? static_cast<const char*>(address) -
                              static_cast<const char*>(caller.dli_saddr)
                            : 0);
#endif
    auto query = [&](AIMapper_MetadataType type, auto receive) {
        return readStock(buffer, type, receive);
    };
    return rh_tab::getMetadata(query, key, dest, size);
}

AIMapper_Error set(buffer_handle_t buffer, AIMapper_MetadataType key, const void* src, size_t size) {
    if (key.value == kStride && key.name && std::strcmp(key.name, kStandard) == 0) {
        return AIMAPPER_ERROR_UNSUPPORTED;
    }
    if (size > UINT32_MAX) return AIMAPPER_ERROR_BAD_VALUE;
    hidl_vec<uint8_t> bytes;
    bytes.setToExternal(static_cast<uint8_t*>(const_cast<void*>(src)), size);
    return convert(mapper->set(opaque(buffer), {key.name, key.value}, bytes));
}

int32_t getStandard(buffer_handle_t buffer, int64_t type, void* dest, size_t size) {
    return get(buffer, {kStandard, type}, dest, size);
}

AIMapper_Error setStandard(buffer_handle_t buffer, int64_t type, const void* src, size_t size) {
    return set(buffer, {kStandard, type}, src, size);
}

struct MetadataList {
    AIMapper_Error status = AIMAPPER_ERROR_UNSUPPORTED;
    std::vector<IMapper::MetadataTypeDescription> entries;
    std::vector<AIMapper_MetadataTypeDescription> views;

    MetadataList() {
        auto call = mapper->listSupportedMetadataTypes([&](Error error, const auto& source) {
            if (error != Error::NONE) return;
            entries.assign(source.begin(), source.end());
            for (const auto& item : entries) {
                if (item.metadataType.value == kStride && item.metadataType.name == kStandard) continue;
                views.push_back({{item.metadataType.name.c_str(), item.metadataType.value}, item.description.c_str(),
                                 item.isGettable, item.isSettable, {}});
            }
            views.push_back({{kStandard, kStride}, "Pixel stride from the primary image plane", true, false, {}});
            status = AIMAPPER_ERROR_NONE;
        });
        if (!call.isOk()) status = AIMAPPER_ERROR_UNSUPPORTED;
    }
};

AIMapper_Error list(const AIMapper_MetadataTypeDescription** out, size_t* count) {
    static const MetadataList metadata;
    *out = metadata.views.data();
    *count = metadata.views.size();
    return metadata.status;
}

void emitDump(const IMapper::BufferDump& dump, AIMapper_DumpBufferCallback callback, void* context) {
    for (const auto& field : dump.metadataDump) {
        if (!field.metadata.size()) continue;
        callback(context, {field.metadataType.name.c_str(), field.metadataType.value},
                 field.metadata.data(), field.metadata.size());
    }
}

AIMapper_Error dumpBuffer(buffer_handle_t buffer, AIMapper_DumpBufferCallback callback, void* context) {
    AIMapper_Error error = AIMAPPER_ERROR_NO_RESOURCES;
    auto call = mapper->dumpBuffer(opaque(buffer), [&](Error status, const IMapper::BufferDump& dump) {
        error = convert(status);
        if (status == Error::NONE) emitDump(dump, callback, context);
    });
    return call.isOk() ? error : AIMAPPER_ERROR_NO_RESOURCES;
}

AIMapper_Error dumpAll(AIMapper_BeginDumpBufferCallback begin, AIMapper_DumpBufferCallback callback, void* context) {
    AIMapper_Error error = AIMAPPER_ERROR_NO_RESOURCES;
    auto call = mapper->dumpBuffers([&](Error status, const auto& dumps) {
        error = convert(status);
        if (status == Error::NONE) {
            for (const auto& dump : dumps) {
                begin(context);
                emitDump(dump, callback, context);
            }
        }
    });
    return call.isOk() ? error : AIMAPPER_ERROR_NO_RESOURCES;
}

AIMapper_Error reserved(buffer_handle_t buffer, void** out, uint64_t* size) {
    AIMapper_Error error = AIMAPPER_ERROR_NO_RESOURCES;
    auto call = mapper->getReservedRegion(opaque(buffer), [&](Error status, void* region, uint64_t length) {
        error = convert(status);
        if (status == Error::NONE) { *out = region; *size = length; }
    });
    return call.isOk() ? error : AIMAPPER_ERROR_NO_RESOURCES;
}

AIMapper adapter{AIMAPPER_VERSION_5, {importBuffer, freeBuffer, transportSize, lock, unlock, flush, reread,
                                     get, getStandard, set, setStandard, list, dumpBuffer, dumpAll, reserved}};
}  // namespace

extern "C" __attribute__((visibility("default"))) AIMapper_Error AIMapper_loadIMapper(AIMapper** out) {
    static const bool loaded = [] {
        void* library = dlopen(kVendorMapper, RTLD_NOW | RTLD_LOCAL);
        if (!library) {
            __android_log_print(ANDROID_LOG_ERROR, "RhMapperTab", "Load Mapper 4: %s", dlerror());
            return false;
        }
        auto fetch = reinterpret_cast<IMapper* (*)(const char*)>(dlsym(library, "HIDL_FETCH_IMapper"));
        if (fetch) mapper = fetch("default");
        if (!mapper) {
            __android_log_print(ANDROID_LOG_ERROR, "RhMapperTab", "Stock Mapper 4 factory unavailable");
            dlclose(library);
            return false;
        }
        __android_log_print(ANDROID_LOG_INFO, "RhMapperTab", "Using stock Mapper 4 at %s", kVendorMapper);
        return true;
    }();
    if (!loaded) return AIMAPPER_ERROR_NO_RESOURCES;
    *out = &adapter;
    return AIMAPPER_ERROR_NONE;
}
