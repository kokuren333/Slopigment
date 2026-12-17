// SPDX-License-Identifier: Apache-2.0
#include "modules/aiedit/module.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace slopigment::studio::aiedit {
namespace {
constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
constexpr int max_side = 32768;
constexpr std::size_t max_input_layers = 64;
constexpr std::size_t max_input_bytes = 256u * 1024u * 1024u;

// Request and comparison handles never repeat, including across working copies.
std::uint64_t next_serial() noexcept {
    static std::atomic<std::uint64_t> counter{};
    auto last = counter.load(std::memory_order_relaxed);
    while (last != maximum) {
        if (counter.compare_exchange_weak(last, last + 1, std::memory_order_relaxed))
            return last + 1;
    }
    return 0;
}

std::size_t area(int width, int height) {
    return static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
}

std::size_t area(Bounds b) {
    return area(b.right - b.left, b.bottom - b.top);
}

std::size_t offset(int x, int y, int width) {
    return area(y, width) + static_cast<std::size_t>(x);
}

std::size_t local_index(Bounds b, int x, int y) {
    return offset(x - b.left, y - b.top, b.right - b.left);
}

bool inside(Bounds b, int width, int height) {
    return !b.empty() && b.left >= 0 && b.top >= 0 && b.right <= width && b.bottom <= height;
}

bool contains(Bounds b, int x, int y) {
    return x >= b.left && x < b.right && y >= b.top && y < b.bottom;
}

bool matches(ImageView image, int width, int height) {
    return image.width == width && image.height == height && image.pixels.size() == area(width, height);
}

bool valid_mask(Selection selection, Bounds b) {
    if (!selection.mask) return true;
    const auto mask = *selection.mask;
    return mask.size() == area(b) && std::any_of(mask.begin(), mask.end(), [](auto v) { return v != 0; });
}

bool covered(Bounds b, std::span<const std::uint8_t> mask, int x, int y) {
    return contains(b, x, y) && (mask.empty() || mask[local_index(b, x, y)]);
}

Target checked_frame(const Inbetween& live, Target expected) {
    if (live.base != expected || !live.cut || !live.epoch || live.role != FrameRole::Inbetween ||
        live.locked || !live.cell.id || !live.left.cel.id || !live.right.cel.id ||
        live.left.cut != live.cut || live.right.cut != live.cut || live.left.frame < 1 ||
        live.frame <= live.left.frame || live.frame >= live.right.frame ||
        live.cell.id == live.left.cel.id || live.cell.id == live.right.cel.id)
        throw std::invalid_argument("unavailable in-between frame");
    return expected;
}

void record(Diff& diff, int x, int y, Rgba8 before, Rgba8 after) {
    ++diff.changed;
    if (before.a && !after.a) ++diff.removed;
    diff.bounds.include({x, y, x + 1, y + 1});
}

// Interpolate coverage in premultiplied space and round only at the output.
// At the endpoints preserve even hidden RGB exactly.
Rgba8 replace(Rgba8 before, Rgba8 after, std::uint8_t weight) {
    if (!weight) return before;
    if (weight == 255) return after;
    const unsigned old_weight = (255u - weight) * before.a;
    const unsigned new_weight = unsigned(weight) * after.a;
    const unsigned sum = old_weight + new_weight;
    if (!sum) return before;
    const auto channel = [=](unsigned from, unsigned to) {
        return static_cast<std::uint8_t>((from * old_weight + to * new_weight + sum / 2) / sum);
    };
    return {channel(before.r, after.r), channel(before.g, after.g),
            channel(before.b, after.b), static_cast<std::uint8_t>((sum + 127) / 255)};
}

std::uint8_t magnitude(Rgba8 a, Rgba8 b) {
    return static_cast<std::uint8_t>(std::max({std::abs(a.r - b.r), std::abs(a.g - b.g),
                                               std::abs(a.b - b.b), std::abs(a.a - b.a)}));
}

// Straight color sums can include up to 2^24 pixels, each weighted by alpha.
struct Average {
    std::uint64_t r{}, g{}, b{}, a{};
    void add(Rgba8 p) noexcept {
        if (!p.a) return;
        r += unsigned(p.r) * p.a;
        g += unsigned(p.g) * p.a;
        b += unsigned(p.b) * p.a;
        a += p.a;
    }
    Rgba8 pixel(std::size_t count) const noexcept {
        const auto alpha = static_cast<std::uint8_t>((a + count / 2) / count);
        if (!alpha) return {};
        const auto channel = [&](auto sum) { return static_cast<std::uint8_t>((sum + a / 2) / a); };
        return {channel(r), channel(g), channel(b), alpha};
    }
};
} // namespace

std::optional<Audit> measure(ImageView before, ImageView after, Selection selection,
                             std::uint8_t threshold) {
    const auto w = before.width, h = before.height;
    const auto b = selection.region.value_or(Bounds{0, 0, w, h});
    if (w < 1 || h < 1 || w > max_side || h > max_side || area(w, h) > Limits{}.max_pixels ||
        !matches(before, w, h) || !matches(after, w, h) || !inside(b, w, h) || !valid_mask(selection, b))
        return {};
    const auto mask = selection.mask.value_or(std::span<const std::uint8_t>{});
    const auto selected = [&](int x, int y) {
        return covered(b, mask, x, y);
    };
    Audit stats;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const auto i = offset(x, y, w);
            const auto a = before.pixels[i], z = after.pixels[i];
            const bool change = magnitude(a, z) > threshold;
            if (!selected(x, y)) {
                if (change) ++stats.outside_changed;
                continue;
            }
            ++stats.inside.selected;
            if (!change) {
                ++stats.unchanged;
                continue;
            }
            record(stats.inside, x, y, a, z);
            if (!selected(x - 1, y) || !selected(x + 1, y) ||
                !selected(x, y - 1) || !selected(x, y + 1))
                ++stats.boundary_changed;
        }
    }
    return stats;
}

void Document::initialize(int width, int height, std::size_t count) {
    limits_.max_pixels = std::min(limits_.max_pixels, Limits{}.max_pixels);
    if (!target_.document || !target_.layer || !count || count > max_input_layers ||
        width < 1 || height < 1 || width > max_side || height > max_side ||
        area(width, height) > limits_.max_pixels ||
        area(width, height) > max_input_bytes / sizeof(Rgba8) / count)
        throw std::invalid_argument("invalid RGBA document or input limit exceeded");
    width_ = width;
    height_ = height;
    limits_.max_preview_bytes = std::min(limits_.max_preview_bytes, Limits{}.max_preview_bytes);
    limits_.history.max_edits = std::min(limits_.history.max_edits, Limits{}.history.max_edits);
    limits_.history.max_bytes = std::min(limits_.history.max_bytes, Limits{}.history.max_bytes);
    limits_.max_working_bytes = std::min(limits_.max_working_bytes, Limits{}.max_working_bytes);
    const auto slots = limits_.history.max_edits;
    base_bytes_ = std::uint64_t{sizeof(*this)} + count * plane_bytes()
                + (count + slots) * sizeof(Layer) + slots * sizeof(Step);
    if (base_bytes_ > limits_.max_working_bytes)
        throw std::invalid_argument("RGBA working copy exceeds budget");
    // Space for every insertion is reserved before a candidate can be reviewed.
    layers_.reserve(count + slots);
    history_.reserve(slots);
}

Document::Document(Target selected, std::span<const LayerView> layers, Limits limits)
    : target_(selected), limits_(limits) {
    if (layers.empty()) throw std::invalid_argument("empty layer stack");
    initialize(layers.front().image.width, layers.front().image.height, layers.size());
    for (const auto& input : layers) {
        const auto& image = input.image;
        if (!input.info.id || index_of(input.info.id) != layers_.size() ||
            image.width != width_ || image.height != height_ ||
            image.pixels.size() != area(width_, height_))
            throw std::invalid_argument("invalid RGBA layer");
        layers_.push_back({input.info, {}, input.locked});
        last_layer_ = std::max(last_layer_, input.info.id);
    }
    if (index_of(selected.layer) == layers_.size())
        throw std::invalid_argument("missing selection");
    for (std::size_t i = 0; i < layers.size(); ++i) {
        const auto pixels = layers[i].image.pixels;
        layers_[i].pixels.assign(pixels.begin(), pixels.end());
    }
}

