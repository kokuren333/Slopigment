// SPDX-License-Identifier: Apache-2.0
#include "product/slpj/fixture.hpp"
#include "modules/project/wire.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <utility>

namespace slopigment::studio::slpj::test {
extern std::size_t fail_at, live_allocations;
constexpr auto maximum = std::numeric_limits<LayerId>::max();

// Independent bit-at-a-time CRC. Repair the file checksum so malformed
// structures also exercise their own checks instead of only the footer.
void put(Buffer& bytes, std::size_t at, std::uint64_t value, unsigned size) {
    for (unsigned i = 0; i < size; ++i) bytes.at(at + i) = static_cast<std::uint8_t>(value >> (8 * i));
}

void repair(Buffer& bytes) {
    std::uint32_t crc = 0xffffffffu;
    for (auto b : Bytes{bytes}.first(bytes.size() - 4)) {
        crc ^= b;
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (crc & 1 ? 0xedb88320u : 0);
    }
    put(bytes, bytes.size() - 4, ~crc, 4);
}

struct Live {
    Opened active{71, std::make_unique<integration::Session>(10, 65, 65)};
    integration::Session* owner = active.session.get();
    Target target{};
    Buffer before;
    integration::RequestId request{};
    Live() {
        stroke(*owner, 1, 1, 42);
        stroke(*owner, 63, 63, 43);
        CHECK(owner->undo().committed);
        target = owner->document().target();
        request = owner->prepare({target, integration::Kind::Advice, "local", "test", {}});
        CHECK(request);
        before = saved(owner->document());
    }
    void check() const {
        CHECK(active.session.get() == owner && active.project_id == 71);
        const auto& doc = owner->document();
        CHECK(doc.target() == target && owner->workspace().target() == target);
        CHECK(doc.undo_depth() == 1 && doc.redo_depth() == 1 && !doc.drawing());
        CHECK(owner->proposals().scope(request) && saved(doc) == before);
    }
    void reject(Bytes bytes, std::optional<Error> reason = {}, Limits limits = {},
                std::uint64_t document = 11) {
        fail_at = 1;
        const auto error = open(bytes, document, active, limits);
        const auto remaining = std::exchange(fail_at, 0);
        CHECK(remaining == 1 && error != Error::None && (!reason || error == *reason));
        check();
    }
};

void corrupt() {
    Live live;
    const auto good = unhex(SLPJ_V2);
    CHECK(open_next(good, 9, live.active) == Error::Stale);
    CHECK(open_next(good, UINT64_MAX, live.active) == Error::LimitExceeded);
    live.check();
    auto bytes = good;
    repair(bytes);
    CHECK(bytes == good);
    for (std::size_t i = 0; i < good.size(); ++i) live.reject(Bytes{good}.first(i));
    for (auto& b : bytes) {
        for (int n = 0; n < 8; ++n) {
            const auto mask = static_cast<std::uint8_t>(1u << n);
            b ^= mask;
            live.reject(bytes);
            b ^= mask;
        }
    }
    bytes.push_back(0);
    live.reject(bytes, Error::TrailingData);
    const auto change = [&](std::size_t offset, std::uint64_t value, unsigned size, Error reason) {
        auto copy = good;
        put(copy, offset, value, size);
        repair(copy);
        live.reject(copy, reason);
    };
    change(0, 0, 1, Error::BadMagic);
    change(4, 3, 2, Error::UnsupportedVersion);
    change(6, 1, 1, Error::Unsupported); // RGBA tag
    change(7, 0, 1, Error::Unsupported);
    change(8, 32769, 4, Error::InvalidCanvas);
    change(12, 0, 4, Error::InvalidCanvas);
    change(20, 0, 4, Error::InvalidLayer);
    change(20, 257, 4, Error::LimitExceeded);
    change(24, 8, 8, Error::InvalidLayer);
    change(32, 7, 8, Error::InvalidLayer);
    change(40, 0, 8, Error::InvalidProjectId);
    change(48, 32, 2, Error::Unsupported);
    change(50, 1, 2, Error::Unsupported);
    change(52, 0, 4, Error::InvalidLayer);
    change(52, 2, 4, Error::InvalidLayer);
    change(52, maximum, 4, Error::LimitExceeded);
    change(56, 0, 8, Error::InvalidLayer);
    change(64, 4, 2, Error::Unsupported);
    change(68, 1025, 4, Error::LimitExceeded);
    change(72, maximum, 4, Error::InvalidLayer);
    change(76, 0, 1, Error::InvalidName);
    change(76, 0x80a0ed, 3, Error::InvalidName); // surrogate
    change(79, 2, 2, Error::InvalidLayer);
    change(81, 1, 2, Error::InvalidLayer);
    change(83, maximum, 4, Error::InvalidLayer);
    change(83, 8192, 4, Error::InvalidLayer); // edge padding not allowed
    change(87, 2, 2, Error::ChecksumMismatch);
    change(91, 0, 4, Error::ChecksumMismatch);
    change(95, 0x0102030405060708ull, 8, Error::InvalidLayer);
    live.reject(good, Error::LimitExceeded, {good.size() - 1});
    live.reject(good, Error::LimitExceeded, {good.size(), 8191});
    live.reject(good, Error::InvalidRequest, {}, 0);
    live.reject(good, Error::Stale, {}, 10);
    live.reject(good, Error::InvalidProjectId, {}, 0x2011223344556677ull);

    // Duplicate and descending tile coordinates with valid per-tile CRCs.
    const LayerModel::InitialLayer layer[]{{{8}}};
    core::RasterSnapshot raw(65, 1, layer, 8, 8);
    raw.insert_tile(8, 0, 0, {42});
    raw.insert_tile(8, 1, 0, {43});
    bytes = saved(raw);
    CHECK(bytes.size() == 234);
    std::rotate(bytes.begin() + 76, bytes.begin() + 216, bytes.end() - 4);
    repair(bytes);
    live.reject(bytes, Error::InvalidLayer);
    bytes = saved(raw);
    bytes.resize(216 + 140 + 4);
    std::copy_n(bytes.begin() + 76, 140, bytes.begin() + 216);
    repair(bytes);
    live.reject(bytes, Error::InvalidLayer);
    std::cout << "prefixes=" << good.size() << " single-bit=" << good.size() * 8 << '\n';
}

#ifdef SLPJ_V3
void color_tile_budget() {
    // 1x64 clipped tiles cost only 512 bytes on disk, 32 KiB in memory.
    // A ninth layer that adds one more tile crosses the global cap even
    // though each individual layer and the combined byte budget still fit.
    auto bytes = unhex(SLPJ_V3);
    bytes.resize(56);
    put(bytes, 8, 1, 4);
    put(bytes, 12, 32768, 4);
    put(bytes, 20, 9, 4);
    put(bytes, 24, 9, 8);
    put(bytes, 32, 9, 8);
    put(bytes, 52, 4096, 4);
    Buffer tile(8+512+4);
    put(tile, 4, 512, 4);
    put(tile, 8, 1, 2);
    put(tile, 14, 2, 2);
    for (unsigned id=1; id<=9; ++id) {
        const auto at = bytes.size();
        bytes.resize(at+20);
        put(bytes, at, id, 8);
        put(bytes, at+8, 5, 2);
        put(bytes, at+10, 65535, 2);
        if (id==9) break;
        put(bytes, at+16, 512, 4);
        for (unsigned y=0; y<512; ++y) {
            put(tile, 2, y, 2);
            repair(tile);
            bytes.insert(bytes.end(), tile.begin(), tile.end());
        }
    }
    bytes.resize(bytes.size()+4);
    repair(bytes);
    constexpr std::size_t budget = 4096u*32768u;
    project::wire::Index index;
    CHECK(project::wire::inspect(bytes, index, bytes.size(), budget)==Error::None);
    Live live;
    live.reject(bytes,Error::LimitExceeded,{bytes.size(),budget-1});
    bytes.resize(bytes.size()-4);
    put(bytes, bytes.size()-4, 1, 4);
    put(bytes, 52, 4097, 4);
    bytes.insert(bytes.end(), tile.begin(), tile.end());
    bytes.resize(bytes.size()+4);
    repair(bytes);
    live.reject(bytes, Error::LimitExceeded);
}
#endif

void unsupported_and_busy() {
    Live live;
    live.reject(unhex(SLPJ_V1), Error::Unsupported);
    project::Project p{1,1,0,1,2,71,{{1,true,65535,"",{0,0,0,1}}, {2,false,0,"",{0,0,0,0}}}};
    Buffer bytes;
    for (auto& layer : p.layers) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
            layer.rgba[channel] = 1;
            CHECK(project::encode(p, bytes) == Error::None);
            live.reject(bytes, Error::Unsupported);
            project::Project recovered;
            CHECK(project::decode(bytes, recovered) == Error::None && recovered == p);
            layer.rgba[channel] = 0;
        }
    }
    CHECK(project::encode(p, bytes) == Error::None);
    live.reject(bytes, Error::LimitExceeded, {bytes.size(), 0});
    const auto good = unhex(SLPJ_V2);
    auto& s = *live.owner;
    const auto& doc = s.document();
    const auto old = bytes;
    for (auto mode : {project::Structure::Pages, project::Structure::Text, project::Structure::Cels,
                      project::Structure::Masks, project::Structure::Other, project::Structure{32}})
        CHECK(encode(doc, 71, bytes, {}, mode) == Error::Unsupported && bytes == old);
    for (auto id : {std::uint64_t{0}, doc.target().document})
        CHECK(encode(doc, id, bytes) == Error::InvalidProjectId && bytes == old);
    CHECK(encode(doc, 71, bytes, {live.before.size() - 1}) == Error::LimitExceeded && bytes == old);
    CHECK(encode(doc, 71, bytes, {live.before.size(), 0}) == Error::LimitExceeded && bytes == old);
    try { (void)doc.snapshot(8191); CHECK(false); } catch (const std::length_error&) {}
    for (auto pressure : {std::uint16_t{0}, std::uint16_t{32123}}) {
        CHECK(s.mapped_ink({Event::Begin, 1, {3, 4, pressure, true}}, {}).verdict == Verdict::Ready);
        CHECK(!doc.snapshot() && doc.drawing());
        CHECK(encode(doc, 71, bytes) == Error::Busy && bytes == old);
        CHECK(open(good, 11, live.active) == Error::Busy && live.active.session.get() == &s);
        CHECK(doc.drawing() && s.capture_lost());
        live.check();
    }
    integration::SessionOptions invalid;
    invalid.viewport.width = 0;
    CHECK(open(good, 11, live.active, {}, invalid) == Error::InvalidRequest);
    live.check();
    CHECK(s.redo().committed && s.undo().committed && saved(doc) == live.before);
}

