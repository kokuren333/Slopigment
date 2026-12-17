// SPDX-License-Identifier: Apache-2.0
#include "modules/pixel/module.hpp"
#include "pixel_examples.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <vector>

#ifdef NDEBUG
#error wave_pixel_test requires checks in Release
#endif

namespace slopigment::studio::pixel {
namespace {
using sprite::Cell;
using sprite::Document;
using sprite::Index;
using sprite::IndexedRegion;
using sprite::Rgba;
using color::Rgba16;
constexpr auto read = sprite::Access::Read;

Target target(const Document& doc) {
    return {examples::document, doc.revision(), doc.layers().front().id};
}

PalettePlan plan_for(const Document& doc, std::variant<Reorder, Remap> command,
                     std::span<const int> reserved = {}) {
    const auto live = target(doc);
    auto result = prepare(doc, live, {live, command, reserved}, read, Origin::Human);
    CHECK(result.status == Status::Ok && result.plan);
    return std::move(*result.plan);
}

bool same_area(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

void round_trip(const PalettePlan& plan, const IndexedRegion& before, const IndexedRegion& after) {
    CHECK(same_area(before.area, after.area));
    CHECK(before.indices.size() == after.indices.size());
    for (std::size_t i = 0; i < before.indices.size(); ++i) {
        const auto a = before.indices[i], b = after.indices[i];
        CHECK(plan.old_to_new()[a] == b && plan.new_to_old()[b] == a);
        CHECK(plan.before_palette()[a] == plan.after_palette()[b]);
        CHECK((a == plan.transparent_index()) == (b == plan.transparent_index()));
    }
    auto work = after;
    CHECK(plan.remap(work, Direction::Inverse) == Status::Ok);
    CHECK(same_area(work.area, before.area) && work.indices == before.indices);
    CHECK(plan.remap(work) == Status::Ok && work.indices == after.indices);
}

void catalog_examples() {
    namespace ex = examples;
    CHECK(ex::ids[0] == Reorder::id && ex::ids[1] == Remap::id);
    CHECK(operations_json().find(ex::ids[0]) != std::string_view::npos);
    CHECK(operations_json().find(ex::ids[1]) != std::string_view::npos);
    auto fixture = std::make_unique<Document>(ex::size_px[0], ex::size_px[1],
                                               ex::palette, ex::transparent);
    const auto cell = ex::cell;
    const Bounds area{0, 0, fixture->width(), fixture->height()};
    fixture->put_indices(cell, area, ex::before);
    sprite::Host host(ex::document, std::move(fixture));
    const auto& doc = *host.document();
    const auto archive = doc.save();
    for (const auto& request : ex::requests) {
        for (const auto origin : {Origin::Human, Origin::Assistant, Origin::Automation}) {
            auto result = prepare(doc, target(doc), request, read, origin);
            CHECK(result.status == Status::Ok && result.plan);
            CHECK(status_id(result.status) == ex::expected && doc.revision() == ex::revision);
            const auto& plan = *result.plan;
            CHECK(!plan.identity() && plan.target() == target(doc));
            CHECK(std::ranges::equal(plan.before_palette(), doc.palette()));
            CHECK(std::ranges::equal(plan.new_to_old(), ex::order));
            CHECK(std::ranges::equal(plan.old_to_new(), ex::remap));
            const auto region = plan.region(doc, target(doc), cell, area);
            CHECK(region.status == Status::Ok && region.edit && region.edit->source == cell);
            CHECK(std::ranges::equal(region.edit->before.indices, ex::before));
            CHECK(std::ranges::equal(region.edit->after.indices, ex::after));
            auto undo = region.edit->after;
            CHECK(plan.remap(undo, ex::undo) == Status::Ok);
            CHECK(std::ranges::equal(undo.indices, ex::restored));
            round_trip(plan, region.edit->before, region.edit->after);
        }
    }
    const Request invalid{target(doc), Remap{ex::rejected_mapping}};
    const auto rejected = prepare(doc, target(doc), invalid, read, Origin::Assistant);
    CHECK(!rejected.plan && status_id(rejected.status) == ex::rejected);
    CHECK(status_id(static_cast<Status>(-1)).empty());
    CHECK(doc.save() == archive && doc.undo_count() == 1 && doc.redo_count() == 0);
}

void invalid_requests() {
    Document doc(3, 1, examples::palette, examples::transparent);
    const auto live = target(doc);
    const auto snapshot = doc.save();
    const auto reject = [&](Status expected, Request request, sprite::Access access = read,
                            Origin origin = Origin::Assistant) {
        const auto result = prepare(doc, live, request, access, origin);
        CHECK(result.status == expected && !result.plan);
    };
    constexpr int missing[]{0, 1, 2, 3}, extra[]{0, 1, 2, 3, 4, 5}, repeated[]{0, 1, 2, 3, 3};
    constexpr int negative[]{0, 1, 2, 3, -1}, overflow[]{0, 1, 2, 3, 256}, move[]{0, 2, 1, 3, 4};
    constexpr int bad_pin[]{5}, twice[]{1, 1}, fixed[]{3};
    const Remap valid{examples::remap};
    reject(Status::WrongSize, {live, Reorder{}});
    reject(Status::WrongSize, {live, Remap{missing}});
    reject(Status::WrongSize, {live, Reorder{extra}});
    reject(Status::DuplicateIndex, {live, Reorder{repeated}});
    reject(Status::InvalidIndex, {live, Remap{negative}});
    reject(Status::InvalidIndex, {live, Reorder{overflow}});
    reject(Status::TransparentMoved, {live, Remap{move}});
    reject(Status::TransparentMoved, {live, Reorder{move}});
    reject(Status::ReservedMoved, {live, valid, fixed});
    reject(Status::DuplicateIndex, {live, valid, twice});
    reject(Status::InvalidIndex, {live, valid, bad_pin});
    reject(Status::WrongSize, {live, valid, extra});
    reject(Status::Unsupported, {live, valid, {}, 2});
    reject(Status::InvalidTarget, {{0, 0, live.layer}, valid});
    reject(Status::InvalidTarget, {{live.document, 0, 0}, valid});
    reject(Status::Stale, {{live.document + 1, 0, live.layer}, valid});
    reject(Status::Stale, {{live.document, 1, live.layer}, valid});
    reject(Status::Stale, {{live.document, 0, live.layer + 1}, valid});
    reject(Status::Denied, {live, valid}, sprite::Access::Edit);
    reject(Status::Denied, {live, valid}, read, static_cast<Origin>(-1));
    const Target fake{live.document, 0, 999};
    CHECK(prepare(doc, fake, {fake, valid}, read, Origin::Human).status == Status::InvalidTarget);
    CHECK(doc.save() == snapshot && !doc.undo_count() && !doc.redo_count());
}

void guard_live_state() {
    Document doc(5, 1, examples::palette, examples::transparent);
    const auto layer = doc.add_layer();
    const auto frame = doc.add_frame(61);
    doc.set_visible(layer, false);
    doc.pen({frame, layer}, 2, 0, 0);
    CHECK(doc.undo() && doc.redo_count() == 1);
    const auto live = target(doc);
    const auto before = doc.save();
    const Remap command{examples::remap};
    const auto plan = plan_for(doc, command);
    const auto busy = [&] {
        CHECK(prepare(doc, live, {live, command}, read, Origin::Automation).status == Status::Busy);
        CHECK(plan.check(doc, live) == Status::Busy);
        CHECK(plan.region(doc, live, {frame, layer}, {0, 0, 1, 1}).status == Status::Busy);
    };
    doc.ink({frame, layer}, 1, {Event::Begin, 83, {0, 0, 42, true}});
    busy();
    CHECK(doc.drawing() && doc.pixel({frame, layer}, 0, 0) == 1);
    doc.ink({}, 0, {Event::Cancel, 83, {}});
    CHECK(doc.timeline({Event::Begin, 84, {frame, 0, 47}}));
    busy();
    CHECK(doc.dragging() && doc.frames().front().id == frame);
    CHECK(doc.timeline({Event::Cancel, 84, {}}));
    CHECK(doc.save() == before && doc.redo_count() == 1 && plan.check(doc, live) == Status::Ok);
    CHECK(plan.check(doc, {live.document, live.revision, layer}) == Status::Stale);
    CHECK(doc.redo());
    CHECK(plan.check(doc, live) == Status::Stale);
    CHECK(plan.check(doc, target(doc)) == Status::Stale);
    CHECK(prepare(doc, live, {live, command}, read, Origin::Human).status == Status::Stale);
    CHECK(doc.undo() && plan.check(doc, target(doc)) == Status::Stale);
    const auto locked = [&] {
        const auto t = target(doc);
        CHECK(prepare(doc, t, {t, command}, read, Origin::Assistant).status == Status::Locked);
        constexpr int identity[]{0, 1, 2, 3, 4};
        CHECK(plan_for(doc, Remap{identity}).identity() && doc.revision() == t.revision);
    };
    doc.set_locked(layer, true);
    locked();
    doc.set_locked(layer, false);
    doc.set_frame_locked(frame, true);
    locked();
}

void region_limits() {
    constexpr int side = Document::max_side;
    Document doc(side, side, examples::palette, examples::transparent);
    const Cell cell{doc.frames().front().id, doc.layers().front().id};
    doc.pen(cell, side - 1, side - 1, 0);
    const auto plan = plan_for(doc, Reorder{examples::order});
    const auto live = target(doc);
    const Bounds corner{side - 33, side - 2, side, side};
    const auto edit = plan.region(doc, live, cell, corner);
    CHECK(edit.status == Status::Ok && edit.edit);
    CHECK(edit.edit->before.indices.size() == 66 && edit.edit->after.indices.back() == 3);
    round_trip(plan, edit.edit->before, edit.edit->after);
    CHECK(plan.region(doc, live, {0, cell.layer}, corner).status == Status::InvalidCell);
    CHECK(plan.region(doc, live, {cell.frame, 42}, corner).status == Status::InvalidCell);
    CHECK(plan.region(doc, live, cell, {0, 0, side, side}).status == Status::Limit);
    CHECK(plan.region(doc, live, cell, {-1, 0, 1, 1}).status == Status::InvalidRegion);
    const auto rejected = [&](Status expected, IndexedRegion invalid,
                              Direction direction = Direction::Forward) {
        const auto original = invalid;
        CHECK(plan.remap(invalid, direction) == expected);
        CHECK(same_area(invalid.area, original.area) && invalid.indices == original.indices);
    };
    rejected(Status::InvalidRegion, {{}, {}});
    rejected(Status::InvalidRegion, {{1, 0, 0, 1}, {0}});
    rejected(Status::InvalidRegion, {{0, 0, 2, 1}, {0}});
    rejected(Status::InvalidRegion, {{0, 0, 1, 1}, {0, 1}});
    rejected(Status::InvalidRegion, {{0, 0, 1, side + 1}, {}});
    rejected(Status::InvalidRegion, {{std::numeric_limits<int>::min(), 0,
                                      std::numeric_limits<int>::max(), 1}, {}});
    rejected(Status::InvalidIndex, {{0, 0, 2, 1}, {0, 5}});
    rejected(Status::InvalidIndex, {{0, 0, 2, 1}, {0, 255}}, Direction::Inverse);
    rejected(Status::Limit, {{0, 0, side, side}, {}});
    rejected(Status::Unsupported, edit.edit->after, static_cast<Direction>(2));
    CHECK(doc.tile_count() == 1 && doc.revision() == live.revision);
}

void sparse_timeline() {
    constexpr int side = Document::max_side;
    Document doc(side, side, examples::palette, examples::transparent);
    const auto first = doc.frames().front().id;
    const auto base = doc.layers().front().id;
    while (doc.layers().size() < Document::max_layers) doc.add_layer();
    while (doc.frames().size() < Document::max_frames) doc.add_frame(1);
    const auto last = doc.frames().back().id;
    const auto top = doc.layers().back().id;
    const Cell source{first, top}, alias{last, top};
    doc.pen(source, side - 1, side - 1, 4);
    doc.link_cell(alias, first);
    doc.link_cell({first, base}, last);
    doc.move_layer(top, 0);
    doc.move_frame(last, 0);
    const auto plan = plan_for(doc, Remap{examples::remap});
    CHECK(plan.holds().size() == 2);
    const auto count = std::ranges::distance(plan.sources());
    CHECK(static_cast<std::size_t>(count) == Document::max_frames * Document::max_layers - 2);
    const auto patch = plan.region(doc, target(doc), alias, {side - 1, side - 1, side, side});
    CHECK(patch.edit && patch.edit->source == source);
    CHECK(patch.edit->before.indices == std::vector<Index>{4});
    CHECK(patch.edit->after.indices == std::vector<Index>{0});
    CHECK(doc.tile_count() == 1 && doc.cell_source(alias) == first);
}

void partitioned_regions() {
    // An offset rectangle larger than a single sprite::Document::put_indices call.
    constexpr Bounds box{3, 7, 260, 264};
    constexpr std::size_t width = box.right - box.left;
    constexpr std::size_t height = box.bottom - box.top;
    static_assert(width * height > Document::max_edits);
    Document doc(263, 268, examples::palette, examples::transparent);
    const Cell cell{doc.frames().front().id, doc.layers().front().id};
    std::vector<Index> data(width * height);
    for (std::size_t i = 0; i < data.size(); ++i)
        data[i] = static_cast<Index>((i * 3 + i / width) % doc.palette().size());
    constexpr auto split = width * 128;
    doc.put_indices(cell, {box.left, box.top, box.right, box.top + 128}, std::span(data).first(split));
    doc.put_indices(cell, {box.left, box.top + 128, box.right, box.bottom}, std::span(data).subspan(split));
    const auto live = target(doc);
    auto order = std::to_array(examples::order);
    const auto plan = plan_for(doc, Reorder{order});
    order.fill(-1);
    const auto whole = plan.region(doc, live, cell, box);
    CHECK(whole.edit && whole.edit->before.indices == data);
    std::size_t visited = 0;
    for (int y = box.top; y < box.bottom; y += 41) {
        for (int x = box.left; x < box.right; x += 31) {
            const Bounds tile{x, y, std::min(x + 31, box.right), std::min(y + 41, box.bottom)};
            const auto piece = plan.region(doc, live, cell, tile);
            CHECK(piece.edit && same_area(piece.edit->before.area, tile));
            const auto& edit = *piece.edit;
            round_trip(plan, edit.before, edit.after);
            std::size_t j = 0;
            for (int v = y; v < tile.bottom; ++v) {
                auto k = static_cast<std::size_t>(v - box.top) * width +
                         static_cast<std::size_t>(x - box.left);
                for (int u = x; u < tile.right; ++u)
                    CHECK(edit.after.indices[j++] == whole.edit->after.indices[k++]);
            }
            visited += j;
        }
    }
    CHECK(visited == data.size());
    doc.erase(cell, box.left, box.top);
    const auto stale = plan.region(doc, live, cell, box);
    CHECK(stale.status == Status::Stale && !stale.edit);
    round_trip(plan, whole.edit->before, whole.edit->after);
}

void animated_holds() {
    constexpr int w = 35, h = 33;
    constexpr Bounds area{0, 0, w, h};
    constexpr Rgba palette[]{
        {20, 21, 23, 255}, {200, 10, 11, 255}, {240, 9, 8, 255}, {71, 72, 73, 0},
        {200, 10, 11, 255}, {11, 120, 128, 97}, {91, 50, 0, 175}, {77, 18, 4, 252}
    };
    constexpr int slots[]{4, 5, 2, 0, 1, 6, 7, 3};
    Document doc(w, h, palette, 2, 73);
    const auto base = doc.layers().front().id;
    const auto front = doc.add_layer(), hidden = doc.add_layer();
    const auto first = doc.frames().front().id;
    const auto second = doc.add_frame(143), third = doc.add_frame(201);
    std::vector<Index> pattern(w * h);
    for (std::size_t i = 0; i < pattern.size(); ++i)
        pattern[i] = static_cast<Index>((i + i / w) % 6);
    doc.put_indices({first, base}, area, pattern);
    doc.pen({second, front}, 31, 32, 6);
    doc.pen({third, front}, 32, 32, 0);
    doc.pen({third, hidden}, 33, 0, 7);
    doc.link_cell({second, base}, first);
    doc.link_cell({third, base}, first);
    doc.link_cell({first, front}, second);
    doc.link_cell({second, hidden}, third);
    const auto duplicate = doc.duplicate_frame(second);
    const auto arrange = [&](Document& d) {
        d.set_visible(hidden, false);
        d.move_layer(hidden, 0);
        d.move_frame(third, 0);
    };
    arrange(doc);
    doc.set_duration(duplicate, 77);
    CHECK(doc.undo());
    const auto saved = doc.save();
    const auto history = doc.undo_count();
    const Target live{913, doc.revision(), front};
    const auto result = prepare(doc, live, {live, Remap{slots}}, read, Origin::Assistant);
    CHECK(result.status == Status::Ok && result.plan);
    const auto& plan = *result.plan;
    CHECK(plan.transparent_index() == 2 && plan.after_palette()[2] == palette[2]);
    CHECK(plan.after_palette()[0] == palette[3] && plan.after_palette()[0].a == 0);
    CHECK(plan.after_palette()[5] == plan.after_palette()[1]);
    CHECK(plan.old_to_new()[1] != plan.old_to_new()[4]);
    CHECK(std::ranges::equal(plan.holds(), doc.holds()) && plan.holds().size() == 4);
    const Cell sources[]{{third, hidden}, {third, front}, {first, hidden}, {first, base},
                         {second, front}, {duplicate, hidden}, {duplicate, base}, {duplicate, front}};
    CHECK(std::ranges::equal(plan.sources(), sources));

    // A second fixture uses the real sprite renderer as an independent oracle.
    // Populate sources before linking: a live source rejects put_indices.
    Document projected(w, h, plan.after_palette(), plan.transparent_index(), 73);
    CHECK(projected.add_layer() == front && projected.add_layer() == hidden);
    CHECK(projected.add_frame(143) == second && projected.add_frame(201) == third);
    CHECK(projected.duplicate_frame(second) == duplicate);
    for (const auto source : plan.sources()) {
        const auto patch = plan.region(doc, live, source, area);
        CHECK(patch.status == Status::Ok && patch.edit && patch.edit->source == source);
        const auto& edit = *patch.edit;
        round_trip(plan, edit.before, edit.after);
        projected.put_indices(source, area, edit.after.indices);
    }
    for (const auto& hold : plan.holds()) {
        const auto alias = plan.region(doc, live, hold.destination, area);
        CHECK(alias.status == Status::Ok && alias.edit);
        CHECK(alias.edit->source == Cell{hold.source, hold.destination.layer});
        CHECK(alias.edit->after.indices == projected.indices(alias.edit->source, area).indices);
        projected.link_cell(hold.destination, hold.source);
    }
    arrange(projected);
    CHECK(projected.holds() == doc.holds());
    CHECK(projected.tile_count() == doc.tile_count());
    CHECK(projected.total_duration_ms() == doc.total_duration_ms());
    CHECK(std::ranges::equal(projected.frames(), doc.frames()));
    CHECK(std::ranges::equal(projected.layers(), doc.layers()));
    for (const auto frame : doc.frames()) {
        for (const auto layer : doc.layers()) {
            const Cell cell{frame.id, layer.id};
            CHECK(projected.cell_source(cell) == doc.cell_source(cell));
            round_trip(plan, doc.indices(cell, area), projected.indices(cell, area));
        }
        CHECK(projected.preview(frame.id, w, h) == doc.preview(frame.id, w, h));
        CHECK(projected.preview(frame.id, w, h, sprite::OnionSkin{}) ==
              doc.preview(frame.id, w, h, sprite::OnionSkin{}));
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            CHECK(projected.composite(frame.id, x, y) == doc.composite(frame.id, x, y));
            CHECK(projected.onion_skin(frame.id, x, y) == doc.onion_skin(frame.id, x, y));
        }
    }
    const std::vector<int> inverse(plan.new_to_old().begin(), plan.new_to_old().end());
    const auto back = plan_for(projected, Remap{inverse});
    CHECK(std::ranges::equal(back.after_palette(), doc.palette()));
    CHECK(std::ranges::equal(back.sources(), plan.sources()));
    CHECK(doc.save() == saved && doc.undo_count() == history && doc.redo_count() == 1);

    // Demonstrate both limitations of the current document write API.
    const auto before_write = projected.save();
    const Index replacement[]{1};
    bool blocked = false;
    try { projected.put_indices({first, base}, {0, 0, 1, 1}, replacement); }
    catch (const std::logic_error&) { blocked = true; }
    CHECK(blocked && projected.save() == before_write);
    const Cell destination{second, base};
    CHECK(!projected.put_indices(destination, {0, 0, 1, 1}, replacement).empty());
    CHECK(projected.cell_source(destination) == second);
    CHECK(projected.undo() && projected.holds() == doc.holds());
}

void isolated_dots() {
    constexpr int w = 10, h = 7;
    constexpr Rgba palette[]{{}, {3, 5, 7, 255}, {29, 47, 63, 255}, {200, 201, 203, 255}};
    Document doc(w, h, palette, 0);
    const Cell cell{doc.frames().front().id, doc.layers().front().id};
    std::vector<Index> data(w * h, 1);
    for (std::size_t y = 0; y < h; ++y)
        for (std::size_t x = 0; x < 4; ++x) data[y * w + x] = static_cast<Index>(1 + (x + y) % 2);
    data[w + 7] = 3;
    data[4 * w + 7] = data[5 * w + 8] = 3;
    doc.put_indices(cell, {0, 0, w, h}, data);

    const auto isolated = [](const std::vector<Index>& values) {
        std::vector<std::size_t> points;
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            const auto at = static_cast<std::size_t>(y * w + x);
            bool single = true;
            for (int v = std::max(0, y - 1); v <= std::min(h - 1, y + 1); ++v)
                for (int u = std::max(0, x - 1); u <= std::min(w - 1, x + 1); ++u) {
                    const auto neighbor = static_cast<std::size_t>(v * w + u);
                    if (neighbor != at && values[neighbor] == values[at]) single = false;
                }
            if (single) points.push_back(at);
        }
        return points;
    };
    constexpr int order[]{0, 3, 1, 2};
    const auto plan = plan_for(doc, Reorder{order});
    const auto edit = plan.region(doc, target(doc), cell, {0, 0, w, h});
    CHECK(edit.edit && isolated(data) == std::vector<std::size_t>{w + 7});
    CHECK(isolated(edit.edit->after.indices) == isolated(data));
    round_trip(plan, edit.edit->before, edit.edit->after);
}

void palette_sizes() {
    struct Case { std::size_t n, transparent; };
    for (const auto [n, transparent] : {Case{1, 0}, Case{2, 1}, Case{4, 2}, Case{8, 4},
             Case{16, 8}, Case{255, 127}, Case{256, 0}, Case{256, 128}, Case{256, 255}}) {
        std::vector<Rgba> palette(n);
        std::vector<int> destinations(n);
        std::vector<Index> indices(n);
        for (std::size_t i = 0; i < n; ++i) {
            indices[i] = static_cast<Index>(i);
            palette[i] = {static_cast<Index>(i), 10, 30, 255};
            auto next = (i + 1) % n;
            if (next == transparent) next = (next + 1) % n;
            destinations[i] = static_cast<int>(i == transparent ? i : next);
        }
        const Bounds area{0, 0, static_cast<int>(n), 1};
        Document doc(area.right, 1, palette, static_cast<int>(transparent));
        const Cell cell{doc.frames().front().id, doc.layers().front().id};
        doc.put_indices(cell, area, indices);
        const auto plan = plan_for(doc, Remap{destinations});
        CHECK(plan.identity() == (n <= 2));
        CHECK(plan.after_palette().size() == palette.size());
        CHECK(plan.after_palette()[transparent] == palette[transparent]);
        const auto edit = plan.region(doc, target(doc), cell, area);
        CHECK(edit.edit && std::ranges::equal(edit.edit->after.indices, destinations));
        round_trip(plan, edit.edit->before, edit.edit->after);
        auto sorted = edit.edit->after.indices;
        std::ranges::sort(sorted);
        CHECK(sorted == indices);
        if (n == 256) {
            auto invalid = destinations;
            invalid.back() = 256;
            const auto bad = prepare(doc, target(doc), {target(doc), Remap{invalid}}, read, Origin::Human);
            CHECK(bad.status == Status::InvalidIndex && !bad.plan);
        }
        destinations.pop_back();
        const Request reduced{target(doc), Remap{destinations}};
        CHECK(prepare(doc, target(doc), reduced, read, Origin::Human).status == Status::WrongSize);
    }
}

void exhaustive_permutations() {
    int valid = 0, tried = 0;
    for (std::size_t n = 1; n <= 6; ++n) {
        std::vector<int> order(n);
        std::iota(order.begin(), order.end(), 0);
        std::vector<Rgba> palette(n, Rgba{1, 1, 1, 255});
        for (std::size_t t = 0; t < n; ++t) {
            Document doc(static_cast<int>(n), 1, palette, static_cast<int>(t));
            const auto live = target(doc);
            do {
                ++tried;
                const auto result = prepare(doc, live, {live, Reorder{order}}, read, Origin::Human);
                if (order[t] != static_cast<int>(t)) {
                    CHECK(!result.plan && result.status == Status::TransparentMoved);
                    continue;
                }
                ++valid;
                CHECK(result.plan && result.plan->identity() == std::ranges::is_sorted(order));
                const auto& plan = *result.plan;
                CHECK(std::ranges::equal(plan.new_to_old(), order));
                for (std::size_t i = 0; i < n; ++i)
                    CHECK(plan.old_to_new()[plan.new_to_old()[i]] == i);
            } while (std::next_permutation(order.begin(), order.end()));
        }
    }
    CHECK(tried == 5039 && valid == 873);
}

void drawing_order() {
    // A one-pixel cutout and a highlight must survive moving the swatches
    // either before or after plotting the same small shape.
    constexpr Rgba palette[]{{}, {9, 18, 30, 255}, {75, 132, 176, 255}, {244, 251, 255, 227}};
    constexpr int order[]{0, 2, 3, 1};
    constexpr Bounds box{1, 1, 6, 5};
    constexpr Index pixels[]{
        0, 1, 1, 1, 0,
        1, 2, 0, 3, 1,
        1, 2, 2, 2, 1,
        0, 1, 1, 1, 0
    };
    Document original(7, 6, palette, 0);
    const Cell cell{original.frames().front().id, original.layers().front().id};
    original.put_indices(cell, box, pixels);
    const auto plan = plan_for(original, Reorder{order});
    const auto patch = plan.region(original, target(original), cell, box);
    CHECK(patch.edit && same_area(patch.edit->after.area, box));
    Document reordered(7, 6, plan.after_palette(), 0);
    std::size_t i = 0;
    for (int y = box.top; y < box.bottom; ++y)
        for (int x = box.left; x < box.right; ++x)
            reordered.pen(cell, x, y, plan.old_to_new()[pixels[i++]]);
    CHECK(reordered.indices(cell, box).indices == patch.edit->after.indices);
    CHECK(reordered.preview(cell.frame, 7, 6) == original.preview(cell.frame, 7, 6));
    CHECK(reordered.composite(cell.frame, 3, 2) == Rgba{});
    CHECK(reordered.composite(cell.frame, 4, 2) == palette[3]);
}

void reserved_roles() {
    constexpr Rgba palette[]{
        {8, 9, 10, 255}, {255, 255, 255, 255}, {8, 9, 10, 255}, {22, 23, 24, 255},
        {130, 140, 145, 255}, {171, 188, 190, 255}, {40, 71, 92, 255}
    };
    constexpr int reserved[]{0, 4, 6}; // outline, background and an unused slot
    constexpr int mapping[]{0, 1, 5, 2, 4, 3, 6};
    constexpr Index row[]{4, 0, 2, 2, 0, 4, 0, 3, 0, 1};
    Document doc(10, 1, palette, 1);
    const Cell cell{doc.frames().front().id, doc.layers().front().id};
    doc.put_indices(cell, {0, 0, 10, 1}, row);
    const auto live = target(doc);
    const auto plan = plan_for(doc, Remap{mapping}, reserved);
    for (std::size_t n = 1; n <= std::size(reserved); ++n) {
        const auto slot = static_cast<std::size_t>(reserved[n - 1]);
        const auto pins = std::span(reserved).first(n);
        CHECK(std::ranges::equal(plan_for(doc, Remap{mapping}, pins).old_to_new(), mapping));
        CHECK(plan.old_to_new()[slot] == slot && plan.after_palette()[slot] == palette[slot]);
        auto conflict = std::to_array(mapping);
        std::swap(conflict[slot], conflict[2]);
        const auto failure = prepare(doc, live, {live, Remap{conflict}, pins}, read, Origin::Human);
        CHECK(failure.status == Status::ReservedMoved && !failure.plan);
    }
    // Only the role that moved away from slot 2 should respond to a later
    // palette edit. The equal-valued outline must remain independently editable.
    auto indices = doc.indices(cell, {0, 0, 10, 1});
    CHECK(plan.remap(indices) == Status::Ok);
    Document proof(10, 1, plan.after_palette(), plan.transparent_index());
    proof.put_indices(cell, indices.area, indices.indices);
    const auto before = doc.preview(cell.frame, 10, 1);
    CHECK(proof.preview(cell.frame, 10, 1) == before);
    constexpr Rgba accent{16, 170, 201, 255};
    proof.set_color(plan.old_to_new()[2], accent);
    for (std::size_t x = 0; x < before.size(); ++x)
        CHECK(proof.composite(cell.frame, static_cast<int>(x), 0) == (row[x] == 2 ? accent : before[x]));
    CHECK(proof.undo() && proof.preview(cell.frame, 10, 1) == before);
}

void outline_contrast() {
    constexpr Rgba palette[]{{9, 9, 9, 255}, {64, 31, 0, 101}, {99, 0, 111, 255}, {80, 90, 100, 150}};
    constexpr std::array linear{
        Rgba16{131, 127, 113, 65535}, Rgba16{701, 532, 47, 26001},
        Rgba16{1, 11, 3333, 65535}, Rgba16{888, 911, 1211, 37881}
    };
    constexpr Index outline[]{2, 0, 1, 0, 2, 0, 3, 0, 2};
    constexpr int slots[]{3, 0, 2, 1};
    Document doc(9, 1, palette, 2);
    const Cell cell{doc.frames().front().id, doc.layers().front().id};
    doc.put_indices(cell, {0, 0, 9, 1}, outline);
    const auto plan = plan_for(doc, Remap{slots});
    auto indices = doc.indices(cell, {0, 0, 9, 1});
    auto colors = linear;
    CHECK(plan.remap(indices) == Status::Ok && plan.reorder(colors) == Status::Ok);
    CHECK(colors[3] == linear[0] && colors[2] == linear[2]);
    for (const auto paper : {Rgba16{12, 15, 19, 65535}, Rgba16{62311, 62111, 62037, 65535}}) {
        const auto on_paper = [&](const auto& table, Index index) {
            return index == plan.transparent_index() ? paper : color::source_over(table[index], paper);
        };
        for (std::size_t i = 0; i < indices.indices.size(); ++i)
            CHECK(on_paper(linear, outline[i]) == on_paper(colors, indices.indices[i]));
        CHECK(on_paper(colors, indices.indices[1]) != paper);
        CHECK(on_paper(colors, indices.indices[1]) != on_paper(colors, indices.indices[2]));
    }
    CHECK(plan.reorder(colors, Direction::Inverse) == Status::Ok && colors == linear);
    CHECK(plan.reorder(std::span(colors).first(3)) == Status::WrongSize && colors == linear);
    CHECK(plan.reorder(colors, static_cast<Direction>(-1)) == Status::Unsupported && colors == linear);
    for (const auto invalid : {Rgba16{2, 0, 0, 1}, Rgba16{0, 2, 0, 1}, Rgba16{0, 0, 2, 1}}) {
        colors.back() = invalid;
        const auto original = colors;
        CHECK(plan.reorder(colors) == Status::InvalidColor && colors == original);
    }
}
} // namespace
} // namespace slopigment::studio::pixel

int main() {
    using namespace slopigment::studio::pixel;
    catalog_examples();
    invalid_requests();
    guard_live_state();
    region_limits();
    sparse_timeline();
    partitioned_regions();
    animated_holds();
    isolated_dots();
    palette_sizes();
    exhaustive_permutations();
    drawing_order();
    reserved_roles();
    outline_contrast();
}