Document::Document(Target selected, ImageView image, Limits limits)
    : Document(selected, std::array{LayerView{{selected.layer}, image}}, limits) {}

Document::Document(const Inbetween& live, Target expected, ImageView image, Limits limits)
    : Document(checked_frame(live, expected), image, limits) {
    live_frame_ = &live;
    frame_ = live;
}

Document::Document(const core::Document& source, Target expected, Limits limits)
    : target_(expected), limits_(limits), source_(&source), source_target_(expected) {
    if (source.check(expected) != Verdict::Ready)
        throw std::invalid_argument("source layer unavailable");
    const auto& stack = source.layers();
    initialize(stack.width(), stack.height(), 1);
    Layer selected;
    for (std::size_t i = 1; i < stack.layer_count(); ++i) {
        const auto info = stack.layer_at(i);
        last_layer_ = std::max(last_layer_, info.id);
        if (info.id == expected.layer) selected.info = info;
    }
    const auto& ink = stack.canvas(expected.layer);
    selected.pixels.reserve(area(width_, height_));
    for (int y = 0; y < height_; ++y)
        for (int x = 0; x < width_; ++x)
            selected.pixels.push_back({0, 0, 0, static_cast<std::uint8_t>((ink.alpha(x, y) + 128u) / 257u)});
    layers_.push_back(std::move(selected));
}

LayerView Document::layer_at(std::size_t index) const {
    const auto& layer = layers_.at(index);
    return {layer.info, {width_, height_, layer.pixels}, layer.locked};
}

std::size_t Document::index_of(LayerId id) const noexcept {
    for (std::size_t i = 0; i < layers_.size(); ++i)
        if (layers_[i].info.id == id) return i;
    return layers_.size();
}

std::size_t Document::plane_bytes() const noexcept {
    return area(width_, height_) * sizeof(Rgba8);
}

std::size_t Document::Step::bytes(std::size_t plane) const noexcept {
    if (edit != Edit::Correction) return plane;
    return removed.pixels.size() * sizeof(Rgba8) + indices.size() * sizeof(std::uint32_t);
}

std::size_t Document::history_bytes() const noexcept {
    std::size_t total = 0;
    for (const auto& step : history_) total += step.bytes(plane_bytes());
    return total;
}

std::uint64_t Document::reserved_bytes() const noexcept {
    return storage_bytes() + (pending_ ? pending_->reservation + pending_->chosen.size() : 0);
}

bool Document::fits_history(std::size_t bytes) const noexcept {
    if (cursor_ >= limits_.history.max_edits) return false;
    for (std::size_t i = 0; i < cursor_; ++i) bytes += history_[i].bytes(plane_bytes());
    return bytes <= limits_.history.max_bytes;
}

bool Document::can_advance(std::size_t undo, LayerId selected, std::optional<bool> lock) const noexcept {
    // Leave enough revisions to visit and unlock the protected layers before
    // unwinding history. Even a no-op pen contact must never consume a revision.
    std::uint64_t needed = 1 + undo;
    for (const auto& layer : layers_) {
        const bool current = layer.info.id == selected;
        if (current ? lock.value_or(layer.locked) : layer.locked) needed += current ? 1 : 2;
    }
    return maximum - target_.revision >= needed;
}

Verdict Document::idle(Target expected) const {
    const auto binding = check_proposal(target_, expected, false);
    if (binding != Verdict::Ready) return binding;
    if (live_frame_ && (frame_invalidated_ || *live_frame_ != frame_)) {
        frame_invalidated_ = true;
        invalidate_review();
        return Verdict::Stale;
    }
    if (source_) {
        const auto live = source_->check(source_target_);
        if (live != Verdict::Ready) {
            invalidate_review();
            return live;
        }
    }
    if (drawing_) return Verdict::Busy;
    return target_.revision == maximum ? Verdict::Invalid : Verdict::Ready;
}

Verdict Document::check(Target expected) const {
    if (const auto status = idle(expected); status != Verdict::Ready) return status;
    const auto& layer = layers_[index_of(expected.layer)];
    if (layer.locked || !layer.info.visible || !layer.info.opacity) return Verdict::Invalid;
    return Verdict::Ready;
}

void Document::invalidate_review() const noexcept {
    if (pending_) pending_->review = {};
}

void Document::set_drawing(bool active) noexcept {
    drawing_ = active;
    if (active) invalidate_review();
}

Verdict Document::select_layer(Target expected, LayerId id) {
    if (const auto status = idle(expected); status != Verdict::Ready) return status;
    if (index_of(id) == layers_.size()) return Verdict::Invalid;
    if (id != target_.layer) {
        if (!can_advance(cursor_, id)) return Verdict::Invalid;
        target_.layer = id;
        ++target_.revision;
        invalidate_review();
    }
    return Verdict::Ready;
}

Verdict Document::set_locked(Target expected, bool locked) {
    if (const auto status = idle(expected); status != Verdict::Ready) return status;
    auto& selected = layers_[index_of(expected.layer)];
    if (locked != selected.locked) {
        if (!can_advance(cursor_, expected.layer, locked)) return Verdict::Invalid;
        selected.locked = locked;
        ++target_.revision;
        invalidate_review();
    }
    return Verdict::Ready;
}

Verdict Document::selection_changed(Target expected) {
    if (const auto status = idle(expected); status != Verdict::Ready) return status;
    if (!can_advance(cursor_, expected.layer)) return Verdict::Invalid;
    ++target_.revision;
    invalidate_review();
    return Verdict::Ready;
}

std::optional<Document::Pending> Document::begin(Target expected, Selection selection,
                                                  Placement placement) const {
    if (pending_ || check(expected) != Verdict::Ready) return {};
    if (live_frame_) {
        for (std::size_t i = 0; i < cursor_; ++i)
            if (history_[i].edit == Edit::Correction) return {};
    }
    const auto b = selection.region.value_or(Bounds{0, 0, width_, height_});
    if (!inside(b, width_, height_) || !valid_mask(selection, b)) return {};
    const auto count = area(b);
    const auto mask = selection.mask.value_or(std::span<const std::uint8_t>{});
    // The detached request and reply may both be alive during receipt.
    // The reviewed plane moves into history without another allocation.
    const auto preview = plane_bytes() + area(width_, height_) + mask.size();
    const auto request = placement == Placement::Replace
        ? sizeof(Request) + count * sizeof(Rgba8) + mask.size() : 0;
    const auto exchange = request + sizeof(ImageView) + count * sizeof(Rgba8);
    if (preview > limits_.max_preview_bytes ||
        storage_bytes() + preview + exchange > limits_.max_working_bytes) return {};

    Pending job;
    job.id = next_serial();
    if (!job.id) return {};
    job.target = expected;
    job.region = b;
    job.placement = placement;
    job.reservation = preview + exchange;
    if (selection.mask) job.mask.assign(mask.begin(), mask.end());
    return job;
}

std::optional<Request> Document::prepare(Target expected, Selection selection) {
    auto job = begin(expected, selection, Placement::Replace);
    if (!job) return {};
    const auto b = job->region;
    Request request{job->id, expected, b, {}, job->mask};
    const std::span<const Rgba8> source = layers_[index_of(expected.layer)].pixels;
    request.pixels.reserve(area(b));
    for (int y = b.top; y < b.bottom; ++y) {
        const auto start = offset(b.left, y, width_);
        const auto row = source.subspan(start, static_cast<std::size_t>(b.right - b.left));
        if (job->mask.empty())
            request.pixels.insert(request.pixels.end(), row.begin(), row.end());
        else
            for (auto pixel : row)
                request.pixels.push_back(job->mask[request.pixels.size()] ? pixel : Rgba8{});
    }
    pending_ = std::move(job);
    return request;
}

