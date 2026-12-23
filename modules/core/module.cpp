// SPDX-License-Identifier: Apache-2.0
#include "modules/core/module.hpp"
#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace slopigment::studio::core {
namespace {
constexpr Verdict check_write(Target live, Target expected, bool drawing) {
    const auto status = check_proposal(live, expected, drawing);
    if (status == Verdict::Ready && live.revision == std::numeric_limits<std::uint64_t>::max())
        return Verdict::Invalid; // Never reuse a revision, even after Undo.
    return status;
}

constexpr Target last{1, std::numeric_limits<std::uint64_t>::max(), 1};
constexpr Target penultimate{1, last.revision - 1, 1};
static_assert(check_write(penultimate, penultimate, false) == Verdict::Ready);
static_assert(check_write(last, last, false) == Verdict::Invalid);
static_assert(check_write(last, penultimate, false) == Verdict::Stale);

constexpr std::size_t list_links = 2 * sizeof(void*);
// Allow for a pixel tile and a node plus small bucket array in each of the
// stroke and canvas maps. A fresh tile also needs room on Redo.
constexpr std::size_t map_allowance = 160;
constexpr std::size_t tile_cost = Canvas::tile_bytes() + 2 * map_allowance;
constexpr int tile_side = Canvas::side;
static_assert(Canvas::tile_bytes() == tile_side * tile_side * sizeof(std::uint16_t));

constexpr Result over_budget(Bounds restored = {}) {
    return {Verdict::Invalid, restored, false, true};
}

std::size_t tile_area(Bounds box) {
    const int columns = (box.right - 1) / tile_side - box.left / tile_side + 1;
    const int rows = (box.bottom - 1) / tile_side - box.top / tile_side + 1;
    return static_cast<std::size_t>(columns * rows);
}
} // namespace

// Bound one append before Stroke can allocate any backups. Rounded centres
// move monotonically on each axis. Each tile boundary crossed by the centre
// adds at most one row or column to its initial square of possible tiles.
std::size_t Document::tile_allowance(Sample from, Sample to, int radius, Bounds& extent,
                                     std::size_t touched) const {
    const Bounds sweep{std::max(0, std::min(from.x, to.x) - radius),
                       std::max(0, std::min(from.y, to.y) - radius),
                       std::min(layers_.width(), std::max(from.x, to.x) + radius + 1),
                       std::min(layers_.height(), std::max(from.y, to.y) + radius + 1)};
    extent.include(sweep);
    const int span = 1 + 2 * ((radius + tile_side - 1) / tile_side);
    const int crossings = std::abs(from.x / tile_side - to.x / tile_side) +
                          std::abs(from.y / tile_side - to.y / tile_side);
    const auto corridor = static_cast<std::size_t>(span * (span + crossings));
    return std::min({tile_area(sweep), corridor, tile_area(extent) - touched});
}

RasterSnapshot::RasterSnapshot(int width, int height, std::span<const LayerModel::InitialLayer> ink,
                               LayerId selected, LayerId last_issued, std::uint32_t dpi,
                               std::uint64_t revision)
    : layers_(width, height, ink, selected, last_issued), dpi_(dpi), source_{0, revision, selected} {}

void RasterSnapshot::insert_tile(LayerId id, int column, int row, const Canvas::Tile& pixels) {
    if (source_.document) throw std::invalid_argument("committed snapshot");
    layers_.insert_tile(id, column, row, pixels);
}

void RasterSnapshot::lock_layer(LayerId id) {
    if (source_.document) throw std::invalid_argument("committed snapshot");
    (void)layers_.canvas(id); // reject paper and unknown IDs
    locked_.insert(id);
}

RasterSnapshot::RasterSnapshot(const Document& document)
    : layers_(document.layers().clone()), dpi_(document.dpi()), source_(document.target()) {
    for (std::size_t i = 1; i < layers_.layer_count(); ++i) {
        const auto id = layers_.layer_at(i).id;
        if (document.locked(id)) locked_.insert(id);
    }
}

