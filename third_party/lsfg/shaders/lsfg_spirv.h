#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace lsfg {

struct Interface {
    uint8_t uniforms = 0;
    uint8_t samplers = 0;
    uint8_t sampled = 0;
    uint8_t storage = 0;
    uint8_t pushWords = 0;

    bool operator==(const Interface&) const = default;
};

bool isSpirv(const uint8_t* data, size_t size);

bool normaliseSpirv(const uint8_t* data, size_t size, const Interface& expected, bool half, std::vector<uint32_t>& out);

}