std::optional<RequestId> Document::prepare_asset(Target expected, Selection selection) {
    auto job = begin(expected, selection, Placement::Asset);
    if (!job) return {};
    pending_ = std::move(job);
    return pending_->id;
}

std::optional<Progress> Document::progress() const {
    if (!pending_) return {};
    const auto& job = *pending_;
    const auto received = std::clamp(job.built, job.region.top, job.region.bottom) - job.region.top;
    return Progress{job.id, job.target, job.placement, job.region, received, job.built,
                    check(job.target) == Verdict::Ready && job.review.serial,
                    job.reservation + job.chosen.size()};
}

Verdict Document::receive(RequestId id, Target expected, ImageView reply) {
    return receive_band(id, expected, {0, height_}, reply);
}

Verdict Document::receive_rows(RequestId id, Target expected, int first, ImageView reply) {
    if (!pending_ || id != pending_->id) return Verdict::Invalid;
    const auto b = pending_->region;
    if (first < 0 || first >= b.bottom - b.top || reply.height < 1 ||
        reply.height > b.bottom - b.top - first) return Verdict::Invalid;
    const auto end = b.top + first + reply.height;
    return receive_band(id, expected, {first ? b.top + first : 0, end == b.bottom ? height_ : end}, reply);
}

Verdict Document::receive_band(RequestId id, Target expected, RowBand band, ImageView reply) {
    if (!pending_ || id != pending_->id || band.top != pending_->built ||
        band.bottom <= band.top || band.bottom > height_) return Verdict::Invalid;
    auto& job = *pending_;
    const auto binding = check_proposal(job.target, expected, false);
    if (binding != Verdict::Ready) return binding;
    if (const auto status = check(expected); status != Verdict::Ready) return status;
    const auto b = job.region;
    const auto first = std::max(b.top, band.top), end = std::min(b.bottom, band.bottom);
    if (first >= end ? !matches(reply, 0, 0) : !matches(reply, b.right - b.left, end - first))
        return Verdict::Invalid;

    // Reserve both outputs before the first row. Touch only the rows built so
    // far, plus any leading/trailing padding on the first and last calls.
    if (!band.top) {
        std::vector<Rgba8> pixels;
        std::vector<std::uint8_t> delta;
        pixels.reserve(area(width_, height_));
        delta.reserve(area(width_, height_));
        job.proposed = std::move(pixels);
        job.difference = std::move(delta);
    }
    const auto size = area(band.bottom, width_);
    auto& proposed = job.proposed;
    if (job.placement == Placement::Asset) {
        proposed.resize(size);
    } else {
        const std::span<const Rgba8> source = layers_[index_of(expected.layer)].pixels;
        const auto append = source.subspan(proposed.size(), size - proposed.size());
        proposed.insert(proposed.end(), append.begin(), append.end());
    }
    job.difference.resize(size);
    auto& diff = job.diff;
    const auto start = area(first - b.top, reply.width);
    std::size_t j = 0;
    for (int y = first; y < end; ++y) {
        auto i = offset(b.left, y, width_);
        int left = b.right, right = b.left;
        for (int x = b.left; x < b.right; ++x, ++i, ++j) {
            const auto weight = job.mask.empty() ? std::uint8_t{255} : job.mask[start + j];
            if (!weight) continue;
            ++diff.selected;
            const auto before = proposed[i];
            const auto after = replace(before, reply.pixels[j], weight);
            if (after == before) continue;
            proposed[i] = after;
            job.difference[i] = magnitude(before, after);
            ++diff.changed;
            if (before.a && !after.a) ++diff.removed;
            left = std::min(left, x);
            right = x + 1;
        }
        diff.bounds.include({left, y, right, y + 1});
    }
    job.built = band.bottom;
    return Verdict::Ready;
}

std::optional<Comparison> Document::compare(RequestId id) {
    if (!pending_ || id != pending_->id || pending_->built != height_) return {};
    auto& job = *pending_;
    if (check(job.target) != Verdict::Ready) {
        invalidate_review();
        return {};
    }
    job.review = {id, job.target, next_serial()};
    if (!job.review.serial) return {};
    std::vector<std::uint8_t>{}.swap(job.chosen);
    job.reviewed_diff = job.diff;
    return Comparison{job.review, layer_at(index_of(job.target.layer)).image,
                      {width_, height_, job.proposed}, job.diff, job.difference};
}

bool Document::reviewed(Review review) const {
    return pending_ && review.serial && review == pending_->review && check(review.target) == Verdict::Ready;
}

std::optional<Document::Regions> Document::partition(std::span<const RegionId> ids) const {
    const auto& job = *pending_;
    Regions groups;
    groups.diff.selected = job.diff.selected;
    if (!job.diff.changed) return groups;
    const auto b = job.diff.bounds;
    if (area(b) == job.diff.changed) {
        // A filled rectangle cannot contain a hole or a second component.
        const auto id = static_cast<RegionId>(offset(b.left, b.top, width_) + 1);
        if (ids.size() > 1 || (!ids.empty() && ids.front() != id) ||
            reserved_bytes() + sizeof(Region) > limits_.max_working_bytes) return {};
        groups.list.push_back({id, b, job.diff.changed, job.diff.removed});
        groups.diff = job.diff;
        return groups;
    }
    const auto capacity = std::min(job.diff.changed, max_regions);
    const auto extra = area(b) + capacity * sizeof(Region);
    if (ids.size() > capacity || reserved_bytes() + extra > limits_.max_working_bytes)
        return {};

    // During depth-first traversal each active pixel stores its way back.
    // Finalize it in place on return. This also bounds a winding 4096²
    // component to one byte per pixel, without recursion or a pixel queue.
    enum Link : std::uint8_t { Unseen, Skip, Keep, Root, Left, Right, Up, Down };
    groups.list.reserve(capacity);
    groups.selected.resize(area(b));
    const auto& original = layers_[index_of(job.target.layer)].pixels;
    std::size_t next = 0;
    const auto visit = [&](int x, int y, Link back) {
        auto& flag = groups.selected[local_index(b, x, y)];
        if (flag != Unseen || !job.difference[offset(x, y, width_)]) return false;
        flag = back;
        return true;
    };
    for (int y = b.top; y < b.bottom; ++y) {
        for (int x = b.left; x < b.right; ++x) {
            if (!visit(x, y, Root)) continue;
            if (groups.list.size() == max_regions) return {};
            const auto id = static_cast<RegionId>(offset(x, y, width_) + 1);
            const bool keep = next < ids.size() && ids[next] == id;
            auto& region = groups.list.emplace_back();
            region.id = id;
            int px = x, py = y;
            for (;;) {
                if (px > b.left && visit(px - 1, py, Right)) { --px; continue; }
                if (px + 1 < b.right && visit(px + 1, py, Left)) { ++px; continue; }
                if (py > b.top && visit(px, py - 1, Down)) { --py; continue; }
                if (py + 1 < b.bottom && visit(px, py + 1, Up)) { ++py; continue; }
                const auto i = offset(px, py, width_);
                region.bounds.include({px, py, px + 1, py + 1});
                ++region.changed;
                if (job.placement == Placement::Replace && original[i].a && !job.proposed[i].a)
                    ++region.removed;
                const auto back = std::exchange(groups.selected[local_index(b, px, py)], keep ? Keep : Skip);
                if (back == Root) break;
                if (back == Left) --px;
                else if (back == Right) ++px;
                else if (back == Up) --py;
                else ++py;
            }
            if (keep) {
                ++next;
                groups.diff.changed += region.changed;
                groups.diff.removed += region.removed;
                groups.diff.bounds.include(region.bounds);
            }
        }
    }
    if (next != ids.size()) return {};
    return groups;
}