std::optional<RasterSnapshot> Document::snapshot(std::size_t tile_byte_limit) const {
    if (drawing()) return std::nullopt;
    if (layers_.has_color())
        throw std::invalid_argument("ink snapshot cannot preserve color layers");
    auto remaining = tile_byte_limit / Canvas::tile_bytes();
    for (std::size_t i = 1; i < layers_.layer_count(); ++i) {
        const auto count = layers_.canvas(layers_.layer_at(i).id).tile_count();
        if (count > remaining) throw std::length_error("snapshot tile limit");
        remaining -= count;
    }
    return RasterSnapshot(*this);
}

Document::Document(std::uint64_t id, int width, int height, HistoryLimits limits, ColorCapacity capacity)
    : layers_(width, height), id_(id), limits_(limits), capacity_(capacity) {
    if (!id_) throw std::invalid_argument("document ID must be nonzero");
}

Document::Document(std::uint64_t fresh_id, RasterSnapshot&& raster, HistoryLimits limits,
                   ColorCapacity capacity)
    : layers_(std::move(raster.layers_)), id_(fresh_id), limits_(limits), capacity_(capacity),
      dpi_(raster.dpi_),
      revision_(raster.source_.revision), locked_(std::move(raster.locked_)) {
    if (!id_ || id_ == raster.source_.document || layers_.layer_count() < 2 ||
        revision_ == std::numeric_limits<std::uint64_t>::max())
        throw std::invalid_argument("invalid initial document");
    std::size_t remaining = max_color_tiles(capacity_);
    for (const auto& layer : layers_.layers_) {
        if (!layer.color) continue;
        if (layer.color->tile_count() > remaining) throw std::length_error("document color tile limit");
        remaining -= layer.color->tile_count();
    }
}

Target Document::target() const noexcept {
    return {id_, revision_, layers_.selected_id()};
}

Verdict Document::check_idle(Target expected) const {
    return check_write(target(), expected, drawing());
}

std::optional<LayerInfo> Document::find_layer(LayerId id) const {
    for (std::size_t i = 1; i < layers_.layer_count(); ++i) {
        const auto info = layers_.layer_at(i);
        if (info.id == id) return info;
    }
    return std::nullopt;
}

std::optional<LayerInfo> Document::editable_layer(LayerId id) const {
    const auto info = find_layer(id);
    if (!info || !info->visible || !info->opacity || locked(id)) return std::nullopt;
    return info;
}

Verdict Document::check(Target expected) const {
    const auto status = check_idle(expected);
    if (status != Verdict::Ready) return status;
    return editable_layer(expected.layer) ? Verdict::Ready : Verdict::Invalid;
}

std::size_t Document::undo_depth() const noexcept {
    return edits_.size() - (drawing() ? 1u : 0u);
}

std::optional<LayerId> Document::undo_layer() const noexcept {
    if (!undo_depth()) return std::nullopt;
    return std::next(edits_.rbegin(), drawing() ? 1 : 0)->layer;
}

std::size_t Document::pending_bytes() const noexcept {
    return drawing() ? edits_.back().bytes : 0;
}

std::size_t Document::saved_tile_count() const noexcept {
    return saved_tiles_ + (drawing() ? edits_.back().saved_tiles : 0);
}

