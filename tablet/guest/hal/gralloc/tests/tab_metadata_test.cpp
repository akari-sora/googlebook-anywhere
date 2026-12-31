#include "rhmapper_tab_metadata.h"

#include <array>
#include <cassert>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
struct Reply {
    AIMapper_Error status = AIMAPPER_ERROR_UNSUPPORTED;
    std::string bytes;
};
using Replies = std::array<Reply, 25>;

template <typename T>
void append(std::string& bytes, T field) {
    bytes.append(reinterpret_cast<const char*>(&field), sizeof(field));
}

std::string header(int64_t type) {
    std::string bytes;
    append<int64_t>(bytes, sizeof(rh_tab::kStandard) - 1);
    bytes.append(rh_tab::kStandard);
    append<int64_t>(bytes, type);
    return bytes;
}

std::string paddedLayout() {
    std::string bytes = header(rh_tab::kPlaneLayouts);
    append<int64_t>(bytes, 2);
    // Auxiliary block plane followed by a 72-pixel RGBA row padded to 128 pixels.
    for (int64_t field : {0, 0, 8, 128, 8, 4, 512, 4, 4}) append(bytes, field);
    append<int64_t>(bytes, 1);
    const std::string component = "android.hardware.graphics.common.PlaneLayoutComponentType";
    append<int64_t>(bytes, component.size());
    bytes += component;
    for (int64_t field : {1024, 0, 8, 512, 32, 512, 72, 72, 36864, 1, 1}) append(bytes, field);
    return bytes;
}

int32_t get(const Replies& replies, int64_t type, void* output, size_t size,
            const char* name = rh_tab::kStandard) {
    const auto query = [&](AIMapper_MetadataType requested, auto receive) {
        assert(std::strcmp(requested.name, name) == 0);
        const auto& reply = replies.at(requested.value);
        if (reply.status == AIMAPPER_ERROR_NONE) receive(reply.bytes);
        return reply.status;
    };
    return rh_tab::getMetadata(query, {name, type}, output, size);
}

void replay(const Replies& replies, uint32_t expectedStride) {
    for (size_t type = 1; type < replies.size(); ++type) {
        const auto& stock = replies[type];
        std::string expected = stock.bytes;
        if (type == rh_tab::kStride) {
            expected = header(type);
            append(expected, expectedStride);
        } else if (stock.status != AIMAPPER_ERROR_NONE) {
            assert(get(replies, type, nullptr, 0) == -stock.status);
            continue;
        }
        const auto bytes = static_cast<int32_t>(expected.size());
        assert(get(replies, type, nullptr, 0) == bytes);
        std::string output(bytes, '!');
        if (bytes) {
            assert(get(replies, type, output.data(), bytes - 1) == bytes);
            assert(output == std::string(bytes, '!'));
        }
        assert(get(replies, type, output.data(), output.size()) == bytes);
        assert(output == expected);
    }
}

void testSynthetic() {
    Replies replies;
    replies[rh_tab::kPlaneLayouts] = {AIMAPPER_ERROR_NONE, paddedLayout()};
    replay(replies, 128);
    assert(get(replies, rh_tab::kStride, nullptr, 0, "vendor.example") == -AIMAPPER_ERROR_UNSUPPORTED);
    replies[rh_tab::kPlaneLayouts].bytes.pop_back();
    assert(get(replies, rh_tab::kStride, nullptr, 0) == -AIMAPPER_ERROR_BAD_VALUE);
    replies[rh_tab::kPlaneLayouts] = {AIMAPPER_ERROR_BAD_BUFFER, {}};
    assert(get(replies, rh_tab::kStride, nullptr, 0) == -AIMAPPER_ERROR_BAD_BUFFER);
    std::cout << "Synthetic padded layout (72 -> 128), auxiliary plane, bad buffer, truncated reply and vendor key passed\n";
}
}  // namespace

int main(int argc, char** argv) {
    testSynthetic();
    if (argc == 1) return 0;
    if (argc != 3) throw std::runtime_error("usage: tab_metadata_test [recorded-replies.txt expected-pixel-stride]");
    std::ifstream input(argv[1]);
    Replies replies;
    std::array<bool, replies.size()> seen{};
    int type, status;
    std::string hex;
    while (input >> type >> status >> hex) {
        assert(type > 0 && static_cast<size_t>(type) < replies.size() && !seen.at(type));
        seen.at(type) = true;
        auto& reply = replies.at(type);
        reply.status = static_cast<AIMapper_Error>(status);
        if (hex == "-") continue;
        assert(hex.size() % 2 == 0 && hex.find_first_not_of("0123456789abcdef") == std::string::npos);
        for (size_t i = 0; i < hex.size(); i += 2) {
            reply.bytes.push_back(static_cast<char>(std::stoul(hex.substr(i, 2), nullptr, 16)));
        }
    }
    assert(input.eof());
    for (size_t i = 1; i < seen.size(); ++i) assert(seen[i]);
    assert(replies[rh_tab::kStride].status != AIMAPPER_ERROR_NONE);
    const uint32_t expectedStride = std::stoul(argv[2]);
    replay(replies, expectedStride);
    std::cout << "24 recorded stock responses replayed; derived pixel stride " << expectedStride << '\n';
}