std::optional<std::vector<Region>> Document::regions(Review review) const {
    if (!reviewed(review)) return {};
    auto groups = partition({});
    if (!groups) return {};
    return std::move(groups->list);
}

std::optional<RegionReview> Document::choose_regions(Review review, std::span<const RegionId> ids) {
    if (!reviewed(review)) return {};
    // An unsuccessful narrowing must never leave a full acceptance enabled.
    invalidate_review();
    if (ids.empty()) return {};
    auto groups = partition(ids);
    if (!groups || !groups->diff.changed) return {};
    auto& job = *pending_;
    const bool subset = groups->diff.changed != job.diff.changed;
    if (subset && job.mask.empty() &&
        plane_bytes() + area(width_, height_) + groups->selected.size() > limits_.max_preview_bytes)
        return {};
    job.review = {job.id, job.target, next_serial()};
    if (!job.review.serial) return {};
    if (!subset) {
        std::vector<std::uint8_t>{}.swap(job.chosen);
    } else if (job.mask.empty()) {
        job.chosen = std::move(groups->selected);
    } else {
        // Replacement already sampled the original weights once. Reuse that
        // storage, retaining consent for unchanged pixels and future reviews.
        const auto b = job.diff.bounds;
        for (int y = b.top; y < b.bottom; ++y) {
            for (int x = b.left; x < b.right; ++x) {
                auto& weight = job.mask[local_index(job.region, x, y)];
                if (weight) weight = groups->selected[local_index(b, x, y)] == 2 ? 2 : 1;
            }
        }
    }
    job.reviewed_diff = groups->diff;
    return RegionReview{job.review, job.reviewed_diff};
}

bool Document::included(int x, int y) const noexcept {
    const auto& job = *pending_;
    if (job.reviewed_diff.changed == job.diff.changed) return true;
    const auto b = job.diff.bounds;
    if (!contains(b, x, y)) return false;
    if (!job.mask.empty()) return job.mask[local_index(job.region, x, y)] == 2;
    return job.chosen[local_index(b, x, y)] == 2;
}

std::optional<Preview> Document::preview_buffer(Review review, Bounds crop, int stride) const {
    if (!reviewed(review) || !inside(crop, width_, height_) || stride < 1 || stride > max_side)
        return {};
    const int w = 1 + (crop.right - crop.left - 1) / stride;
    const int h = 1 + (crop.bottom - crop.top - 1) / stride;
    const auto n = area(w, h);
    if (n > 1024u * 1024u || reserved_bytes() + n * (sizeof(Rgba8) * 2 + 1) > limits_.max_working_bytes)
        return {};
    Preview view{w, h, {}, {}, {}};
    view.original.reserve(n);
    view.proposed.reserve(n);
    view.difference.reserve(n);
    return view;
}

std::optional<Preview> Document::preview(Review review, Bounds crop, int stride) const {
    auto result = preview_buffer(review, crop, stride);
    if (!result) return {};
    auto& view = *result;
    const auto& job = *pending_;
    const auto& source = layers_[index_of(job.target.layer)].pixels;
    for (int y = crop.top; y < crop.bottom; y += stride) {
        for (int x = crop.left; x < crop.right; x += stride) {
            const auto i = offset(x, y, width_);
            const auto base = job.placement == Placement::Asset ? Rgba8{} : source[i];
            const bool keep = included(x, y);
            view.original.push_back(source[i]);
            view.proposed.push_back(keep ? job.proposed[i] : base);
            view.difference.push_back(keep ? job.difference[i] : 0);
        }
    }
    return result;
}

std::optional<Preview> Document::scoped_preview(Review review, Selection allowed, Bounds crop,
                                                int stride) const {
    const auto b = allowed.region.value_or(Bounds{0, 0, width_, height_});
    if (!inside(b, width_, height_) || !valid_mask(allowed, b)) return {};
    auto result = preview_buffer(review, crop, stride);
    if (!result) return {};
    const auto mask = allowed.mask.value_or(std::span<const std::uint8_t>{});
    const auto& job = *pending_;
    const auto& source = layers_[index_of(job.target.layer)].pixels;
    for (int top = crop.top; top < crop.bottom; top += stride) {
        const auto bottom = std::min(crop.bottom, top + stride);
        for (int left = crop.left; left < crop.right; left += stride) {
            const auto right = std::min(crop.right, left + stride);
            Average before, after;
            for (int y = top; y < bottom; ++y) {
                for (int x = left; x < right; ++x) {
                    if (!covered(job.region, job.mask, x, y) || !covered(b, mask, x, y)) continue;
                    const auto i = offset(x, y, width_);
                    const auto base = job.placement == Placement::Asset ? Rgba8{} : source[i];
                    before.add(base);
                    after.add(included(x, y) ? job.proposed[i] : base);
                }
            }
            // Unauthorized points contribute transparent black even at the
            // last, smaller block. Never export a hidden-RGB difference.
            const auto count = area(right - left, bottom - top);
            const auto a = before.pixel(count), z = after.pixel(count);
            result->original.push_back(a);
            result->proposed.push_back(z);
            result->difference.push_back(magnitude(a, z));
        }
    }
    return result;
}

bool Document::cancel(RequestId id) noexcept {
    if (!pending_ || id != pending_->id) return false;
    pending_.reset();
    return true;
}

bool Document::reject(RequestId id) noexcept {
    return pending_ && pending_->built == height_ && cancel(id);
}

void Document::insert(const Step& step, Layer&& layer) {
    // Insertion indices stay valid because history is unwound in reverse order.
    static_assert(std::is_nothrow_move_constructible_v<Step> && std::is_nothrow_move_constructible_v<Layer> &&
                  std::is_nothrow_move_assignable_v<Layer>);
    const auto source = step.source;
    layer.info.id = ++last_layer_;
    layers_.insert(layers_.begin() + static_cast<std::ptrdiff_t>(source + 1), std::move(layer));
    layers_[source].info.visible = step.edit == Edit::Asset;
    target_.layer = layers_[source].info.id;
    ++target_.revision;
    ++cursor_;
    invalidate_review();
}

core::Result Document::accept(Review review) {
    if (!pending_ || review.id != pending_->id) return {Verdict::Invalid};
    auto& job = *pending_;
    if (const auto status = check(job.target); status != Verdict::Ready) {
        invalidate_review();
        return {status};
    }
    if (!review.serial || review != job.review || !job.reviewed_diff.changed)
        return {Verdict::Invalid};
    // Leave room to undo, redo with fresh IDs and undo the entire branch.
    std::size_t ids = 2;
    for (std::size_t i = 0; i < cursor_; ++i)
        if (history_[i].edit != Edit::Correction) ++ids;
    if (maximum - last_layer_ < ids || !can_advance(3 * (cursor_ + 1), target_.layer))
        return {Verdict::Invalid};
    const auto damage = job.reviewed_diff.bounds;
    if (!fits_history(plane_bytes())) return {Verdict::Invalid, {}, false, true};
    const bool asset = job.placement == Placement::Asset;
    const auto source = index_of(job.target.layer);
    Step step{source, damage, {}, asset ? Edit::Asset : Edit::Replace, {}, cursor_,
              area(damage) == job.reviewed_diff.changed};

    // No further allocation. A region decision copies back only excluded
    // pixels, never applying fractional mask coverage a second time.
    if (job.reviewed_diff.changed != job.diff.changed) {
        const auto b = job.diff.bounds;
        for (int y = b.top; y < b.bottom; ++y) {
            for (int x = b.left; x < b.right; ++x) {
                const auto i = offset(x, y, width_);
                if (!included(x, y)) job.proposed[i] = asset ? Rgba8{} : layers_[source].pixels[i];
            }
        }
    }
    history_.resize(cursor_);
    history_.push_back(std::move(step));
    const auto info = asset ? LayerInfo{} : layers_[source].info;
    insert(history_.back(), Layer{info, std::move(job.proposed), false, cursor_});
    pending_.reset();
    return {Verdict::Ready, damage, true};
}

