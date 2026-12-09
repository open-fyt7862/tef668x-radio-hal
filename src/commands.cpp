// SPDX-License-Identifier: Apache-2.0
#include "tef668x/commands.h"

namespace tef668x {

std::vector<uint8_t> Commander::encode(Module m, uint8_t command, const std::vector<uint16_t>& params) {
    std::vector<uint8_t> out;
    out.reserve(3 + 2 * params.size());
    out.push_back(static_cast<uint8_t>(m));
    out.push_back(command);
    out.push_back(1);  // index: always 1
    for (uint16_t p : params) {
        out.push_back(static_cast<uint8_t>(p >> 8));
        out.push_back(static_cast<uint8_t>(p & 0xFF));
    }
    return out;
}

bool Commander::send(Module m, uint8_t command, std::initializer_list<uint16_t> params) {
    return send(m, command, std::vector<uint16_t>(params));
}

bool Commander::send(Module m, uint8_t command, const std::vector<uint16_t>& params) {
    auto bytes = encode(m, command, params);
    return t_.write(bytes.data(), bytes.size());
}

bool Commander::query(Module m, uint8_t command, size_t count, std::vector<uint16_t>& out) {
    auto head = encode(m, command, {});
    if (!t_.write(head.data(), head.size())) return false;
    std::vector<uint8_t> buf(2 * count);
    if (!t_.read(buf.data(), buf.size())) return false;
    out.resize(count);
    for (size_t i = 0; i < count; ++i) {
        out[i] = static_cast<uint16_t>((buf[2 * i] << 8) | buf[2 * i + 1]);
    }
    return true;
}

bool Commander::raw(const std::vector<uint8_t>& bytes) { return t_.write(bytes.data(), bytes.size()); }

}  // namespace tef668x