Result Document::append(Sample sample) {
    auto& pen = *contact_;
    if (!sample.contact || !sample.pressure || sample.x < 0 || sample.y < 0 ||
        sample.x >= layers_.width() || sample.y >= layers_.height()) {
        // Passing a gap to Stroke would finish it and discard its backups.
        pen.connected = false;
        return {Verdict::Ready};
    }
    auto& edit = edits_.back();
    auto& stroke = std::get<StrokeEdit>(edit.action);
    if (stroke.brush.builds_up() && !stroke.flow) return {Verdict::Ready};
    if (!pen.connected) {
        constexpr auto cost = sizeof(Segment) + list_links;
        if (pen.remaining < cost) return over_budget();
        pen.remaining -= cost;
        stroke.segments.emplace_back().live.emplace(*pen.canvas, stroke.brush, stroke.width, stroke.flow);
        pen.connected = true;
        pen.extent = {};
        pen.touched = 0;
    }
    auto& segment = stroke.segments.back();
    auto& samples = segment.samples;
    const auto from = samples.empty() ? sample : samples.back();
    // Stroke ignores exact repetitions, but a new segment must stamp again.
    if (!samples.empty() && from.x == sample.x && from.y == sample.y &&
        from.pressure == sample.pressure) return {Verdict::Ready};

    if (stroke.brush.builds_up()) {
        // Limit worst-case work before touching this packet's coverage.
        // As in the color mask, use a conservative Manhattan length.
        const int spacing = stroke.width.spacing(stroke.brush);
        const int distance = std::abs(from.x - sample.x) + std::abs(from.y - sample.y);
        const auto stamps = std::uint64_t(1 + (distance + spacing - 1) / spacing);
        const int diameter = 2 * stroke.brush.radius + 1;
        const auto area = stamps * std::min(diameter, layers_.width()) *
            std::min(diameter, layers_.height());
        if (area > color::DabPainter::max_area) return {Verdict::Invalid};
    }
    if (samples.size() == samples.capacity()) {
        const auto old = samples.capacity();
        const auto next = old ? 2 * old : 1;
        // Reallocation briefly holds both buffers. After it completes only
        // the capacity difference stays in use.
        if (next > pen.remaining / sizeof(Sample)) return over_budget();
        samples.reserve(next);
        if (samples.capacity() > pen.remaining / sizeof(Sample)) return over_budget();
        const auto peak = limits_.max_bytes - pen.remaining + samples.capacity() * sizeof(Sample);
        edit.bytes = std::max(edit.bytes, peak);
        pen.remaining -= (samples.capacity() - old) * sizeof(Sample);
    }
    const auto allowance = tile_allowance(from, sample, stroke.brush.radius,
                                          pen.extent, pen.touched);
    if (allowance > pen.remaining / tile_cost) return over_budget();
    const auto used = limits_.max_bytes - pen.remaining;
    edit.bytes = std::max(edit.bytes, used + allowance * tile_cost);

    samples.push_back(sample);
    const auto tiles = pen.canvas->tile_count();
    const auto saved = segment.live->saved_tile_count();
    const auto damage = segment.live->append(sample);
    const auto backups = segment.live->saved_tile_count() - saved;
    const auto added = backups + (pen.canvas->tile_count() - tiles);
    if (added > allowance) return over_budget();
    pen.remaining -= added * tile_cost;
    pen.touched += added;
    edit.saved_tiles += backups;
    return {Verdict::Ready, damage};
}

Bounds Document::StrokeEdit::restore() noexcept {
    Bounds damage;
    for (auto it = segments.rbegin(); it != segments.rend(); ++it) {
        if (!it->live) continue;
        damage.include(it->live->cancel());
        it->live.reset();
    }
    return damage;
}

Bounds Document::StrokeEdit::replay(Canvas& canvas) {
    Bounds damage;
    try {
        for (auto& segment : segments) {
            segment.live.emplace(canvas, brush, width, flow);
            damage.include(segment.live->append(segment.samples));
        }
    } catch (...) {
        restore();
        throw;
    }
    return damage;
}

Bounds Document::cancel_contact() noexcept {
    const auto damage = std::get<StrokeEdit>(edits_.back().action).restore();
    edits_.pop_back();
    contact_.reset();
    return damage;
}

void Document::commit_change() noexcept {
    while (!undone_.empty()) {
        history_bytes_ -= undone_.back().bytes;
        undone_.pop_back();
    }
    ++revision_;
}

void Document::publish_edit() noexcept {
    // Nothing can fail from here. The last edit already fits on its own.
    commit_change();
    const auto bytes = edits_.back().bytes;
    while (edits_.size() > limits_.max_edits || history_bytes_ > limits_.max_bytes - bytes) {
        history_bytes_ -= edits_.front().bytes;
        saved_tiles_ -= edits_.front().saved_tiles;
        edits_.pop_front();
    }
    history_bytes_ += bytes;
    saved_tiles_ += edits_.back().saved_tiles;
}