bool Document::adopted_pixel(std::size_t index, int x, int y) const noexcept {
    const auto& layer = layers_[index];
    const auto origin = *layer.accepted_at;
    const auto& insertion = history_[origin];
    if (!contains(insertion.damage, x, y)) return false;
    if (insertion.solid) return true;

    // A replacement's hidden source cannot be edited or inserted above.
    // An asset always starts from transparent black. Unapproved pixels equal
    // that base in the live plane AND every applied correction's before-image.
    // Inspect those images only on equality, so painting back the original
    // color cannot lose permission. Redo belongs to a different future.
    const auto i = offset(x, y, width_);
    const auto base = insertion.edit == Edit::Asset ? Rgba8{} : layers_[index - 1].pixels[i];
    if (layer.pixels[i] != base) return true;
    for (std::size_t k = origin + 1; k < cursor_; ++k) {
        const auto& step = history_[k];
        const auto b = step.damage;
        if (step.edit != Edit::Correction || step.adoption != origin || !contains(b, x, y)) continue;
        if (!step.indices.empty()) {
            // Sparse entries contain actual changes only, in row order.
            if (std::ranges::binary_search(step.indices, static_cast<std::uint32_t>(i))) return true;
        } else if (step.removed.pixels[offset(x - b.left, y - b.top, b.right - b.left)] != base) {
            return true;
        }
    }
    return false;
}

void Document::swap_correction(Step& step) noexcept {
    auto& layer = layers_[step.source];
    auto& other = step.removed.pixels;
    if (!step.indices.empty()) {
        for (std::size_t j = 0; j < step.indices.size(); ++j)
            std::swap(layer.pixels[step.indices[j]], other[j]);
    } else {
        const auto b = step.damage;
        std::size_t j = 0;
        for (int y = b.top; y < b.bottom; ++y)
            for (int x = b.left; x < b.right; ++x)
                std::swap(layer.pixels[offset(x, y, width_)], other[j++]);
    }
    target_.layer = layer.info.id;
    ++target_.revision;
    invalidate_review();
}

core::Result Document::correct(Target expected, Selection selection, ImageView patch) {
    if (const auto status = check(expected); status != Verdict::Ready) return {status};
    const auto index = index_of(expected.layer);
    const auto& layer = layers_[index];
    if (!layer.accepted_at || !selection.region || !can_advance(3 * (cursor_ + 1), expected.layer))
        return {Verdict::Invalid};
    const auto b = *selection.region;
    if (!inside(b, width_, height_) || !matches(patch, b.right - b.left, b.bottom - b.top) ||
        !valid_mask(selection, b)) return {Verdict::Invalid};
    const auto mask = selection.mask.value_or(std::span<const std::uint8_t>{});
    const auto input = patch.pixels.size_bytes() + mask.size();
    if (reserved_bytes() + input > limits_.max_working_bytes) return {Verdict::Invalid};
    const auto sample = [&](int x, int y, Rgba8 before) {
        const auto j = offset(x - b.left, y - b.top, patch.width);
        if ((!mask.empty() && !mask[j]) || !adopted_pixel(index, x, y)) return before;
        return replace(before, patch.pixels[j], mask.empty() ? std::uint8_t{255} : mask[j]);
    };
    Diff diff;
    for (int y = b.top; y < b.bottom; ++y) {
        for (int x = b.left; x < b.right; ++x) {
            const auto before = layer.pixels[offset(x, y, width_)];
            const auto after = sample(x, y, before);
            if (before != after) record(diff, x, y, before, after);
        }
    }
    if (!diff.changed) return {Verdict::Invalid};

    // Swap one alternate image, choosing the smaller of a tight rectangle
    // and indexed pixels. Prepare it before releasing Redo, even for aliases
    // of the destination view or a pending candidate.
    const auto box = diff.bounds;
    const auto dense = area(box) * sizeof(Rgba8);
    const auto sparse = diff.changed * (sizeof(std::uint32_t) + sizeof(Rgba8));
    const auto bytes = std::min(dense, sparse);
    if (!fits_history(bytes)) return {Verdict::Invalid, {}, false, true};
    if (reserved_bytes() + input + bytes > limits_.max_working_bytes) return {Verdict::Invalid};
    Step step{index, box, {}, Edit::Correction, {}, *layer.accepted_at};
    auto& pixels = step.removed.pixels;
    if (sparse < dense) step.indices.reserve(diff.changed);
    pixels.reserve(sparse < dense ? diff.changed : area(box));
    for (int y = box.top; y < box.bottom; ++y) {
        for (int x = box.left; x < box.right; ++x) {
            const auto i = offset(x, y, width_);
            const auto after = sample(x, y, layer.pixels[i]);
            if (sparse < dense) {
                if (after == layer.pixels[i]) continue;
                step.indices.push_back(static_cast<std::uint32_t>(i));
            }
            pixels.push_back(after);
        }
    }
    history_.resize(cursor_);
    history_.push_back(std::move(step));
    swap_correction(history_.back());
    ++cursor_;
    return {Verdict::Ready, box, true};
}

core::Result Document::undo(Target expected) {
    if (const auto status = idle(expected); status != Verdict::Ready) return {status};
    if (!cursor_) return {Verdict::Invalid};
    auto& step = history_[cursor_ - 1];
    auto& source = layers_[step.source];
    if (source.locked || !can_advance(cursor_ - 1, source.info.id)) return {Verdict::Invalid};
    if (step.edit == Edit::Correction) {
        swap_correction(step);
        --cursor_;
        return {Verdict::Ready, step.damage, true};
    }
    auto& result = layers_[step.source + 1];
    if (result.locked) return {Verdict::Invalid};
    step.removed = std::move(result);
    layers_.erase(layers_.begin() + static_cast<std::ptrdiff_t>(step.source + 1));
    source.info.visible = true;
    target_.layer = source.info.id;
    ++target_.revision;
    --cursor_;
    invalidate_review();
    return {Verdict::Ready, step.damage, true};
}

core::Result Document::redo(Target expected) {
    if (const auto status = idle(expected); status != Verdict::Ready) return {status};
    if (!redo_depth()) return {Verdict::Invalid};
    auto& step = history_[cursor_];
    const auto& source = layers_[step.source];
    if (source.locked || step.removed.locked || !can_advance(cursor_ + 1, source.info.id))
        return {Verdict::Invalid};
    if (step.edit == Edit::Correction) {
        swap_correction(step);
        ++cursor_;
    } else {
        if (last_layer_ == maximum) return {Verdict::Invalid};
        insert(step, std::move(step.removed));
    }
    return {Verdict::Ready, step.damage, true};
}

