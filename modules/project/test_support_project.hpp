// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/project/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <new>
#include <string_view>
#include <utility>
// Only this single-threaded test executable replaces ordinary allocations.
namespace {
std::size_t fail_after{};
std::size_t live_allocations{};
}
void* operator new(std::size_t n) {
    if (fail_after && --fail_after == 0) throw std::bad_alloc{};
    if (void* ptr = std::malloc(n ? n : 1)) {
        ++live_allocations;
        return ptr;
    }
    throw std::bad_alloc{};
}
void operator delete(void* ptr) noexcept {
    if (ptr) --live_allocations;
    std::free(ptr);
}
void operator delete(void* ptr, std::size_t) noexcept { ::operator delete(ptr); }

namespace slopigment::studio::project {
namespace {
using Buffer = std::vector<std::uint8_t>;
constexpr auto largest_id = std::numeric_limits<LayerId>::max();
constexpr auto unlimited = std::numeric_limits<std::size_t>::max();

Project sample() {
    return {2, 1, 300, 7, largest_id, 71, {
        {9, true, 65535, "A", {1, 2, 3, 0, 4, 5, 6, 127}},
        {7, false, 32769, "線画", {11, 12, 13, 14, 15, 16, 17, 18}},
        {largest_id, true, 0, "線画", {91, 92, 93, 255, 94, 95, 96, 99}}
    }};
}

Project previous() {
    return {1, 2, 72, 12, 16, 93, {{12, false, 373, "保存済み", {5, 4, 3, 2, 1, 0, 7, 8}}}};
}

Buffer save(const Project& p, std::size_t limit = default_byte_limit) {
    Buffer bytes{123};
    CHECK(encode(p, bytes, limit) == Error::None);
    return bytes;
}

Project open(std::span<const std::uint8_t> bytes, std::size_t limit = default_byte_limit) {
    Project p;
    CHECK(decode(bytes, p, limit) == Error::None);
    return p;
}

// Require failure before even the first heap request, and a usable old destination.
void reject_input(std::span<const std::uint8_t> bytes, Error expected,
                  std::size_t limit = default_byte_limit) {
    const auto old = previous();
    auto out = old;
    fail_after = 1;
    const auto result = decode(bytes, out, limit);
    const auto remaining = std::exchange(fail_after, 0);
    CHECK(remaining == 1 && result == expected && out == old);
}

void reject_project(const Project& p, Error expected, std::size_t limit = default_byte_limit) {
    const auto old = save(previous());
    auto out = old;
    fail_after = 1;
    const auto result = encode(p, out, limit);
    const auto remaining = std::exchange(fail_after, 0);
    CHECK(remaining == 1 && result == expected && out == old);
}

void wire_format() {
    constexpr LayerId id = 0x0102030405060708ull;
    const Project reference{2, 1, 300, id, largest_id, 42, {
        {id, false, 0x1234, "墨", {0x11, 0x22, 0x33, 0, 0x44, 0x55, 0x66, 0xff}}
    }};
    // Hand-authored v1 record. The CRC was computed independently of the codec.
    const Buffer golden{
        0x53, 0x4c, 0x50, 0x4a, 1, 0, 1, 1,
        2, 0, 0, 0, 1, 0, 0, 0, 0x2c, 1, 0, 0, 1, 0, 0, 0,
        8, 7, 6, 5, 4, 3, 2, 1, 255, 255, 255, 255, 255, 255, 255, 255,
        42, 0, 0, 0, 0, 0, 0, 0,
        8, 7, 6, 5, 4, 3, 2, 1, 0, 0x34, 0x12, 3, 0, 0xe5, 0xa2, 0xa8,
        0x11, 0x22, 0x33, 0, 0x44, 0x55, 0x66, 0xff, 0xf4, 0x7b, 0xf3, 0x76
    };
    CHECK(save(reference) == golden && open(golden) == reference);
    CHECK(save(open(golden)) == golden);
    CHECK(Project::paper_id == 0);
    CHECK(Project::paper_rgba == std::array<std::uint8_t, 4>{255, 255, 255, 255});
    CHECK(save(reference, golden.size()) == golden && open(golden, golden.size()) == reference);
    for (std::size_t limit : {std::size_t{0}, golden.size() - 1}) {
        reject_input(golden, Error::LimitExceeded, limit);
        reject_project(reference, Error::LimitExceeded, limit);
    }

    const auto change = [&](std::size_t offset, std::size_t n, std::uint8_t value, Error e) {
        auto bytes = golden;
        std::fill_n(bytes.data() + offset, n, value);
        reject_input(bytes, e, unlimited);
    };
    change(0, 1, 0, Error::BadMagic);
    change(4, 2, 0, Error::UnsupportedVersion);
    change(4, 2, 255, Error::UnsupportedVersion);
    change(6, 1, 2, Error::InvalidCanvas);
    change(7, 1, 0, Error::InvalidCanvas);
    change(8, 4, 0, Error::InvalidCanvas);
    change(8, 8, 255, Error::InvalidCanvas);
    change(20, 4, 0, Error::InvalidLayer);
    change(20, 4, 255, Error::LimitExceeded);
    change(24, 8, 0, Error::InvalidLayer);
    change(32, 8, 0, Error::InvalidLayer);
    change(40, 8, 0, Error::InvalidProjectId);
    change(48, 8, 0, Error::InvalidLayer);
    change(56, 1, 2, Error::InvalidLayer);
    change(59, 2, 255, Error::LimitExceeded);
    change(61, 1, 0xc0, Error::InvalidName);
    change(71, 1, 0, Error::ChecksumMismatch);
}

void reopen() {
    Project p{1, 1, 0, 2, 3, 87, {}};
    for (LayerId id = 1; id <= 3; ++id)
        p.layers.push_back({id, true, 65535, "", {0, 0, 0, 0}});
    p.layers.pop_back();
    const auto saved = save(p);
    const auto first = open(saved);
    auto second = open(saved);
    CHECK(first == p && second == p && !sample().next_layer_id());
    const Target prior{100, 0, first.selected_id}, live{101, 0, second.selected_id};
    CHECK(check_proposal(live, prior, false) == Verdict::Stale && second == p);
    CHECK(check_proposal(live, live, false) == Verdict::Ready);
    const auto next = second.next_layer_id();
    CHECK(next == 4);
    second.last_layer_id = *next;
    second.layers.push_back({*next, true, 65535, "", {1, 2, 3, 4}});
    CHECK(open(save(second)) == second && open(saved) == first);
}

void independent_edits() {
    const auto original = sample();
    const auto saved = save(original);
    for (std::size_t i = 0; i < original.layers.size(); ++i) {
        auto p = open(Buffer(saved)); // Input lifetime ends here.
        CHECK(p == original);
        auto& edited = p.layers[i];
        edited.rgba[1] ^= 0xff;
        edited.visible = !edited.visible;
        edited.opacity ^= 0x7fff;
        edited.name = "再編集";
        const auto next = open(save(p));
        CHECK(next == p && next.layers[i] != original.layers[i]);
        p.layers[i] = original.layers[i];
        CHECK(p == original && open(saved) == original);
    }
}

void damaged_records() {
    const auto good = save(sample());
    for (std::size_t n = 0; n < good.size(); ++n)
        reject_input(std::span{good}.first(n), Error::Truncated);
    auto changed = good;
    const auto old = previous();
    auto out = old;
    for (auto& byte : changed) {
        for (unsigned bit = 0; bit < 8; ++bit) {
            const auto mask = static_cast<std::uint8_t>(1u << bit);
            byte ^= mask;
            fail_after = 1;
            const auto result = decode(changed, out);
            const auto remaining = std::exchange(fail_after, 0);
            CHECK(remaining == 1 && result != Error::None && out == old);
            byte ^= mask;
        }
    }
    changed.push_back(0);
    reject_input(changed, Error::TrailingData);
    changed = good;
    std::copy_n(changed.data() + 48, 8, changed.data() + 70); // Duplicate second ID.
    reject_input(changed, Error::InvalidLayer);
    std::cout << "prefixes=" << good.size() << " single-bit changes=" << good.size() * 8 << '\n';
}

void boundaries() {
    Project p{1, 1, 0, 1, max_layers + 1, 11, {}};
    reject_project(p, Error::InvalidLayer);
    for (LayerId id = 1; id <= max_layers; ++id)
        p.layers.push_back({id, true, 1, std::string(max_name_bytes, 'x'), {0, 1, 2, 3}});
    CHECK(open(save(p)) == p);
    p.layers.push_back({max_layers + 1, true, 0, "", {0, 1, 2, 3}});
    reject_project(p, Error::LimitExceeded);

    p = sample();
    auto& layer = p.layers.back();
    layer.name.assign(max_name_bytes + 1, 'a');
    reject_project(p, Error::LimitExceeded);
    for (const char* name : {"", "e\xcc\x81", "\xf0\x90\x80\x80", "\xf4\x8f\xbf\xbf"}) {
        layer.name = name;
        CHECK(open(save(p)) == p);
    }
    for (const char* name : {"\x80", "\xc1\x81", "\xe0\x80\x80", "\xed\xa0\x80", "\xf0\x80\x80\x80",
                              "\xf4\x90\x80\x80", "\xf5\x80\x80\x80", "\xe3\x81", "\xc2 "}) {
        layer.name = name;
        reject_project(p, Error::InvalidName);
    }
    layer.name.assign("a\0b", 3);
    reject_project(p, Error::InvalidName);
    layer.name.clear();
    layer.rgba.push_back(0);
    reject_project(p, Error::InvalidLayer);
    layer.rgba.resize(7);
    reject_project(p, Error::InvalidLayer);
    layer.rgba.resize(8);
    layer.id = 0;
    reject_project(p, Error::InvalidLayer);
    layer.id = p.layers.front().id;
    reject_project(p, Error::InvalidLayer);
    layer.id = largest_id;
    p.selected_id = 2;
    reject_project(p, Error::InvalidLayer);
    p.selected_id = layer.id;
    --p.last_layer_id;
    reject_project(p, Error::InvalidLayer);
    ++p.last_layer_id;
    p.project_id = 0;
    reject_project(p, Error::InvalidProjectId);
    p.project_id = largest_id;
    p.width = 0;
    reject_project(p, Error::InvalidCanvas);
    p.width = max_side + 1;
    reject_project(p, Error::InvalidCanvas);
    p.width = p.height = max_side;
    reject_project(p, Error::LimitExceeded, unlimited);

    // Even a caller with SIZE_MAX cannot authorize a 4 GiB plane.
    auto bytes = save(sample());
    bytes[8] = bytes[12] = 0;
    bytes[9] = bytes[13] = 128;
    reject_input(bytes, Error::LimitExceeded, unlimited);
    bytes[9] = bytes[13] = 16;
    bytes[20] = 5;
    reject_input(bytes, Error::LimitExceeded);
    reject_input(bytes, Error::Truncated, max_bytes);
    bytes[20] = 9;
    reject_input(bytes, Error::LimitExceeded, unlimited);
}

template<class T, class Call>
std::size_t allocation_failures(const T& old, const T& good, Call call) {
    for (std::size_t i = 1; ; ++i) {
        auto out = old;
        const auto before = live_allocations;
        fail_after = i;
        const auto result = call(out);
        fail_after = 0;
        if (result == Error::None) {
            CHECK(i > 1 && out == good);
            return i - 1;
        }
        CHECK(result == Error::OutOfMemory && out == old && live_allocations == before);
        CHECK(call(out) == Error::None && out == good);
    }
}

void allocation_tests() {
    auto p = sample();
    for (auto& layer : p.layers) layer.name.append(128, 'z');
    const auto good = save(p);
    const auto writes = allocation_failures(save(previous()), good,
        [&](Buffer& out) { return encode(p, out); });
    const auto reads = allocation_failures(previous(), p,
        [&](Project& out) { return decode(good, out); });
    std::cout << "allocation failures: encode=" << writes << " decode=" << reads << '\n';
}

Project corners(std::uint32_t w, std::uint32_t h, std::size_t layers) {
    Project p{w, h, 600, 1, layers, 29, {}};
    const auto area = std::size_t{w} * h;
    for (std::size_t i = 0; i < layers; ++i) {
        auto& layer = p.layers.emplace_back();
        layer.id = layers - i;
        layer.visible = i % 2 == 0;
        layer.opacity = static_cast<std::uint16_t>(65535 - i * 1001);
        layer.name = "四隅";
        layer.rgba.resize(area * 4);
        std::uint8_t channel = 0;
        for (auto at : std::array<std::size_t, 4>{0, w - 1, area - w, area - 1}) {
            layer.rgba[at * 4] = static_cast<std::uint8_t>(layer.id);
            layer.rgba[at * 4 + 1] = ++channel;
            layer.rgba[at * 4 + 2] = 217;
            layer.rgba[at * 4 + 3] = static_cast<std::uint8_t>((channel - 1) * 85);
        }
    }
    return p;
}

void round_trip(std::uint32_t w, std::uint32_t h, std::size_t layers,
                std::size_t limit = default_byte_limit) {
    Project p;
    {
        auto bytes = save(corners(w, h, layers), limit);
        reject_input(std::span{bytes}.first(bytes.size() - 1), Error::Truncated, limit);
        CHECK(decode(bytes, p, limit) == Error::None);
        std::cout << w << 'x' << h << " layers=" << layers << " bytes=" << bytes.size() << '\n';
    }
    CHECK(p == corners(w, h, layers));
    for (auto& layer : p.layers) {
        layer.rgba[0] ^= 0xff;
        for (const auto& other : p.layers)
            if (layer.id != other.id) CHECK(other.rgba.front() == other.id);
        layer.rgba[0] ^= 0xff;
    }
}

} // namespace
} // namespace slopigment::studio::project
