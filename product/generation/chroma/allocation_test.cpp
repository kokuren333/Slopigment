// SPDX-License-Identifier: Apache-2.0
#include "product/generation/chroma/test.hpp"
#include <cstdlib>
#include <iostream>
#include <new>

// Single-threaded test binary only. Deny every ordinary allocation starting
// at one specified call, so restoring a partially edited layer must not allocate.
namespace {
std::size_t left{};
std::ptrdiff_t outstanding{};
bool testing{};
struct DenyAfter {
    explicit DenyAfter(std::size_t n) { left = n; testing = true; }
    ~DenyAfter() { testing = false; }
};
} // namespace

void* operator new(std::size_t bytes) {
    if (testing && !left) throw std::bad_alloc{};
    if (testing) --left;
    if (void* p = std::malloc(bytes ? bytes : 1)) {
        ++outstanding;
        return p;
    }
    throw std::bad_alloc{};
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept {
    if (p) --outstanding;
    std::free(p);
}
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }

namespace slopigment::studio::chroma_test {
namespace {
enum class Case { First, Adopt, Recreate, Start, Continue, Finish };
std::size_t sweep(Case op) {
    for (std::size_t n = 0; n < 128; ++n) {
        Session s(60, 68, 3);
        const auto& doc = s.document();
        dot(s, 2, 1, 17000);
        if (op == Case::Continue || op == Case::Finish) {
            const auto top = add(s, {1, 1, {60, 70, 80, 77}}, 2, 1);
            select(s, top);
        }
        if (op != Case::First) {
            add(s, {1, 1, {101, 34, 5, 203}}, 5, 1);
            CHECK(s.undo().committed && doc.redo_depth() == 1);
        }
        const auto start = doc.target();
        const auto depth = doc.undo_depth(), bytes = doc.history_bytes();
        const auto issued = doc.layers().last_layer_id();
        const auto original = raw(doc, start.layer);
        const auto was_color = has_color(doc);
        const auto count = doc.layers().layer_count();
        Placement p{start, 63, 1, {2, 1, {255, 0, 0, 64, 99, 132, 47, 255}}};
        if (op == Case::First)
            p = {start, 0, 0, {68, 3, std::vector<std::uint8_t>(68 * 3 * 4, 173)}};
        set_paint(s, {green, 22000, 64003, true});
        if (op == Case::Continue || op == Case::Finish) {
            CHECK(!s.mapped_ink({Event::Begin, 9, {2, 1, 51203, true}}, {}).damage.empty());
            CHECK(raw(doc, start.layer) != original);
        }

        core::Result r{Verdict::Invalid};
        try {
            DenyAfter deny(n);
            if (op == Case::First || op == Case::Adopt) r = accept(s, p);
            if (op == Case::Recreate) r = s.redo();
            if (op == Case::Start) r = s.mapped_ink({Event::Begin, 9, {63, 1, 65535, true}}, {2});
            if (op == Case::Continue) r = s.mapped_ink({Event::Move, 9, {65, 1, 32111, true}}, {});
            if (op == Case::Finish) r = s.mapped_ink({Event::End, 9, {65, 1, 32111, true}}, {});
        } catch (const std::bad_alloc&) {
            CHECK(!doc.drawing() && !s.workspace().drawing() && !doc.pending_bytes());
            CHECK(doc.target() == start && s.workspace().target() == start);
            CHECK(doc.layers().last_layer_id() == issued && doc.layers().layer_count() == count);
            CHECK(raw(doc, start.layer) == original && was_color == has_color(doc));
            CHECK(doc.undo_depth() == depth && doc.history_bytes() == bytes);
            if (op == Case::First) {
                CHECK(!doc.redo_depth() && accept(s, p).committed && *doc.undo_layer() == issued + 1);
                continue;
            }
            CHECK(doc.redo_depth() == 1);
            CHECK(s.redo().committed && layer_pixel(doc, *doc.undo_layer(), 5, 1) ==
                  color::from_srgb8({101, 34, 5, 203}));
            CHECK(s.undo().committed && raw(doc, start.layer) == original);
            continue;
        }
        CHECK(n && r.verdict == Verdict::Ready);
        if (doc.drawing()) {
            DenyAfter deny(0);
            r = s.mapped_ink({Event::End, 9, {}}, {});
        }
        CHECK(r.committed);
        {
            DenyAfter deny(0);
            r = s.undo();
        }
        CHECK(r.committed && raw(doc, start.layer) == original);
        if (op == Case::Start || op == Case::Continue || op == Case::Finish) {
            DenyAfter deny(0);
            r = s.redo();
        }
        CHECK(r.committed);
        return n;
    }
    CHECK(false);
    return 0;
}
} // namespace

void allocation_checks() {
    const auto baseline = outstanding;
    const auto first = sweep(Case::First), adopt = sweep(Case::Adopt), recreate = sweep(Case::Recreate);
    const auto start = sweep(Case::Start), move = sweep(Case::Continue), end = sweep(Case::Finish);
    CHECK(outstanding == baseline);
    std::cout << "allocation failures checked (first, accept, redo, begin, move, end) "
              << first << ' ' << adopt << ' ' << recreate << ' ' << start << ' ' << move << ' ' << end << '\n';
}
} // namespace slopigment::studio::chroma_test