std::span<const Schema> schemas() noexcept {
    constexpr auto pixels = Limits{}.max_pixels;
    constexpr auto layers = max_input_layers + Limits{}.history.max_edits;
    constexpr auto edits = Limits{}.history.max_edits;
    constexpr auto working = Limits{}.max_working_bytes;
    static constexpr Field id{"id", "uint64", "request", 1, maximum};
    static constexpr Field target{"target", "Target", "document"};
    static constexpr Field region{"region", "Bounds", "document_px", 0, max_side};
    static constexpr Field bounds{"bounds", "Bounds", "document_px", 0, max_side};
    static constexpr Field review{"review", "Review", "request_target_serial"};
    static constexpr Field diff{"diff", "Diff", "px"};
    static constexpr Field width{"width", "int", "px", 1, max_side};
    static constexpr Field height{"height", "int", "px", 1, max_side};
    static constexpr Field rgba{"pixels", "Rgba8[]", "px", 1, pixels, {}, 1, pixels};
    static constexpr Field difference{"difference", "uint8[]", "channel_delta", 0, 255, {}, 1, pixels};
    static constexpr Field changed{"changed", "size", "px", 0, pixels};
    static constexpr Field removed{"removed", "size", "px", 0, pixels};
    static constexpr Field locked{"locked", "bool", "flag", 0, 1};
    static constexpr std::array binding{Field{"document", "uint64", "document_id", 1, maximum},
        Field{"revision", "uint64", "revision", 0, maximum}, Field{"layer", "uint64", "layer_id", 1, maximum}};
    static constexpr Field cut{"cut", "uint64", "cut_id", 1, maximum};
    static constexpr Field position{"frame", "int", "frame_1_based", 1, std::numeric_limits<int>::max()};
    static constexpr Field frame{"frame", "Inbetween", "frame_binding", 0, 1, "none"};
    static constexpr std::array cel{Field{"id", "uint64", "cel_id", 1, maximum}, binding[1]};
    static constexpr std::array keyframe{cut, position, Field{"cel", "Cel", "cel"}};
    static constexpr std::array inbetween{Field{"base", "Target", "source"}, cut,
        Field{"epoch", "uint64", "interval_generation", 1, maximum}, Field{"left", "Keyframe", "exclusive"},
        Field{"right", "Keyframe", "exclusive"}, position, Field{"cell", "Cel", "cel"},
        Field{"role", "FrameRole", "inbetween", 1, 1}, Field{"locked", "bool", "flag", 0, 0}};
    static constexpr std::array command{Field{"id", "string", "operation_id"},
        Field{"version", "uint32", "operation_version", 1, 1}, target,
        Field{"arguments", "Arguments", "operation_inputs"}, frame};
    static constexpr std::array outcome{Field{"verdict", "Verdict", "status", 0, 3},
        Field{"error", "Error", "status", 0, static_cast<unsigned>(Error::Allocation)},
        Field{"output", "Output", "operation_result", 0, 1, "none"},
        Field{"current", "Target", "on_success", 0, 1, "none"},
        Field{"inserted", "uint64", "layer_id", 1, maximum, "0"}};
    static constexpr std::array box{Field{"left", "int", "px", 0, max_side},
        Field{"top", "int", "px", 0, max_side}, Field{"right", "int", "exclusive_px", 0, max_side},
        Field{"bottom", "int", "exclusive_px", 0, max_side}};
    static constexpr std::array band{box[1], box[3]};
    static constexpr std::array pixel{Field{"r", "uint8", "straight", 0, 255},
        Field{"g", "uint8", "straight", 0, 255}, Field{"b", "uint8", "straight", 0, 255},
        Field{"a", "uint8", "alpha", 0, 255}};
    static constexpr std::array image{width, height, rgba};
    static constexpr std::array info{Field{"id", "uint64", "layer_id", 1, maximum},
        Field{"visible", "bool", "flag", 0, 1}, Field{"opacity", "uint16", "alpha", 0, 65535}};
    static constexpr std::array layer{Field{"info", "LayerInfo", "layer"},
        Field{"image", "ImageView", "RGBA8_px", 1, pixels}, locked};
    static constexpr std::array request{id, target, region, rgba,
        Field{"mask", "uint8[]", "coverage", 0, 255, {}, 0, pixels}};
    static constexpr std::array token{id, target, Field{"serial", "uint64", "review_id", 1, maximum}};
    static constexpr std::array delta{bounds, Field{"selected", "size", "px", 0, pixels}, changed, removed};
    static constexpr std::array comparison{review, Field{"original", "ImageView", "RGBA8_px", 1, pixels},
        Field{"proposed", "ImageView", "RGBA8_px", 1, pixels}, diff, difference};
    static constexpr std::array component{Field{"id", "uint32", "region_id", 1, pixels}, bounds, changed, removed};
    static constexpr std::array choice{review, diff};
    static constexpr std::array preview{width, height,
        Field{"original", "Rgba8[]", "px", 1, 1024 * 1024, {}, 1, 1024 * 1024},
        Field{"proposed", "Rgba8[]", "px", 1, 1024 * 1024, {}, 1, 1024 * 1024},
        Field{"difference", "uint8[]", "channel_delta", 0, 255, {}, 1, 1024 * 1024}};
    static constexpr std::array audit{Field{"inside", "Diff", "px"}, Field{"unchanged", "size", "px", 0, pixels},
        Field{"boundary_changed", "size", "px", 0, pixels}, Field{"outside_changed", "size", "px", 0, pixels}};
    static constexpr std::array progress{id, target, Field{"placement", "Placement", "mode", 0, 1}, region,
        Field{"rows_received", "int", "crop_px", 0, max_side},
        Field{"document_rows", "int", "document_px", 0, max_side}, Field{"reviewed", "bool", "flag", 0, 1},
        Field{"reserved_bytes", "uint64", "bytes", 0, working}};
    static constexpr std::array history{Field{"max_edits", "size", "entries", 0, edits},
        Field{"max_bytes", "size", "bytes", 0, Limits{}.history.max_bytes}};
    static constexpr std::array limits{Field{"max_pixels", "size", "px", 1, pixels},
        Field{"max_preview_bytes", "size", "bytes", 0, Limits{}.max_preview_bytes},
        Field{"history", "HistoryLimits", "limits"}, Field{"max_working_bytes", "uint64", "bytes", 0, working}};
    static constexpr std::array state{target, Field{"readiness", "Verdict", "status", 0, 3},
        Field{"layers", "size", "layers", 1, layers}, Field{"undo", "size", "entries", 0, edits},
        Field{"redo", "size", "entries", 0, edits}, Field{"history_bytes", "size", "bytes", 0, Limits{}.history.max_bytes},
        Field{"storage_bytes", "uint64", "bytes", 0, working}, Field{"pending", "Progress", "request", 0, 1, "none"},
        Field{"limits", "Limits", "limits"}, frame, width, height};
    static constexpr std::array result{Field{"verdict", "Verdict", "status", 0, 3},
        Field{"damage", "Bounds", "document_px", 0, max_side}, Field{"committed", "bool", "flag", 0, 1},
        Field{"history_limit_exceeded", "bool", "flag", 0, 1}};
    static constexpr std::array types{
        Schema{"Command", command}, Schema{"Outcome", outcome},
        Schema{"Target", binding}, Schema{"Bounds", box}, Schema{"RowBand", band},
        Schema{"Cel", cel}, Schema{"Keyframe", keyframe}, Schema{"Inbetween", inbetween},
        Schema{"Rgba8", pixel}, Schema{"ImageView", image},
        Schema{"LayerInfo", info}, Schema{"LayerView", layer}, Schema{"Request", request}, Schema{"Review", token},
        Schema{"Diff", delta}, Schema{"Comparison", comparison}, Schema{"Region", component},
        Schema{"RegionReview", choice}, Schema{"Preview", preview}, Schema{"Audit", audit},
        Schema{"Progress", progress}, Schema{"HistoryLimits", history}, Schema{"Limits", limits},
        Schema{"State", state}, Schema{"core::Result", result}};
    return types;
}

