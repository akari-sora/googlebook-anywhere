#pragma once

#include <stddef.h>
#include <climits>
#include <cstring>
#include <string_view>

#include <android/hardware/graphics/mapper/IMapper.h>

namespace rh_tab {
inline constexpr char kStandard[] = "android.hardware.graphics.common.StandardMetadataType";
inline constexpr int64_t kPlaneLayouts = 15;
inline constexpr int64_t kStride = 23;

// Gralloc 4 and 5 use the same little-endian encoding on this target.
inline bool takeInt64(std::string_view& input, int64_t& value) {
    if (input.size() < sizeof(value)) return false;
    std::memcpy(&value, input.data(), sizeof(value));
    input.remove_prefix(sizeof(value));
    return true;
}

inline bool takeString(std::string_view& input, std::string_view& value) {
    int64_t length;
    if (!takeInt64(input, length) || length < 0 || uint64_t(length) > input.size()) return false;
    value = input.substr(0, length);
    input.remove_prefix(length);
    return true;
}

inline bool takeHeader(std::string_view& input, int64_t expected) {
    std::string_view name;
    int64_t type;
    return takeString(input, name) && name == kStandard && takeInt64(input, type) && type == expected;
}

inline AIMapper_Error pixelStride(std::string_view input, uint32_t& stride) {
    int64_t planeCount;
    if (!takeHeader(input, kPlaneLayouts) || !takeInt64(input, planeCount) || planeCount < 0) {
        return AIMAPPER_ERROR_BAD_VALUE;
    }
    uint32_t pixels = 0;
    for (int64_t i = 0; i < planeCount; ++i) {
        int64_t components;
        if (!takeInt64(input, components) || components < 0) return AIMAPPER_ERROR_BAD_VALUE;
        for (int64_t j = 0; j < components; ++j) {
            std::string_view componentType;
            // ExtendableType name + value, then bit offset and size.
            if (!takeString(input, componentType) || input.size() < 3 * sizeof(int64_t)) {
                return AIMAPPER_ERROR_BAD_VALUE;
            }
            input.remove_prefix(3 * sizeof(int64_t));
        }
        struct PlaneFields {
            int64_t offset, sampleBits, rowBytes, width, height, totalBytes, subX, subY;
        } plane;
        if (input.size() < sizeof(plane)) return AIMAPPER_ERROR_BAD_VALUE;
        std::memcpy(&plane, input.data(), sizeof(plane));
        input.remove_prefix(sizeof(plane));
        // The first full-resolution image plane supplies the pixel stride. Skip auxiliary
        // and subsampled planes. Compare in bits to support packed sample layouts too.
        if (pixels || !components || plane.subX != 1 || plane.subY != 1 || plane.width <= 0 ||
            plane.sampleBits <= 0 || plane.rowBytes <= 0 || plane.rowBytes > INT64_MAX / 8) continue;
        const int64_t rowBits = plane.rowBytes * 8;
        const int64_t samples = rowBits / plane.sampleBits;
        if (rowBits % plane.sampleBits == 0 && samples >= plane.width && samples <= UINT32_MAX) {
            pixels = static_cast<uint32_t>(samples);
        }
    }
    if (!input.empty()) return AIMAPPER_ERROR_BAD_VALUE;
    if (!pixels) return AIMAPPER_ERROR_UNSUPPORTED;
    stride = pixels;
    return AIMAPPER_ERROR_NONE;
}

inline int32_t copyMetadata(std::string_view bytes, void* dest, size_t size) {
    if (bytes.size() > INT32_MAX) return -AIMAPPER_ERROR_NO_RESOURCES;
    if (dest && !bytes.empty() && size >= bytes.size()) std::memcpy(dest, bytes.data(), bytes.size());
    return static_cast<int32_t>(bytes.size());
}

template <typename Query>
int32_t getMetadata(Query query, AIMapper_MetadataType key, void* dest, size_t size) {
    const bool stride = key.value == kStride && key.name && std::strcmp(key.name, kStandard) == 0;
    int32_t result = -AIMAPPER_ERROR_NO_RESOURCES;
    AIMapper_Error status = query(stride ? AIMapper_MetadataType{kStandard, kPlaneLayouts} : key,
                                 [&](std::string_view reply) {
        if (!stride) {
            result = copyMetadata(reply, dest, size);
            return;
        }
        uint32_t pixels = 0;
        const AIMapper_Error error = pixelStride(reply, pixels);
        if (error != AIMAPPER_ERROR_NONE) {
            result = -error;
            return;
        }
        constexpr int64_t nameSize = sizeof(kStandard) - 1;
        char encoded[sizeof(nameSize) + nameSize + sizeof(kStride) + sizeof(pixels)];
        std::memcpy(encoded, &nameSize, sizeof(nameSize));
        std::memcpy(encoded + sizeof(nameSize), kStandard, nameSize);
        std::memcpy(encoded + sizeof(nameSize) + nameSize, &kStride, sizeof(kStride));
        std::memcpy(encoded + sizeof(encoded) - sizeof(pixels), &pixels, sizeof(pixels));
        result = copyMetadata({encoded, sizeof(encoded)}, dest, size);
    });
    return status == AIMAPPER_ERROR_NONE ? result : -status;
}
}  // namespace rh_tab