Result Document::ink(Target expected, InkEvent event, Brush brush, BrushPaint paint) {
    bool use_color;
    if (event.event == Event::Begin) {
        if (const auto status = check(expected); status != Verdict::Ready) return {status};
        if (!event.sample.contact || brush.radius < 1 || brush.radius > Canvas::max_radius ||
            brush.spacing < 0 || brush.spacing > brush.radius ||
            !brush.valid_tip() || !paint.width.valid())
            return {Verdict::Invalid};
        const auto p = paint.foreground;
        const bool buildup = brush.builds_up();
        if (p.r > p.a || p.g > p.a || p.b > p.a) return {Verdict::Invalid};
        // Initial wet contract: sample-driven Round/Uniform hue pickup.
        // Reject incompatible operations before creating the contact.
        if (paint.wet ? (!paint.pickup || brush.eraser || buildup || brush.shape != TipShape::Round)
                      : paint.pickup != 0)
            return {Verdict::Invalid};
        // Buildup interprets deposit as dab flow, so solid black does not
        // need a color-layer promotion simply to paint at low flow.
        use_color = (layers_.has_color() && layer_pixels(expected.layer).is_color()) ||
            (!brush.eraser && (p != color::Rgba16{0, 0, 0, 65535} ||
                              (!buildup && paint.deposit != 65535) || paint.wet));
    } else {
        const auto status = check_proposal(target(), expected, false);
        if (status != Verdict::Ready) return {status};
        if (!contact_) return {Verdict::Invalid};
        if (contact_->pointer != event.pointer) return {Verdict::Busy};
        if (event.event != Event::Cancel && event.event != Event::Move && event.event != Event::End)
            return {Verdict::Invalid};
        use_color = std::holds_alternative<ColorEdit>(edits_.back().action);
    }

    if (use_color) return color_ink(event, brush, paint);
    if (event.event == Event::Begin) {
        // Allocate the history slot before the first stamp. End just publishes it.
        constexpr auto cost = sizeof(Edit) + list_links;
        if (!limits_.max_edits || cost > limits_.max_bytes) return over_budget();
        auto& canvas = layers_.selected_canvas();
        edits_.emplace_back(expected.layer, cost, StrokeEdit{brush, paint.width, paint.deposit, {}});
        contact_ = Contact{event.pointer, &canvas, limits_.max_bytes - cost};
    } else if (event.event == Event::Cancel) return {Verdict::Ready, cancel_contact()};

    Bounds damage;
    try {
        auto change = append(event.sample);
        if (change.verdict != Verdict::Ready) {
            change.damage = cancel_contact();
            return change;
        }
        damage = change.damage;
    } catch (...) {
        cancel_contact(); // Includes partially stamped tiles on allocation failure.
        throw;
    }
    if (event.event != Event::End) return {Verdict::Ready, damage};

    contact_.reset();
    if (std::get<StrokeEdit>(edits_.back().action).segments.empty()) {
        edits_.pop_back();
        return {Verdict::Ready};
    }
    publish_edit();
    return {Verdict::Ready, damage, true};
}

std::optional<Proposal> Document::validate_proposal(
    Target expected, Bounds region, std::span<const Dab> dabs) const {
    const int width = layers_.width(), height = layers_.height();
    if (check(expected) != Verdict::Ready || dabs.empty() || dabs.size() > Proposal::max_dabs ||
        region.empty() || region.left < 0 || region.top < 0 ||
        region.right > width || region.bottom > height ||
        (region.right - region.left) * (region.bottom - region.top) > Proposal::max_region_pixels)
        return std::nullopt;

    auto ink = std::make_shared<Canvas>(width, height);
    Bounds damage;
    int budget = Proposal::max_pixels;
    for (const auto& dab : dabs) {
        if (dab.x < 0 || dab.x >= width || dab.y < 0 || dab.y >= height ||
            dab.radius < 1 || dab.radius > Canvas::max_radius || dab.alpha < 1 || dab.alpha > 65535)
            return std::nullopt;
        const int side = 2 * dab.radius + 1;
        budget -= side * side;
        const Bounds box{std::max(0, dab.x - dab.radius), std::max(0, dab.y - dab.radius),
                         std::min(width, dab.x + dab.radius + 1),
                         std::min(height, dab.y + dab.radius + 1)};
        if (budget < 0 || box.left < region.left || box.top < region.top ||
            box.right > region.right || box.bottom > region.bottom)
            return std::nullopt;
        damage.include(box);
        ink->dab({dab.x, dab.y, static_cast<std::uint16_t>(dab.alpha), true}, dab.radius);
    }
    return Proposal(expected, width, height, std::move(ink), damage);
}

