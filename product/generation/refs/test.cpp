// SPDX-License-Identifier: Apache-2.0
#include "product/generation/refs/refs.hpp"
#include "test_support.hpp"
#include <limits>
#include <type_traits>
#include <utility>

using namespace slopigment::studio;
using namespace slopigment::studio::creative;
using gui::RgbaImage;
using Bytes = std::vector<std::uint8_t>;

void decode_tests();
namespace {
Job draft() {
    return {{{12, 0, 1}, {0, 0, 4, 3}, "光を描く\n☀", "ink-1.0", "low", true},
            Mode::Canvas, 4, 3, {}, {}};
}

RgbaImage blank(int w, int h) {
    return {w, h, Bytes(std::size_t(w)*h*4)};
}

void jobs() {
    constexpr int low = std::numeric_limits<int>::min(), high = std::numeric_limits<int>::max();
    auto job = draft();
    validate(job);
    for (auto mode : {Mode::Canvas, Mode::Background}) {
        job.mode = mode;
        validate(job);
        job.context = blank(4, 3);
        validate(job);
        job.request.region.left = 1;
        job.context = blank(3, 3);
        CHECK(rejects([&] { validate(job); }));
        job = draft();
    }

    job.mode = Mode::Paint;
    job.request.region = {1, 2, 3, 3};
    validate(job);
    job.mode = Mode::Retouch;
    CHECK(rejects([&] { validate(job); }));
    job.context = blank(2, 1);
    validate(job);
    job.context = blank(1, 2);
    CHECK(rejects([&] { validate(job); }));
    job.context = blank(4, 3);
    CHECK(rejects([&] { validate(job); }));
    job.context = blank(2, 1);
    job.context->rgba.pop_back();
    CHECK(rejects([&] { validate(job); }));
    job.context.reset();
    job.mode = static_cast<Mode>(42);
    CHECK(rejects([&] { validate(job); }));
    job.mode = Mode::Paint;
    for (slopigment::Bounds bad : std::vector<slopigment::Bounds>{
             {}, {-1, 0, 4, 3}, {0, -1, 4, 3}, {1, 0, 1, 2}, {0, 2, 1, 2},
             {2, 0, 1, 1}, {0, 2, 1, 1}, {0, 0, 5, 3}, {0, 0, 4, 4}, {low, low, high, high}}) {
        job.request.region = bad;
        CHECK(rejects([&] { validate(job); }));
    }
    for (int n : {low, -1, 0, 1, 32768, 32769, high}) {
        job = draft();
        job.width = job.height = n;
        job.request.region = {0, 0, n, n};
        CHECK(rejects([&] { validate(job); }) == (n < 1 || n > 32768));
    }
    job = draft();
    job.request.target.document = 0;
    CHECK(rejects([&] { validate(job); }));
    job.request.target = {1, 2, 0};
    CHECK(rejects([&] { validate(job); }));
    job = draft();
    job.references.assign(3, blank(1, 1));
    validate(job);
    job.references.push_back(blank(1, 1));
    CHECK(rejects([&] { validate(job); }));
    for (const auto& bad : std::vector<RgbaImage>{
             {}, {-1, 1, {}}, {0, 1, {}}, {high, high, {}}, {low, 1, {}}, {1, 1, {0, 0, 0}},
             {1, 1, {0, 0, 0, 0, 0}}, blank(4097, 1), blank(1, 4097)}) {
        job.references = {bad};
        CHECK(rejects([&] { validate(job); }));
        CHECK(rejects([&] { (void)thumbnail(bad, 32); }));
        ReferenceSet set;
        CHECK(rejects([&] { set.add(bad); }));
        CHECK(!set.size());
    }
}

void text() {
    auto job = draft();
    for (const auto& bad : std::vector<std::string>{
             "", " \n　", "\xC0\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xE3\x81",
             "x\xE2\x80\xAE", "x\t", std::string("x\0y", 3), std::string(16385, 'x')}) {
        job.request.prompt = bad;
        CHECK(rejects([&] { validate(job); }));
        CHECK(rejects([&] { (void)ReferenceSet{}.freeze(job); }));
    }
    job.request.prompt = std::string(16384, 'x');
    job.request.model = std::string(79, 'a');
    job.request.effort = std::string(48, 'b');
    validate(job);
    job.request.effort += 'b';
    CHECK(rejects([&] { validate(job); }));
    job = draft();
    job.request.prompt = "一\r\n二";
    CHECK(rejects([&] { validate(job); }));
    validate(*ReferenceSet{}.freeze(job));
    for (const auto& bad : std::vector<std::string>{
             "", "-switch", ".file", "a..b", "a/b", "name x", "x\n", "モデル", std::string(80, 'x')}) {
        job = draft();
        job.request.model = bad;
        CHECK(rejects([&] { validate(job); }));
        job = draft();
        job.request.effort = bad;
        CHECK(rejects([&] { validate(job); }));
    }
}

void thumbnails() {
    RgbaImage src{2, 1, {255, 0, 0, 255, 0, 255, 255, 0}};
    CHECK(thumbnail(src, 1).rgba == Bytes({255, 0, 0, 128}));
    auto original = thumbnail(src, 64);
    CHECK(original.width == 2 && original.height == 1);
    CHECK(original.rgba == Bytes({255, 0, 0, 255, 0, 0, 0, 0}) && src.rgba[5] == 255);
    CHECK(thumbnail({2, 1, {0, 0, 0, 255, 255, 255, 255, 255}}, 1).rgba ==
          Bytes({188, 188, 188, 255}));
    CHECK(thumbnail({3, 1, {255, 0, 0, 0, 0, 255, 0, 1, 0, 0, 255, 0}}, 1).rgba ==
          Bytes({0, 0, 0, 0}));
    CHECK(thumbnail({3, 1, {255, 0, 0, 255, 0, 255, 0, 0, 0, 0, 255, 128}}, 2).rgba ==
          Bytes({255, 0, 0, 170, 0, 0, 255, 85}));
    auto portrait = thumbnail(blank(3, 5), 3);
    CHECK(portrait.width == 2 && portrait.height == 3);
    auto strip = thumbnail(blank(4096, 1), 2);
    CHECK(strip.width == 2 && strip.height == 1);
    for (int bad : {-1, 0, 4097, std::numeric_limits<int>::max()})
        CHECK(rejects([&] { (void)thumbnail(src, bad); }));
}

void snapshots() {
    ReferenceSet set;
    auto d = draft();
    CHECK(set.freeze(d)->references.empty());
    RgbaImage first{2, 1, {1, 2, 3, 4, 9, 8, 7, 0}};
    set.add(first);
    first.rgba[0] = 200;
    auto bytes = gui::encode_rgba_png(RgbaImage{1, 1, {22, 3, 1, 255}});
    set.add(bytes);
    bytes.clear();
    CHECK(rejects([&] { set.add(bytes); }));
    CHECK(set.size() == 2);
    set.add(RgbaImage{1, 1, {33, 0, 0, 255}});
    CHECK(rejects([&] { set.add(first); }));
    CHECK(rejects([&] { set.remove(3); }));
    CHECK(rejects([&] { set.reorder(0, 3); }));
    CHECK(rejects([&] { set.reorder(std::size_t(-1), 1); }));
    CHECK(rejects([&] { (void)set.thumbnail(3, 1); }));
    CHECK(set.size() == 3 && set.thumbnail(0, 2).rgba == Bytes({1, 2, 3, 4, 0, 0, 0, 0}));
    set.reorder(0, 2);
    set.reorder(2, 2);
    d.mode = Mode::Retouch;
    d.request.region = {2, 2, 4, 3};
    d.context = first;
    CHECK(rejects([&] { validate(d); })); // hidden color in crop
    d.request.prompt = "一\r\n二";
    const auto frozen = set.freeze(d);
    static_assert(std::is_same_v<decltype(*frozen), const Job&>);
    validate(*frozen);
    CHECK(frozen->request.prompt == "一\n二" && d.request.prompt == "一\r\n二");
    CHECK(frozen->context->rgba == Bytes({200, 2, 3, 4, 0, 0, 0, 0}) && d.context->rgba[4] == 9);
    CHECK(frozen->references[0].rgba[0] == 22 && frozen->references[1].rgba[0] == 33 &&
          frozen->references[2].rgba[0] == 1);
    d.context->rgba[0] = 100;
    d.request.prompt = "別の依頼";
    ++d.request.target.revision;
    set.reorder(2, 0);
    set.remove(1);
    CHECK(set.size() == 2 && set.thumbnail(0, 2).rgba[0] == 1 && set.thumbnail(1, 1).rgba[0] == 33);
    CHECK(frozen->context->rgba[0] == 200 && frozen->references.size() == 3 &&
          frozen->references[0].rgba[0] == 22 && frozen->request.target.revision == 0 &&
          frozen->request.prompt == "一\n二");
    Job modified = *frozen;
    CHECK(rejects([&] { (void)set.freeze(modified); }));
    modified.references.back().rgba[5] = 77;
    CHECK(rejects([&] { validate(modified); }));
    validate(*frozen);
}

void budgets() {
    auto job = draft();
    job.width = 4096;
    job.height = 2048;
    job.request.region = {0, 0, job.width, job.height};
    job.references.push_back(blank(4096, 4096));
    job.context = blank(4096, 2048);
    validate(job); // exactly 16 + 8 megapixels, including context
    job.references.push_back(blank(1, 1));
    CHECK(rejects([&] { validate(job); }));
    job.references.push_back(std::move(*job.context));
    job.context.reset();
    CHECK(rejects([&] { validate(job); }));
    job.references.erase(job.references.begin()+1);
    validate(job);
    ReferenceSet set;
    set.add(job.references[0]);
    job.references.clear();
    job.context = blank(4096, 2048);
    set.add(blank(1, 1));
    CHECK(rejects([&] { (void)set.freeze(job); }));
    CHECK(rejects([&] { set.add(*job.context); }));
    CHECK(set.size() == 2);
    set.remove(1);
    set.add(*job.context);
    CHECK(rejects([&] { set.add(gui::encode_rgba_png(blank(1, 1))); }));
    CHECK(set.size() == 2);
}
} // namespace

int main() {
    jobs();
    text();
    thumbnails();
    snapshots();
    decode_tests();
    budgets();
}
