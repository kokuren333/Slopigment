// SPDX-License-Identifier: Apache-2.0
#include "product/generation/sharedsession/transport.hpp"
#include "product/generation/sharedsession/tools.hpp"
#include <algorithm>
#include <array>

namespace slopigment::studio::sharedsession {
bool valid_id(string_view id) {
    return id.size() == id_size && id.find_first_not_of("0123456789abcdef") == id.npos;
}

bool send_frame(Stream& peer, string_view text, Budget budget) {
    if (text.empty() || text.size() > max_frame) return false;
    const auto n = text.size();
    const std::array<char,4> size{char(n>>24),char(n>>16),char(n>>8),char(n)};
    return peer.write(size,budget) && peer.write({text.data(),n},budget);
}

string read_frame(Stream& peer, Budget budget) {
    std::array<char,4> size;
    if (!peer.read(size,budget)) return {};
    std::size_t n{};
    for (unsigned char c : size) n = (n << 8) | c;
    if (!n || n > max_frame) return {};
    string text(n,'\0');
    return peer.read(text,budget) ? text : string{};
}
} // namespace slopigment::studio::sharedsession