void initialization() {
    const LayerModel::InitialLayer layers[]{{{3}}, {{1}}};
    CHECK(rejects([&] { core::RasterSnapshot invalid(0, 1, layers, 3, 3); }));
    CHECK(rejects([&] { core::RasterSnapshot invalid(1, 1, layers, 3, 2); }));
    CHECK(rejects([&] { core::RasterSnapshot invalid(1, 1, layers, 2, 3); }));
    for (auto id : {0, 1, 2, 3, 4}) {
        LayerModel::InitialLayer invalid[]{{{1}}, {{static_cast<LayerId>(id)}}};
        if (id == 2) invalid[1].name = std::string_view("a\0b", 3);
        if (id == 3) invalid[1].name = "\xff";
        CHECK(rejects([&] { core::RasterSnapshot bad(1, 1, invalid, 1, 3); }));
    }
    core::RasterSnapshot raw(65, 65, layers, 1, 3);
    CHECK(rejects([&] { raw.lock_layer(0); }));
    CHECK(rejects([&] { raw.insert_tile(4, 0, 0, {}); }));
    CHECK(rejects([&] { raw.insert_tile(1, 0, -1, {}); }));
    CHECK(rejects([&] { raw.insert_tile(1, std::numeric_limits<int>::max(), 0, {}); }));
    CHECK(rejects([&] { raw.insert_tile(1, 1, 0, {0, 1}); }));
    Canvas::Tile tile{};
    tile[64] = 1;
    CHECK(rejects([&] { raw.insert_tile(1, 0, 1, tile); }));
    CHECK(raw.layers().canvas(1).tile_count() == 0);
    raw.insert_tile(1, 1, 1, {1234});
    CHECK(rejects([&] { raw.insert_tile(1, 1, 1, {}); }));
    CHECK(raw.layers().canvas(1).alpha(64, 64) == 1234);
    integration::Session session(47, std::move(raw));
    auto copy = session.document().snapshot();
    CHECK(rejects([&] { copy->insert_tile(1, 0, 0, {12}); }));
    CHECK(rejects([&] { copy->lock_layer(1); }));
    CHECK(rejects([&] { integration::Session same(47, std::move(*copy)); }));
    CHECK(session.document().layers().canvas(1).alpha(64,64) == 1234);

    const std::string name(project::max_name_bytes, 'x');
    std::array<LayerModel::InitialLayer, project::max_layers + 1> many{};
    for (std::size_t i = 0; i < many.size(); ++i) many[i] = {{i + 1}, name};
    core::RasterSnapshot maximum_layers(32768, 32768, std::span{many}.first(256), 256, 300);
    const auto good = saved(maximum_layers);
    Opened opened;
    CHECK(open(good, 17, opened, {good.size(), 0}) == Error::None && saved(opened.session->document()) == good);
    core::RasterSnapshot too_many(1, 1, many, 1, 257);
    Buffer bytes = good;
    CHECK(encode(too_many, 71, bytes) == Error::LimitExceeded && bytes == good);
    const std::string longer = name + "y";
    many[0].name = longer;
    core::RasterSnapshot too_long(1, 1, std::span{many}.first(1), 1, 1);
    CHECK(encode(too_long, 71, bytes) == Error::LimitExceeded && bytes == good);
}