std::span<const Operation> operations() noexcept {
    static constexpr Field region{"region", "Bounds", "document_px", 0, max_side, "layer"};
    static constexpr Field mask{"mask", "uint8[]", "coverage", 0, 255, "255", 1, Limits{}.max_pixels};
    static constexpr Field image{"image", "ImageView", "RGBA8_px", 0, Limits{}.max_pixels, "empty_padding_only"};
    static constexpr Field request{"id", "uint64", "request", 1, maximum};
    static constexpr Field token{"review", "Review", "request_target_serial", 1, maximum};
    static constexpr std::array area_fields{region, mask};
    static constexpr std::array patch_fields{Field{"region", "Bounds", "document_px", 0, max_side},
        mask, Field{"patch", "ImageView", "RGBA8_px", 1, Limits{}.max_pixels}};
    static constexpr std::array receive_fields{request, image,
        Field{"row", "int", "crop_px", 0, max_side - 1, "none"},
        Field{"band", "RowBand", "document_px", 0, max_side, "none"}};
    static constexpr std::array id_fields{request};
    static constexpr std::array discard_fields{request, Field{"serial", "uint64", "review_id", 1, maximum, "none"}};
    static constexpr std::array review_fields{token};
    static constexpr std::array choose_fields{token,
        Field{"ids", "uint32[]", "ascending_region_id", 1, Limits{}.max_pixels, {}, 1, Document::max_regions}};
    static constexpr std::array preview_fields{token, Field{"crop", "Bounds", "document_px", 0, max_side},
        Field{"stride", "int", "px", 1, max_side, "1"}};
    static constexpr std::array measure_fields{
        Field{"before", "ImageView", "RGBA8_px", 1, Limits{}.max_pixels},
        Field{"after", "ImageView", "RGBA8_px", 1, Limits{}.max_pixels},
        region, mask, Field{"threshold", "uint8", "channel_delta", 0, 255, "0"}};
    static constexpr std::array layer_fields{Field{"index", "size", "stack_index", 0,
        max_input_layers + Limits{}.history.max_edits - 1}};
    static constexpr std::array select_fields{Field{"layer", "uint64", "layer_id", 1, maximum}};
    static constexpr std::array lock_fields{Field{"locked", "bool", "flag", 0, 1}};
    static constexpr std::array drawing_fields{Field{"active", "bool", "flag", 0, 1}};
    static constexpr Bounds crop{0, 0, 2, 1};
    static constexpr std::array<Rgba8, 2> original{}, pixels{{{11, 37, 101, 255}, {90, 80, 70, 128}}};
    static constexpr std::array<RegionId, 1> first{1};
    static constexpr ImageView reply{2, 1, pixels};
    static const std::array table{
        Operation{"aiedit.state", "版・履歴・受領行数を確認", Access::Read, Effect::Inspect,
                  {}, "State", op::State{}},
        Operation{"aiedit.layer", "下から指定した層を参照", Access::Read, Effect::Inspect,
                  layer_fields, "LayerView", op::Layer{0}},
        Operation{"aiedit.prepare", "置換用の許可画素を切り出す", Access::ExportCrop, Effect::Prepare,
                  area_fields, "Request", op::Prepare{{crop, {}}}},
        Operation{"aiedit.asset", "原画を送らず素材の配置先を固定", Access::Place, Effect::Prepare,
                  area_fields, "RequestId", op::Asset{{crop, {}}}},
        Operation{"aiedit.receive", "全体または続きの行を受領", Access::Receive, Effect::Receive,
                  receive_fields, "Verdict", op::Receive{0, reply}},
        Operation{"aiedit.compare", "全候補と原画を比較", Access::Review, Effect::Review,
                  id_fields, "Comparison", op::Compare{}},
        Operation{"aiedit.regions", "実差分の4連結領域を列挙", Access::Review, Effect::Inspect,
                  review_fields, "Region[]", op::Regions{}},
        Operation{"aiedit.choose", "採用する領域を指定して再確認", Access::Review, Effect::Review,
                  choose_fields, "RegionReview", op::Choose{{}, first}},
        Operation{"aiedit.preview", "確認中の範囲を等倍または縮小表示", Access::Review, Effect::Inspect,
                  preview_fields, "Preview", op::Preview{{}, crop}},
        Operation{"aiedit.measure", "境界・対象内外の変化を測定", Access::Read, Effect::Inspect,
                  measure_fields, "Audit", op::Measure{{2, 1, original}, reply}},
        Operation{"aiedit.cancel", "保留中の依頼を取り消す", Access::Discard, Effect::Discard,
                  id_fields, "Verdict", op::Cancel{}},
        Operation{"aiedit.reject", "受領済みの候補を却下", Access::Discard, Effect::Discard,
                  discard_fields, "Verdict", op::Reject{}},
        Operation{"aiedit.accept", "確認済みの画素を別層に採用", Access::Accept, Effect::Commit,
                  review_fields, "core::Result", op::Accept{}},
        Operation{"aiedit.correct", "採用した画素だけを手直し", Access::Correct, Effect::Commit,
                  patch_fields, "core::Result", op::Correct{{crop, {}}, {2, 1, original}}},
        Operation{"aiedit.undo", "直前の採用または修正を戻す", Access::History, Effect::Undo,
                  {}, "core::Result", op::Undo{}},
        Operation{"aiedit.redo", "取り消した画素を戻す", Access::History, Effect::Redo,
                  {}, "core::Result", op::Redo{}},
        Operation{"aiedit.select", "作業層を選ぶ", Access::Host, Effect::Revision,
                  select_fields, "Verdict", op::Select{8}},
        Operation{"aiedit.lock", "選択層の保護を変更", Access::Host, Effect::Revision,
                  lock_fields, "Verdict", op::Lock{true}},
        Operation{"aiedit.selection_changed", "選択範囲の変更を通知", Access::Host, Effect::Revision,
                  {}, "Verdict", op::SelectionChanged{}},
        Operation{"aiedit.drawing", "ペン接触状態を通知", Access::Host, Effect::Contact,
                  drawing_fields, "Verdict", op::Drawing{true}},
        Operation{"aiedit.scoped_preview", "許可した画素だけで縮小比較", Access::ScopedPreview,
                  Effect::Inspect, preview_fields, "Preview", op::ScopedPreview{{}, crop, 2}}
    };
    static_assert(table.size() == std::variant_size_v<Arguments>);
    return table;
}

Rules Operation::rules() const noexcept {
    Rules r{};
    r.needs_scope = access == Access::ExportCrop || access == Access::Place ||
                    access == Access::Correct || access == Access::ScopedPreview;
    for (const auto& field : inputs) {
        if (field.type == "Review") r.needs_review = true;
        if (field.unit == "request" || r.needs_review) r.needs_request = true;
    }
    switch (effect) {
    case Effect::Inspect: r.retry = r.needs_review ? Retry::Recompare : Retry::Read; break;
    case Effect::Prepare: case Effect::Discard: r.retry = Retry::CheckPending; break;
    case Effect::Receive: r.retry = Retry::ResumeRows; break;
    case Effect::Review: r.retry = Retry::Recompare; break;
    case Effect::Commit: case Effect::Undo: case Effect::Redo:
        r.revision = RevisionChange::Always;
        r.retry = Retry::CheckRevision;
        r.reverse_id = effect == Effect::Undo ? "aiedit.redo" : "aiedit.undo";
        break;
    case Effect::Revision:
        r.revision = id == "aiedit.selection_changed" ? RevisionChange::Always : RevisionChange::IfChanged;
        r.retry = Retry::Host;
        break;
    case Effect::Contact: r.retry = Retry::Host; break;
    }
    return r;
}

ReplayExample example_replay() noexcept {
    static constexpr std::array<Rgba8, 2> blank{};
    static constexpr std::string_view steps[]{"aiedit.asset", "aiedit.receive", "aiedit.compare",
        "aiedit.accept", "aiedit.undo", "aiedit.redo"};
    return {{17, 0, 7}, {2, 1, blank}, steps};
}

Command Operation::example(Target target, RequestId request, Review review) const {
    Command command{id, version, target, sample};
    std::visit([&](auto& arg) {
        if constexpr (requires { arg.id; }) arg.id = request;
        if constexpr (requires { arg.review; }) arg.review = review;
    }, command.arguments);
    return command;
}