LayerId Document::insert_layer(const AddedLayer& addition) {
    // After creation only non-allocating operations on known IDs remain.
    static_assert(std::is_nothrow_move_assignable_v<Canvas>);
    std::optional<Canvas> ink;
    if (const auto* source = std::get_if<std::shared_ptr<const Canvas>>(&addition.pixels))
        ink.emplace(**source);
    const auto selected = layers_.selected_id();
    // Prepare every potentially allocating part of reference metadata
    // before issuing an ID. No observer may access Document mid-operation.
    std::string name = addition.reference ? "Reference" : "";
    const auto next = layers_.last_layer_id() + 1;
    if (addition.reference) locked_.insert(next);
    LayerId layer;
    try {
        layer = layers_.create_layer();
    } catch (...) {
        if (addition.reference) locked_.erase(next);
        throw;
    }
    if (addition.reference) {
        layers_.layers_[layers_.ink_index(layer)].name = std::move(name);
        layers_.set_visible(layer, false);
    }
    if (ink) layers_.selected_canvas() = std::move(*ink);
    else layers_.set_color(layer, std::get<std::shared_ptr<color::Surface>>(addition.pixels));
    layers_.set_opacity(layer, addition.opacity);
    layers_.move_layer(layer, addition.index);
    layers_.select_layer(selected);
    return layer;
}

Result Document::accept(const Proposal& proposal) {
    if (const auto status = check(proposal.target_); status != Verdict::Ready) return {status};
    if (proposal.width_ != layers_.width() || proposal.height_ != layers_.height() ||
        !proposal.ink().tile_count() || layers_.last_layer_id() == std::numeric_limits<LayerId>::max())
        return {Verdict::Invalid};

    constexpr auto base = sizeof(Edit) + list_links + sizeof(Canvas) + 2 * sizeof(void*);
    const auto tiles = proposal.ink().tile_count();
    if (!limits_.max_edits || base > limits_.max_bytes ||
        tiles > (limits_.max_bytes - base) / tile_cost) return over_budget();
    return add_layer({proposal.target_.layer, layers_.layer_count(), proposal.damage_, proposal.ink_},
                     base + tiles * tile_cost);
}

Result Document::add_layer(AddedLayer addition, std::size_t bytes) {
    const auto damage = addition.damage;
    auto& edit = edits_.emplace_back(LayerId{}, bytes, std::move(addition));
    try {
        edit.layer = insert_layer(std::get<AddedLayer>(edit.action));
    } catch (...) {
        edits_.pop_back();
        throw;
    }
    publish_edit();
    return {Verdict::Ready, damage, true};
}

Result Document::undo(Target expected) {
    if (const auto status = check_idle(expected); status != Verdict::Ready) return {status};
    if (edits_.empty()) return {Verdict::Invalid};
    auto& edit = edits_.back();
    const auto info = editable_layer(edit.layer);
    if (!info) return {Verdict::Invalid};

    Bounds damage;
    if (auto* addition = std::get_if<AddedLayer>(&edit.action)) {
        // Later strokes have already been undone and released their canvas references.
        addition->opacity = info->opacity;
        layers_.delete_layer(edit.layer);
        layers_.select_layer(expected.layer == edit.layer ? addition->source : expected.layer);
        damage = addition->damage;
    } else if (std::holds_alternative<ColorEdit>(edit.action)) {
        damage = exchange_color(edit, false);
    } else if (std::holds_alternative<MaskEdit>(edit.action)) {
        damage = exchange_selection(edit);
    } else {
        damage = std::get<StrokeEdit>(edit.action).restore();
    }
    saved_tiles_ -= edit.saved_tiles;
    undone_.splice(undone_.end(), edits_, std::prev(edits_.end()));
    ++revision_;
    return {Verdict::Ready, damage, true};
}