void allocation_failures() {
    Live live;
    const auto good = unhex(SLPJ_V2);
    const auto until_success = [](auto operation, auto check_failure) {
        for (std::size_t i = 1; i < 1024; ++i) {
            const auto baseline = live_allocations;
            fail_at = i;
            const auto result = operation();
            fail_at = 0;
            if (result == Error::None) {
                CHECK(i > 1);
                return i - 1;
            }
            CHECK(result == Error::OutOfMemory && live_allocations == baseline);
            check_failure();
        }
        throw std::runtime_error("no successful retry");
    };
    Buffer bytes = good;
    const auto writes = until_success([&] { return encode(live.owner->document(), 71, bytes); },
                                      [&] { CHECK(bytes == good); live.check(); });
    CHECK(bytes == live.before);
    const auto reads = until_success([&] { return open(good, 11, live.active); }, [&] { live.check(); });
    CHECK(saved(live.active.session->document(), live.active.project_id) == good);
#ifdef SLPJ_V3
    Live fallback;
    const auto color = unhex(SLPJ_V3);
    until_success([&] { return open(color,47,fallback.active); }, [&] { fallback.check(); });
    const auto& doc = fallback.active.session->document();
    const auto project = fallback.active.project_id;
    std::optional<core::RasterSnapshot> frozen;
    CHECK(freeze(live.active.session->document(),frozen)==Error::None);
    const auto previous = saved(*frozen);
    until_success([&] { return freeze(doc,frozen); }, [&] {
        CHECK(saved(doc,project)==color && frozen && saved(*frozen)==previous);
    });
    CHECK(frozen && frozen->source()==doc.target());
    bytes = good;
    until_success([&] { return encode(*frozen,project,bytes); }, [&] {
        CHECK(bytes==good && saved(doc,project)==color);
    });
    CHECK(bytes==color);
#endif
    std::cout << "allocation failures encode=" << writes << " open=" << reads << '\n';
}
} // namespace slopigment::studio::slpj::test

int main() try {
    using namespace slopigment::studio::slpj::test;
    corrupt();
#ifdef SLPJ_V3
    color_tile_budget();
#endif
    unsupported_and_busy();
    initialization();
    allocation_failures();
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