namespace {
bool same_scope(Selection a, Selection b) {
    if (a.region.has_value() != b.region.has_value() || a.mask.has_value() != b.mask.has_value())
        return false;
    if (a.region && (a.region->left != b.region->left || a.region->top != b.region->top ||
                     a.region->right != b.region->right || a.region->bottom != b.region->bottom))
        return false;
    return !a.mask || (a.mask->size() <= Limits{}.max_pixels && std::ranges::equal(*a.mask, *b.mask));
}

Outcome status(Verdict verdict) {
    if (verdict == Verdict::Busy) return {verdict, Error::Busy};
    if (verdict == Verdict::Stale) return {verdict, Error::Stale};
    if (verdict == Verdict::Ready) return {verdict, Error::None};
    return {};
}

Outcome edited(core::Result result) {
    auto out = status(result.verdict);
    if (result.history_limit_exceeded) out.error = Error::HistoryLimit;
    out.output = result;
    return out;
}
} // namespace

Outcome execute(Document& doc, const Authority& granted, const Command& command) {
    const auto catalog = operations();
    const auto def = std::ranges::find(catalog, command.id, &Operation::id);
    const Outcome denied{Verdict::Invalid, Error::Denied};
    if (def == catalog.end()) return {Verdict::Invalid, Error::UnknownOperation};
    if (command.version != def->version) return {Verdict::Invalid, Error::UnsupportedVersion};
    if (command.arguments.index() != def->sample.index()) return {Verdict::Invalid, Error::WrongArguments};
    const auto target = command.target;
    if (granted.access != def->access || granted.target != target ||
        (!granted.operation.empty() && granted.operation != command.id) ||
        granted.frame != command.frame || command.frame != doc.frame_binding()) return denied;
    if (def->effect == Effect::Discard) {
        const auto pending = doc.progress();
        if (!pending || pending->target != target) return denied;
    } else if (const auto v = check_proposal(doc.target(), target, false); v != Verdict::Ready) {
        return status(v);
    }
    const auto value = [&](auto optional) -> Outcome {
        if (optional) return {Verdict::Ready, Error::None, std::move(*optional)};
        const auto v = doc.check(target);
        return v == Verdict::Ready ? Outcome{} : status(v);
    };
    try {
        return std::visit([&](const auto& arg) -> Outcome {
            using A = std::decay_t<decltype(arg)>;
            if constexpr (requires { arg.id; }) {
                if (!arg.id || arg.id != granted.request) return denied;
            }
            if constexpr (std::is_same_v<A, op::Reject>) {
                if (arg.serial && (!*arg.serial || *arg.serial != granted.serial)) return denied;
            }
            if constexpr (std::is_same_v<A, op::Reject> || std::is_same_v<A, op::Cancel>) {
                if (granted.serial && !doc.reviewed({arg.id, target, granted.serial}))
                    return status(Verdict::Stale);
            }
            if constexpr (requires { arg.review; }) {
                if (!arg.review.serial || arg.review.target != target || arg.review.id != granted.request ||
                    arg.review.serial != granted.serial) return denied;
            }
            if constexpr (requires { arg.selection; } && !std::is_same_v<A, op::Measure>) {
                if (!granted.scope || !same_scope(*granted.scope, arg.selection)) return denied;
            }
            // Borrowed planes, raw differences and component metadata are
            // for full local review. A scoped reader gets a separate copy.
            if (granted.scope && (def->access == Access::Review || std::is_same_v<A, op::Layer>)) {
                const auto image = doc.layer_at(0).image;
                const auto b = granted.scope->region.value_or(Bounds{0, 0, image.width, image.height});
                if (granted.scope->mask || b.left || b.top || b.right != image.width || b.bottom != image.height)
                    return denied;
            }
            if constexpr (std::is_same_v<A, op::State>) {
                return {Verdict::Ready, Error::None, State{target, doc.check(target), doc.layer_count(),
                    doc.undo_depth(), doc.redo_depth(), doc.history_bytes(), doc.storage_bytes(),
                    doc.progress(), doc.limits(), doc.frame_binding()}};
            } else if constexpr (std::is_same_v<A, op::Layer>) {
                if (arg.index >= doc.layer_count()) return {};
                const auto layer = doc.layer_at(arg.index);
                if (granted.scope && layer.info.id != target.layer) return denied;
                return {Verdict::Ready, Error::None, layer};
            } else if constexpr (std::is_same_v<A, op::Prepare>) return value(doc.prepare(target, arg.selection));
            else if constexpr (std::is_same_v<A, op::Asset>) return value(doc.prepare_asset(target, arg.selection));
            else if constexpr (std::is_same_v<A, op::Receive>) {
                if (arg.row && arg.band) return {};
                if (arg.band) return status(doc.receive_band(arg.id, target, *arg.band, arg.image));
                return status(arg.row ? doc.receive_rows(arg.id, target, *arg.row, arg.image)
                                      : doc.receive(arg.id, target, arg.image));
            } else if constexpr (std::is_same_v<A, op::Compare>) return value(doc.compare(arg.id));
            else if constexpr (std::is_same_v<A, op::Regions>) return value(doc.regions(arg.review));
            else if constexpr (std::is_same_v<A, op::Choose>) return value(doc.choose_regions(arg.review, arg.ids));
            else if constexpr (std::is_same_v<A, op::Preview>) return value(doc.preview(arg.review, arg.crop, arg.stride));
            else if constexpr (std::is_same_v<A, op::ScopedPreview>) {
                if (!granted.scope) return denied;
                return value(doc.scoped_preview(arg.review, *granted.scope, arg.crop, arg.stride));
            }
            else if constexpr (std::is_same_v<A, op::Measure>)
                return value(measure(arg.before, arg.after, arg.selection, arg.threshold));
            else if constexpr (std::is_same_v<A, op::Cancel>)
                return status(doc.cancel(arg.id) ? Verdict::Ready : Verdict::Invalid);
            else if constexpr (std::is_same_v<A, op::Reject>)
                return status(doc.reject(arg.id) ? Verdict::Ready : Verdict::Invalid);
            else if constexpr (std::is_same_v<A, op::Accept>) return edited(doc.accept(arg.review));
            else if constexpr (std::is_same_v<A, op::Correct>) return edited(doc.correct(target, arg.selection, arg.patch));
            else if constexpr (std::is_same_v<A, op::Undo>) return edited(doc.undo(target));
            else if constexpr (std::is_same_v<A, op::Redo>) return edited(doc.redo(target));
            else if constexpr (std::is_same_v<A, op::Select>) return status(doc.select_layer(target, arg.layer));
            else if constexpr (std::is_same_v<A, op::Lock>) return status(doc.set_locked(target, arg.locked));
            else if constexpr (std::is_same_v<A, op::SelectionChanged>) return status(doc.selection_changed(target));
            else {
                static_assert(std::is_same_v<A, op::Drawing>);
                doc.set_drawing(arg.active);
                return status(Verdict::Ready);
            }
        }, command.arguments);
    } catch (const std::bad_alloc&) {
        return {Verdict::Invalid, Error::Allocation};
    }
}

std::string_view recovery_ja(Error error) noexcept {
    switch (error) {
    case Error::None: return {};
    case Error::UnknownOperation:
    case Error::UnsupportedVersion:
    case Error::WrongArguments: return "操作定義を取得し、ID・版・引数型を照合してください。";
    case Error::Denied: return "対象・権限・許可範囲・確認番号をホストで再確認してください。";
    case Error::Busy: return "離筆を待ち、同版の未受領行から再開するか再比較してください。";
    case Error::Stale: return "旧依頼を破棄し、現版で範囲と原画を再確認してください。";
    case Error::HistoryLimit: return "履歴を維持しました。変更量を減らすか別の作業文書を使用してください。";
    case Error::Allocation: return "空きメモリを確保し、状態を確認して再試行してください。";
    case Error::Invalid: return "対象層、寸法、マスク、進捗、容量を確認し、必要なら再比較してください。";
    }
    return {};
}
} // namespace slopigment::studio::aiedit