Result Document::redo(Target expected) {
    if (const auto status = check_idle(expected); status != Verdict::Ready) return {status};
    if (undone_.empty()) return {Verdict::Invalid};
    auto& edit = undone_.back();
    Bounds damage;
    if (auto* addition = std::get_if<AddedLayer>(&edit.action)) {
        if (layers_.last_layer_id() == std::numeric_limits<LayerId>::max()) return {Verdict::Invalid};
        const auto old = edit.layer;
        const auto fresh = insert_layer(*addition);
        // Only pending history follows the new ID. External targets stay stale.
        for (auto& pending : undone_) {
            if (pending.layer == old) pending.layer = fresh;
            if (auto* next = std::get_if<AddedLayer>(&pending.action); next && next->source == old)
                next->source = fresh;
        }
        damage = addition->damage;
    } else if (std::holds_alternative<ColorEdit>(edit.action)) {
        if (!editable_layer(edit.layer)) return {Verdict::Invalid};
        damage = exchange_color(edit, true);
    } else if (std::holds_alternative<MaskEdit>(edit.action)) {
        if (!editable_layer(edit.layer)) return {Verdict::Invalid};
        damage = exchange_selection(edit);
    } else {
        if (!editable_layer(edit.layer)) return {Verdict::Invalid};
        layers_.select_layer(edit.layer);
        auto& canvas = layers_.selected_canvas();
        layers_.select_layer(expected.layer);
        damage = std::get<StrokeEdit>(edit.action).replay(canvas);
    }
    saved_tiles_ += edit.saved_tiles;
    edits_.splice(edits_.end(), undone_, std::prev(undone_.end()));
    ++revision_;
    return {Verdict::Ready, damage, true};
}

Verdict Document::create_layer(Target expected) {
    if (const auto status = check_idle(expected); status != Verdict::Ready) return status;
    if (layers_.last_layer_id() == std::numeric_limits<LayerId>::max()) return Verdict::Invalid;
    layers_.create_layer();
    commit_change();
    return Verdict::Ready;
}

Verdict Document::select_layer(Target expected, LayerId layer) {
    if (const auto status = check_idle(expected); status != Verdict::Ready) return status;
    if (!find_layer(layer)) return Verdict::Invalid;
    if (layer != expected.layer) {
        layers_.select_layer(layer);
        ++revision_;
    }
    return Verdict::Ready;
}

Verdict Document::set_locked(Target expected, bool value) {
    if (const auto status = check_idle(expected); status != Verdict::Ready) return status;
    if (locked(expected.layer) == value) return Verdict::Ready;
    if (value) locked_.insert(expected.layer);
    else locked_.erase(expected.layer);
    commit_change();
    return Verdict::Ready;
}

Verdict Document::set_visible(Target expected, bool visible) {
    if (const auto status = check_idle(expected); status != Verdict::Ready) return status;
    const auto info = find_layer(expected.layer);
    if (!info) return Verdict::Invalid;
    if (info->visible != visible) {
        layers_.set_visible(expected.layer, visible);
        commit_change();
    }
    return Verdict::Ready;
}

Verdict Document::set_opacity(Target expected, int opacity) {
    if (const auto status = check_idle(expected); status != Verdict::Ready) return status;
    const auto info = find_layer(expected.layer);
    if (!info || opacity < 0 || opacity > 65535) return Verdict::Invalid;
    if (info->opacity != opacity) {
        layers_.set_opacity(expected.layer, opacity);
        commit_change();
    }
    return Verdict::Ready;
}

Verdict Document::set_name(Target expected, std::string_view name) {
    if (const auto status = check_idle(expected); status != Verdict::Ready) return status;
    if (!find_layer(expected.layer) || name.size() > 4096 || !LayerModel::valid_name(name))
        return Verdict::Invalid;
    auto& stored = layers_.layers_[layers_.ink_index(expected.layer)].name;
    if (stored != name) {
        std::string replacement(name);
        stored.swap(replacement);
        commit_change();
    }
    return Verdict::Ready;
}

} // namespace slopigment::studio::core
