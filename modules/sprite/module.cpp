// SPDX-License-Identifier: Apache-2.0
#include "modules/sprite/module.hpp"
#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace slopigment::studio::sprite {
namespace {
constexpr std::array monochrome{Rgba{}, Rgba{0, 0, 0, 255}};

void check_dimensions(int width, int height) {
    if (width < 1 || width > Document::max_side || height < 1 || height > Document::max_side)
        throw std::invalid_argument("invalid sprite dimensions");
}

void check_phase(Event phase) {
    if (phase != Event::Begin && phase != Event::Move && phase != Event::End && phase != Event::Cancel)
        throw std::invalid_argument("invalid input phase");
}

std::uint32_t duration(std::int64_t value) {
    if (value < 1 || value > Document::max_duration_ms)
        throw std::invalid_argument("invalid frame duration");
    return static_cast<std::uint32_t>(value);
}

template<class Entries>
std::size_t position(const Entries& entries, std::uint64_t id) {
    using T = typename Entries::value_type;
    const auto it = std::ranges::find(entries, id, &T::id);
    if (it == entries.end()) throw std::invalid_argument("unknown layer or frame");
    return static_cast<std::size_t>(it - entries.begin());
}

template<class T>
bool move_to(std::vector<T>& entries, std::uint64_t id, std::size_t to) {
    if (to >= entries.size()) throw std::invalid_argument("invalid position");
    const auto from = position(entries, id);
    if (from == to) return false;
    const T entry = entries[from];
    entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(from));
    entries.insert(entries.begin() + static_cast<std::ptrdiff_t>(to), entry);
    return true;
}

std::size_t offset(int x, int y) {
    constexpr int side = Document::tile_side;
    return static_cast<std::size_t>((y % side) * side + x % side);
}

// Straight RGBA source-over, rounding channels and coverage once per layer.
Rgba over(Rgba src, Rgba dst) {
    const unsigned front = 255u * src.a;
    const unsigned back = (255u - src.a) * dst.a;
    const unsigned sum = front + back;
    if (!sum) return {};
    const auto channel = [=](unsigned s, unsigned d) {
        return static_cast<std::uint8_t>((front * s + back * d + sum / 2) / sum);
    };
    return {channel(src.r, dst.r), channel(src.g, dst.g), channel(src.b, dst.b),
            static_cast<std::uint8_t>((sum + 127) / 255)};
}

// Sample at destination pixel centres. An exact boundary belongs to the
// pixel on its right/bottom. The inverse gives the first output pixel in
// each source run, so an empty source tile costs no output scan.
std::vector<int> sample_positions(int source, int target) {
    std::vector<int> result;
    result.reserve(static_cast<std::size_t>(target));
    for (int x = 0; x < target; ++x)
        result.push_back(static_cast<int>(((2LL * x + 1) * source) / (2LL * target)));
    return result;
}

std::size_t tile_end(std::span<const int> samples, std::size_t first) {
    const auto tile = samples[first] / Document::tile_side;
    auto end = first + 1;
    while (end < samples.size() && samples[end] / Document::tile_side == tile) ++end;
    return end;
}

std::vector<int> projected_edges(int source, int target) {
    std::vector<int> result;
    result.reserve(static_cast<std::size_t>(source) + 1);
    for (int x = 0; x <= source; ++x)
        result.push_back(static_cast<int>((2LL * x * target + source - 1) / (2LL * source)));
    return result;
}
} // namespace

Document::Document(int width, int height) : Document(width, height, monochrome, 0) {}

Document::Document(int width, int height, std::span<const Rgba> colors, int transparent,
                   std::int64_t duration_ms)
    : width_(width), height_(height), transparent_(static_cast<Index>(transparent)) {
    check_dimensions(width, height);
    if (colors.empty() || colors.size() > max_colors || transparent < 0 ||
        static_cast<std::size_t>(transparent) >= colors.size())
        throw std::invalid_argument("invalid palette or transparent index");
    const auto ms = duration(duration_ms);
    layout_.colors.assign(colors.begin(), colors.end());
    layout_.layers.push_back({1});
    layout_.insert_frame(0, {2, ms});
}

void Document::require_idle() const {
    if (drawing()) throw std::logic_error("pen active");
    if (dragging()) throw std::logic_error("timeline active");
}

Index Document::check_index(int index) const {
    if (index < 0 || static_cast<std::size_t>(index) >= palette().size())
        throw std::invalid_argument("invalid palette index");
    return static_cast<Index>(index);
}

Document::Change Document::edit_layout() const {
    require_idle();
    Change edit;
    edit.layout.emplace(layout_);
    return edit;
}

// All allocations precede the swap. The same keys toggle a change in either
// direction, including tiles that exist only on one side of the edit.
void Document::toggle(Change& change) noexcept {
    if (change.layout) std::swap(layout_, *change.layout);
    if (change.width) {
        std::swap(width_, change.width);
        std::swap(height_, change.height);
        tiles_.swap(change.tiles);
    }
    // Both cursors stay just beyond the processed prefix. The staged map
    // contains only keys in this change, so contiguous runs need no searches.
    auto live = tiles_.begin();
    auto staged = change.tiles.begin();
    for (const auto& key : change.keys) {
        if (live != tiles_.end() && live->first < key) live = tiles_.lower_bound(key);
        Tiles::node_type old;
        if (live != tiles_.end() && live->first == key) old = tiles_.extract(live++);
        if (staged != change.tiles.end() && staged->first == key)
            tiles_.insert(live, change.tiles.extract(staged++));
        if (old) change.tiles.insert(staged, std::move(old));
    }
    ++revision_;
}

void Document::commit(Change&& change) {
    if (revision_ == std::numeric_limits<std::uint64_t>::max())
        throw std::length_error("revision limit");
    if (change.cost() > max_tiles) throw std::length_error("history tile limit");
    if (!std::ranges::is_sorted(change.keys)) std::ranges::sort(change.keys);
    undo_.push_back(std::move(change));
    toggle(undo_.back());
    redo_.clear();
    std::size_t count = 0;
    for (const auto& edit : undo_) count += edit.cost();
    while (undo_.size() > max_history || count > max_tiles) {
        count -= undo_.front().cost();
        undo_.pop_front();
    }
}

bool Document::step(std::list<Change>& from, std::list<Change>& to) {
    require_idle();
    if (from.empty()) return false;
    if (revision_ == std::numeric_limits<std::uint64_t>::max())
        throw std::length_error("revision limit");
    toggle(from.back());
    to.splice(to.end(), from, std::prev(from.end()));
    return true;
}

bool Document::undo() { return step(undo_, redo_); }
bool Document::redo() { return step(redo_, undo_); }

Index Document::add_color(Rgba color) {
    auto edit = edit_layout();
    const auto index = palette().size();
    if (index == max_colors) throw std::length_error("palette full");
    edit.layout->colors.push_back(color);
    commit(std::move(edit));
    return static_cast<Index>(index);
}

void Document::set_color(int index, Rgba color) {
    auto edit = edit_layout();
    auto& entry = edit.layout->colors[check_index(index)];
    if (entry == color) return;
    entry = color;
    commit(std::move(edit));
}

LayerId Document::add_layer() {
    auto edit = edit_layout();
    if (layers().size() == max_layers || next_id_ == UINT64_MAX)
        throw std::length_error("layer limit");
    edit.layout->layers.push_back({next_id_});
    commit(std::move(edit));
    return next_id_++;
}

void Document::set_visible(LayerId layer, bool visible) {
    auto edit = edit_layout();
    auto& entry = edit.layout->layers[position(layout_.layers, layer)];
    if (entry.visible == visible) return;
    entry.visible = visible;
    commit(std::move(edit));
}

void Document::set_locked(LayerId layer, bool locked) {
    auto edit = edit_layout();
    auto& entry = edit.layout->layers[position(layout_.layers, layer)];
    if (entry.locked == locked) return;
    entry.locked = locked;
    commit(std::move(edit));
}

void Document::move_layer(LayerId layer, std::size_t to) {
    auto edit = edit_layout();
    if (move_to(edit.layout->layers, layer, to)) commit(std::move(edit));
}

void Document::remove_layer(LayerId layer) {
    auto edit = edit_layout();
    const auto i = position(layout_.layers, layer);
    if (layers().size() == 1) throw std::invalid_argument("last layer");
    if (layers()[i].locked) throw std::logic_error("locked layer");
    edit.layout->layers.erase(edit.layout->layers.begin() + static_cast<std::ptrdiff_t>(i));
    for (const auto& [key, tile] : tiles_) {
        if (key.layer != layer) continue;
        if (layout_.locked.contains(key.frame)) throw std::logic_error("locked frame");
        edit.keys.push_back(key);
    }
    std::erase_if(edit.layout->links, [&](const auto& link) {
        if (link.first.layer != layer) return false;
        if (layout_.locked.contains(link.first.frame)) throw std::logic_error("locked frame");
        return true;
    });
    commit(std::move(edit));
}

void Document::Layout::insert_frame(std::size_t at, Frame frame) {
    if (frames.size() == max_frames || !frame.id || frame.id == UINT64_MAX)
        throw std::length_error("frame limit");
    frames.insert(frames.begin() + static_cast<std::ptrdiff_t>(at), frame);
    frame_ids.push_back(frame.id);
}

void Document::Layout::check_frame(FrameId frame) const {
    // IDs are issued monotonically, even after undo. Reordering never changes
    // this sorted list, so a pixel lookup need not walk the whole timeline.
    if (!std::ranges::binary_search(frame_ids, frame))
        throw std::invalid_argument("unknown frame");
}

std::span<const Frame> Document::frames() const noexcept {
    return drag_ ? drag_->change.layout->frames : layout_.frames;
}

bool Document::frame_locked(FrameId frame) const {
    layout_.check_frame(frame);
    return layout_.locked.contains(frame);
}

void Document::set_frame_locked(FrameId frame, bool locked) {
    require_idle();
    if (frame_locked(frame) == locked) return;
    auto edit = edit_layout();
    if (locked) edit.layout->locked.insert(frame);
    else edit.layout->locked.erase(frame);
    commit(std::move(edit));
}

FrameId Document::add_frame(std::int64_t duration_ms) {
    auto edit = edit_layout();
    edit.layout->insert_frame(frames().size(), {next_id_, duration(duration_ms)});
    commit(std::move(edit));
    return next_id_++;
}

FrameId Document::duplicate_frame(FrameId source) {
    auto edit = edit_layout();
    const auto i = position(layout_.frames, source);
    layout_.check_shift(i + 1);
    edit.layout->insert_frame(i + 1, {next_id_, frames()[i].duration_ms});
    auto count = tiles_.size();
    for (const auto& layer : layers())
        copy_cell(edit, {next_id_, layer.id}, layout_.source({source, layer.id}), count);
    commit(std::move(edit));
    return next_id_++;
}

void Document::set_duration(FrameId frame, std::int64_t duration_ms) {
    edit_frame({frame, position(layout_.frames, frame), duration_ms});
}

void Document::move_frame(FrameId frame, std::size_t to) {
    edit_frame({frame, to, layout_.frames[position(layout_.frames, frame)].duration_ms});
}

void Document::Layout::check_shift(std::size_t first) const {
    if (locked.empty()) return;
    for (auto i = first; i < frames.size(); ++i)
        if (locked.contains(frames[i].id)) throw std::logic_error("would shift a locked frame");
}

void Document::Layout::update(FrameEdit edit) {
    const auto from = position(frames, edit.frame);
    const auto ms = duration(edit.duration_ms);
    if (edit.position >= frames.size()) throw std::invalid_argument("invalid position");
    if (ms != frames[from].duration_ms) check_shift(from + 1);
    for (auto i = std::min(from, edit.position); i <= std::max(from, edit.position); ++i)
        if (locked.contains(frames[i].id)) throw std::logic_error("locked frame");
    move_to(frames, edit.frame, edit.position);
    frames[edit.position].duration_ms = ms;
}

void Document::edit_frame(FrameEdit value) {
    auto edit = edit_layout();
    edit.layout->update(value);
    if (edit.layout->frames != layout_.frames) commit(std::move(edit));
}

bool Document::timeline(TimelineEvent event) {
    check_phase(event.event);
    if (event.event == Event::Begin) {
        if (dragging() || drawing()) return false;
        auto edit = edit_layout();
        edit.layout->update(event.edit);
        drag_.emplace(Drag{event.pointer, event.edit.frame, std::move(edit)});
        return true;
    }
    if (!drag_ || drag_->pointer != event.pointer) return false;
    switch (event.event) {
    case Event::Move:
        if (event.edit.frame != drag_->frame) return false;
        drag_->change.layout->update(event.edit);
        return true;
    case Event::End: {
        auto edit = std::move(drag_->change);
        drag_.reset();
        if (edit.layout->frames != layout_.frames) commit(std::move(edit));
        return true;
    }
    case Event::Cancel:
        drag_.reset();
        return true;
    default: throw std::invalid_argument("invalid timeline event");
    }
}

void Document::remove_frame(FrameId frame) {
    auto edit = edit_layout();
    const auto i = position(layout_.frames, frame);
    if (frames().size() == 1) throw std::invalid_argument("last frame");
    layout_.check_shift(i);
    std::erase_if(edit.layout->links, [&](const auto& link) {
        if (link.second == frame) throw std::logic_error("referenced frame");
        if (link.first.frame != frame) return false;
        if (layers()[position(layout_.layers, link.first.layer)].locked)
            throw std::logic_error("locked layer");
        return true;
    });
    edit.layout->frames.erase(edit.layout->frames.begin() + static_cast<std::ptrdiff_t>(i));
    std::erase(edit.layout->frame_ids, frame);
    for (auto it = tiles_.lower_bound({frame, 0, 0, 0});
         it != tiles_.end() && it->first.frame == frame; ++it) {
        if (layers()[position(layout_.layers, it->first.layer)].locked)
            throw std::logic_error("locked pixels");
        edit.keys.push_back(it->first);
    }
    commit(std::move(edit));
}

std::uint64_t Document::total_duration_ms() const noexcept {
    std::uint64_t sum = 0;
    for (const Frame& frame : frames()) sum += frame.duration_ms;
    return sum;
}

FrameId Document::frame_at_time(std::uint64_t elapsed_ms, Playback mode) const noexcept {
    const auto total = total_duration_ms();
    if (mode == Playback::Once && elapsed_ms >= total) return frames().back().id;
    auto t = elapsed_ms % total;
    for (const Frame& frame : frames()) {
        if (t < frame.duration_ms) return frame.id;
        t -= frame.duration_ms;
    }
    return frames().front().id;
}

std::size_t Document::tile_count() const noexcept {
    return pen_ ? pen_->tile_count : tiles_.size();
}

bool Document::inside(int x, int y) const noexcept {
    return x >= 0 && x < width_ && y >= 0 && y < height_;
}

FrameId Document::Layout::source(Cell cell) const {
    const auto link = links.find(cell);
    return link == links.end() ? cell.frame : link->second;
}

bool Document::Layout::referenced(Cell cell) const {
    return std::ranges::any_of(links, [cell](const auto& link) {
        return link.first.layer == cell.layer && link.second == cell.frame;
    });
}

FrameId Document::cell_source(Cell cell) const {
    layout_.check_frame(cell.frame);
    position(layout_.layers, cell.layer);
    return layout_.source(cell);
}

std::vector<Hold> Document::holds() const {
    std::vector<Hold> result;
    result.reserve(layout_.links.size());
    for (const auto& [destination, source] : layout_.links)
        result.push_back({destination, source});
    return result;
}

void Document::check_writable(Cell cell) const {
    if (frame_locked(cell.frame)) throw std::logic_error("locked frame");
    if (layers()[position(layout_.layers, cell.layer)].locked)
        throw std::logic_error("locked layer");
    if (layout_.referenced(cell)) throw std::logic_error("detach held cells first");
}

void Document::copy_cell(Change& change, Cell destination, FrameId source,
                         std::size_t& count) const {
    for (auto it = tiles_.lower_bound({source, destination.layer, 0, 0});
         it != tiles_.end() && it->first.frame == source &&
         it->first.layer == destination.layer; ++it) {
        Key key = it->first;
        key.frame = destination.frame;
        const auto size = change.tiles.size();
        change.tiles.try_emplace(change.tiles.end(), key, it->second);
        if (size == change.tiles.size()) continue; // already staged by the pen
        if (count == max_tiles) throw std::length_error("tile limit");
        change.keys.push_back(key);
        ++count;
    }
}

void Document::link_cell(Cell destination, FrameId source) {
    require_idle();
    check_writable(destination);
    layout_.check_frame(source);
    const auto current = layout_.source(destination);
    if (source == current) return;
    auto edit = edit_layout();
    if (source == destination.frame) {
        auto count = tiles_.size();
        copy_cell(edit, destination, current, count);
        edit.layout->links.erase(destination);
    } else {
        if (layout_.links.contains({source, destination.layer}))
            throw std::invalid_argument("hold must reference an independent cell");
        const auto it = tiles_.lower_bound({destination.frame, destination.layer, 0, 0});
        if (it != tiles_.end() && it->first.frame == destination.frame &&
            it->first.layer == destination.layer)
            throw std::logic_error("cannot replace painted cell");
        edit.layout->links[destination] = source;
        if (edit.layout->links.size() > max_links) throw std::length_error("hold limit");
    }
    commit(std::move(edit));
}

const Document::Tile* Document::tile_at(Cell cell, int x, int y) const {
    Key key{cell.frame, cell.layer, y / tile_side, x / tile_side};
    if (pen_) {
        const auto it = pen_->change.tiles.find(key);
        if (it != pen_->change.tiles.end()) return it->second.get();
    }
    key.frame = layout_.source(cell);
    const auto it = tiles_.find(key);
    return it == tiles_.end() ? nullptr : it->second.get();
}

Index Document::read(Cell cell, int x, int y) const {
    const auto* tile = tile_at(cell, x, y);
    return tile ? tile->pixels[offset(x, y)] : transparent_;
}

Index Document::pixel(Cell cell, int x, int y) const {
    layout_.check_frame(cell.frame);
    position(layout_.layers, cell.layer);
    if (!inside(x, y)) throw std::invalid_argument("pixel outside sprite");
    return read(cell, x, y);
}

std::size_t Document::region_size(Bounds area) const {
    if (area.empty() || area.left < 0 || area.top < 0 ||
        area.right > width_ || area.bottom > height_)
        throw std::invalid_argument("invalid sprite region");
    return static_cast<std::size_t>(area.right - area.left) *
           static_cast<std::size_t>(area.bottom - area.top);
}

IndexedRegion Document::indices(Cell cell, Bounds area) const {
    (void)cell_source(cell);
    const auto n = region_size(area);
    if (n > max_preview_pixels) throw std::length_error("region limit");
    IndexedRegion result{area, {}};
    result.indices.resize(n, transparent_);
    auto* out = result.indices.data();
    for (int y = area.top; y < area.bottom; ++y) {
        for (int x = area.left; x < area.right;) {
            const auto length = std::min(tile_side - x % tile_side, area.right - x);
            if (const auto* tile = tile_at(cell, x, y))
                std::copy_n(tile->pixels.data() + offset(x, y), length, out);
            out += length;
            x += length;
        }
    }
    return result;
}

Bounds Document::put_indices(Cell cell, Bounds area, std::span<const Index> indices) {
    require_idle();
    check_writable(cell);
    if (region_size(area) != indices.size()) throw std::invalid_argument("wrong index count");
    if (indices.size() > max_edits) throw std::length_error("index count limit");
    for (auto index : indices) (void)check_index(index);
    Pen batch;
    batch.cell = cell;
    batch.tile_count = tiles_.size();
    std::size_t i = 0;
    for (int y = area.top; y < area.bottom; ++y) {
        for (int x = area.left; x < area.right; ++x) {
            batch.index = indices[i++];
            dot(batch, x, y, batch.damage);
        }
    }
    if (!batch.damage.empty()) commit_pixels(batch);
    return batch.damage;
}

Rgba Document::composite(FrameId frame, int x, int y) const {
    layout_.check_frame(frame);
    if (!inside(x, y)) throw std::invalid_argument("pixel outside sprite");
    Rgba result{};
    for (const auto& layer : layers()) {
        if (!layer.visible) continue;
        const auto index = read({frame, layer.id}, x, y);
        if (index != transparent_) result = over(palette()[index], result);
    }
    return result;
}

namespace {
// Neighbour coverage is taken after compositing the layers of each frame.
Rgba render(Rgba current, OnionSkin skin, auto previous, auto next) {
    if (current.a == 255) return current;
    Rgba ghosts{};
    const auto add = [&](std::uint8_t alpha, Rgba tint) {
        tint.a = static_cast<std::uint8_t>((alpha * tint.a + 127) / 255);
        ghosts = over(tint, ghosts);
    };
    if (skin.previous.a) add(previous().a, skin.previous);
    if (skin.next.a) add(next().a, skin.next);
    return ghosts.a ? over(current, ghosts) : current;
}
} // namespace

Rgba Document::onion_skin(FrameId frame, int x, int y, OnionSkin skin) const {
    const auto i = position(frames(), frame);
    return render(composite(frame, x, y), skin,
        [&] { return i ? composite(frames()[i - 1].id, x, y) : Rgba{}; },
        [&] { return i + 1 < frames().size() ? composite(frames()[i + 1].id, x, y) : Rgba{}; });
}

std::vector<Rgba> Document::preview(FrameId frame, int width, int height,
                                    std::optional<OnionSkin> skin) const {
    const auto i = position(frames(), frame);
    check_dimensions(width, height);
    const auto count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (count > max_preview_pixels) throw std::length_error("preview limit");
    std::vector<Rgba> pixels(count);
    if (!tile_count()) return pixels;
    const auto xs = sample_positions(width_, width);
    const auto ys = sample_positions(height_, height);
    const FrameId previous = skin && skin->previous.a && i ? frames()[i - 1].id : 0;
    const FrameId next = skin && skin->next.a && i + 1 < frames().size() ? frames()[i + 1].id : 0;

    // Resolve holds and staged ink once per sampled tile. No full-size
    // intermediate images, even for two neighbours at the largest preview.
    using Stack = std::array<const Tile*, max_layers>;
    Stack back, front, active;
    const auto gather = [&](Stack& stack, FrameId id, int x, int y) {
        std::size_t n = 0;
        if (id) for (const auto layer : layers()) {
            if (!layer.visible) continue;
            const auto* t = tile_at({id, layer.id}, x, y);
            if (t && t->used) stack[n++] = t;
        }
        return std::span(stack).first(n);
    };
    for (std::size_t y = 0, bottom; y < ys.size(); y = bottom) {
        bottom = tile_end(ys, y);
        for (std::size_t x = 0, right; x < xs.size(); x = right) {
            right = tile_end(xs, x);
            const auto a = gather(back, previous, xs[x], ys[y]);
            const auto b = gather(active, frame, xs[x], ys[y]);
            const auto c = gather(front, next, xs[x], ys[y]);
            if (a.empty() && b.empty() && c.empty()) continue;
            for (auto dy = y; dy < bottom; ++dy) for (auto dx = x; dx < right; ++dx) {
                const auto at = offset(xs[dx], ys[dy]);
                const auto sample = [&](auto stack) {
                    Rgba color{};
                    for (const auto* tile : stack) {
                        const auto index = tile->pixels[at];
                        if (index != transparent_) color = over(palette()[index], color);
                    }
                    return color;
                };
                const auto color = sample(b);
                pixels[dy * xs.size() + dx] = skin && (!a.empty() || !c.empty()) ?
                    render(color, *skin, [&] { return sample(a); }, [&] { return sample(c); }) : color;
            }
        }
    }
    return pixels;
}

void Document::resize(int width, int height) {
    require_idle();
    check_dimensions(width, height);
    if (width == width_ && height == height_) return;
    if (!layout_.locked.empty() || std::ranges::any_of(layers(), &Layer::locked))
        throw std::logic_error("unlock frames and layers before resizing");
    Change edit;
    edit.width = width;
    edit.height = height;
    const auto xs = projected_edges(width_, width);
    const auto ys = projected_edges(height_, height);
    constexpr auto side = tile_side;
    auto last = edit.tiles.end();
    for (const auto& [key, tile] : tiles_) {
        const int x0 = key.column * side, y0 = key.row * side;
        for (int y = y0; y < std::min(y0 + side, height_); ++y) {
            const auto sy = static_cast<std::size_t>(y);
            if (ys[sy] == ys[sy + 1]) continue;
            for (int x = x0; x < std::min(x0 + side, width_); ++x) {
                const auto value = tile->pixels[offset(x, y)];
                if (value == transparent_) continue;
                const auto sx = static_cast<std::size_t>(x);
                if (xs[sx] == xs[sx + 1]) continue;
                const auto columns = (xs[sx + 1] - 1) / side - xs[sx] / side + 1;
                const auto rows = (ys[sy + 1] - 1) / side - ys[sy] / side + 1;
                if (static_cast<std::size_t>(columns * rows) > max_tiles)
                    throw std::length_error("tile limit");
                for (int dy = ys[sy]; dy < ys[sy + 1]; ++dy) {
                    for (int dx = xs[sx]; dx < xs[sx + 1];) {
                        const Key dest{key.frame, key.layer, dy / side, dx / side};
                        if (last == edit.tiles.end() || last->first != dest) {
                            auto [it, added] = edit.tiles.try_emplace(dest);
                            if (edit.tiles.size() > max_tiles) throw std::length_error("tile limit");
                            if (added) {
                                it->second = std::make_shared<Tile>();
                                it->second->pixels.fill(transparent_);
                            }
                            last = it;
                        }
                        const int n = std::min(side - dx % side, xs[sx + 1] - dx);
                        std::fill_n(last->second->pixels.data() + offset(dx, dy), n, value);
                        last->second->used += n;
                        dx += n;
                    }
                }
            }
        }
    }
    edit.resize_cost = std::max(tiles_.size(), edit.tiles.size());
    commit(std::move(edit));
}

void Document::dot(Pen& pen, int x, int y, Bounds& damage) {
    const Key key{pen.cell.frame, pen.cell.layer, y / tile_side, x / tile_side};
    const auto at = offset(x, y);
    auto& edits = pen.change.tiles;
    auto it = edits.find(key);
    if (it == edits.end()) {
        Key source = key;
        source.frame = layout_.source(pen.cell);
        const auto base = tiles_.find(source);
        const bool fresh = base == tiles_.end();
        if ((fresh ? transparent_ : base->second->pixels[at]) == pen.index) return;
        if (source.frame != key.frame) {
            // The pen preview only needs touched tiles. Cancellation never
            // copies the remainder of a shared cel.
            pen.splits.insert(pen.cell);
            if (!fresh) ++pen.tile_count;
        }
        auto tile = fresh ? std::make_shared<Tile>() : std::make_shared<Tile>(*base->second);
        if (fresh) tile->pixels.fill(transparent_);
        it = edits.emplace(key, std::move(tile)).first;
        pen.change.keys.push_back(key);
    }
    auto& tile = *it->second;
    auto& slot = tile.pixels[at];
    if (slot == pen.index) return;
    if (slot == transparent_) {
        if (tile.used++ == 0) ++pen.tile_count;
    } else if (pen.index == transparent_) {
        if (--tile.used == 0) --pen.tile_count;
    }
    if (pen.tile_count > max_tiles) throw std::length_error("tile limit");
    slot = pen.index;
    damage.include({x, y, x + 1, y + 1});
}

void Document::commit_pixels(Pen& pen) {
    auto& edit = pen.change;
    for (const auto cell : pen.splits) {
        if (!edit.layout) edit.layout.emplace(layout_);
        edit.layout->links.erase(cell);
        copy_cell(edit, cell, layout_.source(cell), pen.tile_count);
    }
    std::erase_if(edit.tiles, [](const auto& entry) { return !entry.second->used; });
    commit(std::move(edit));
}

Bounds Document::edit_interval(LayerId layer, FrameId left, FrameId right,
                               std::span<const PixelEdit> edits, std::span<const Exposure> times) {
    require_idle();
    if ((edits.empty() && times.empty()) || edits.size() > max_edits || times.size() > max_frames)
        throw std::invalid_argument("invalid edit count");
    position(layout_.layers, layer);
    const auto start = position(layout_.frames, left);
    const auto stop = position(layout_.frames, right);
    if (start >= stop) throw std::invalid_argument("reversed interval");
    if (!frame_locked(left) || !frame_locked(right)) throw std::logic_error("lock both endpoints");
    const auto interior = [&](FrameId frame) {
        const auto i = position(layout_.frames, frame);
        if (i <= start || i >= stop) throw std::invalid_argument("outside interval");
        if (frame_locked(frame)) throw std::logic_error("locked frame");
        return i;
    };
    Pen batch;
    bool retimed = false;
    if (!times.empty()) {
        auto& frames = batch.change.layout.emplace(layout_).frames;
        std::set<FrameId> seen;
        for (const auto& t : times) {
            if (!seen.insert(t.frame).second) throw std::invalid_argument("repeated time");
            auto& ms = frames[interior(t.frame)].duration_ms;
            const auto value = duration(t.duration_ms);
            retimed |= ms != value;
            ms = value;
        }
        std::int64_t delta = 0;
        for (auto i = start + 1; i <= stop; ++i) {
            if (layout_.locked.contains(frames[i].id) && delta)
                throw std::logic_error("would shift a locked frame");
            delta += std::int64_t{frames[i].duration_ms} - layout_.frames[i].duration_ms;
        }
    }
    std::set<FrameId> checked;
    std::set<std::tuple<FrameId, int, int>> points;
    for (const auto& p : edits) {
        if (checked.insert(p.frame).second) {
            interior(p.frame);
            check_writable({p.frame, layer});
        }
        if (!inside(p.x, p.y) || !points.emplace(p.frame, p.x, p.y).second)
            throw std::invalid_argument("invalid interval point");
        (void)check_index(p.index);
    }
    batch.tile_count = tiles_.size();
    for (const auto& p : edits) {
        batch.cell = {p.frame, layer};
        batch.index = static_cast<Index>(p.index);
        dot(batch, p.x, p.y, batch.damage);
    }
    if (retimed || !batch.damage.empty()) commit_pixels(batch);
    return batch.damage;
}

void Document::segment(Sample from, Sample to, Bounds& damage) {
    // Order the major axis, then restrict the iteration to the canvas. Keep
    // both original endpoints for rounding so clipping never changes the slope.
    std::int64_t u0 = from.x, v0 = from.y, u1 = to.x, v1 = to.y;
    const bool steep = std::abs(v1 - v0) > std::abs(u1 - u0);
    if (steep) {
        std::swap(u0, v0);
        std::swap(u1, v1);
    }
    if (u0 > u1) {
        std::swap(u0, u1);
        std::swap(v0, v1);
    }
    if (u0 == u1) return; // repeated sample
    const auto length = static_cast<std::uint64_t>(u1 - u0);
    const auto rise = static_cast<std::uint64_t>(std::abs(v1 - v0));
    // Ties go to the smaller coordinate. Even at opposite int32 extremes
    // the product is at most (2^32 - 1)^2, with room for half the length.
    static_assert(std::numeric_limits<int>::digits <= 31);
    const auto bias = v1 < v0 ? length / 2 : (length - 1) / 2;
    const auto first = std::max<std::int64_t>(0, u0);
    const auto last = std::min<std::int64_t>(u1, (steep ? height_ : width_) - 1);
    for (auto u = first; u <= last; ++u) {
        const auto at = static_cast<std::uint64_t>(u - u0);
        const auto step = static_cast<std::int64_t>((at * rise + bias) / length);
        const auto v = v0 + (v1 < v0 ? -step : step);
        if (v < 0 || v >= (steep ? width_ : height_)) continue;
        dot(*pen_, static_cast<int>(steep ? v : u), static_cast<int>(steep ? u : v), damage);
    }
}

Bounds Document::append(Sample sample) {
    auto& previous = pen_->previous;
    if (!sample.contact || !sample.pressure) {
        previous = {};
        return {};
    }
    Bounds damage{};
    if (previous.contact) segment(previous, sample, damage);
    else if (inside(sample.x, sample.y)) dot(*pen_, sample.x, sample.y, damage);
    previous = sample;
    pen_->damage.include(damage);
    return damage;
}

Bounds Document::finish(bool cancel) {
    const Bounds damage = pen_->damage;
    if (!cancel && !damage.empty()) commit_pixels(*pen_);
    pen_.reset();
    return damage;
}

Bounds Document::ink(Cell cell, int index, InkEvent event) {
    check_phase(event.event);
    if (event.event == Event::Begin) {
        if (drawing() || dragging() || !event.sample.contact) return {};
        check_writable(cell);
        const auto color = check_index(index);
        pen_.emplace();
        pen_->cell = cell;
        pen_->index = color;
        pen_->pointer = event.pointer;
        pen_->tile_count = tiles_.size();
    } else if (!drawing() || event.pointer != pen_->pointer) {
        return {};
    }
    try {
        switch (event.event) {
        case Event::Begin:
        case Event::Move: return append(event.sample);
        case Event::End: return finish(false);
        case Event::Cancel: return finish(true);
        }
        throw std::invalid_argument("invalid pen event");
    } catch (...) {
        // The preview owns every touched tile until the history entry exists.
        pen_.reset();
        throw;
    }
}

Bounds Document::pen(Cell cell, int x, int y, int index) {
    require_idle();
    if (!inside(x, y)) throw std::invalid_argument("pixel outside sprite");
    ink(cell, index, {Event::Begin, 0, {x, y, 1, true}});
    return ink(cell, index, {Event::End, 0, {}});
}

namespace {
constexpr std::uint32_t signature = 0x50534c53; // SLSP in little endian
constexpr std::uint32_t archive_version = 1;

constexpr std::size_t archive_size(std::size_t colors, std::size_t layers, std::size_t frames,
                                  std::size_t links, std::size_t tiles) {
    // Only called with bounded counts. No native struct padding or host order.
    constexpr auto tile_bytes = Document::tile_side * Document::tile_side;
    return 64 + 4 * colors + 9 * layers + 13 * frames + 24 * links + (24 + tile_bytes) * tiles;
}

std::uint32_t checksum(std::span<const std::uint8_t> bytes) {
    std::uint32_t hash = 2166136261u;
    for (auto byte : bytes) hash = (hash ^ byte) * 16777619u;
    return hash;
}

struct Writer {
    Archive bytes;
    std::size_t pos{};
    void put(std::uint64_t value, unsigned n = 4) {
        if (n > bytes.size() - pos) throw std::length_error("sprite archive size");
        for (unsigned i = 0; i < n; ++i) {
            bytes[pos++] = static_cast<std::uint8_t>(value);
            value >>= 8;
        }
    }
    void append(std::span<const std::uint8_t> data) {
        if (data.size() > bytes.size() - pos) throw std::length_error("sprite archive size");
        std::ranges::copy(data, bytes.data() + pos);
        pos += data.size();
    }
};

void expect(bool valid) {
    if (!valid) throw std::invalid_argument("invalid or unsupported sprite archive");
}

struct Reader {
    std::span<const std::uint8_t> tail;
    std::uint64_t get(unsigned n) {
        expect(n <= tail.size());
        std::uint64_t value = 0;
        for (unsigned i = 0; i < n; ++i) value |= std::uint64_t{tail[i]} << (8 * i);
        tail = tail.subspan(n);
        return value;
    }
    std::uint32_t word() { return static_cast<std::uint32_t>(get(4)); }
    std::uint8_t byte() { return static_cast<std::uint8_t>(get(1)); }
};
} // namespace

Archive Document::save() const {
    require_idle();
    Writer out;
    out.bytes.resize(archive_size(palette().size(), layers().size(), frames().size(),
                                  layout_.links.size(), tiles_.size()));
    out.put(signature);
    out.put(archive_version);
    out.put(0); // no extension flags
    out.put(static_cast<unsigned>(width_));
    out.put(static_cast<unsigned>(height_));
    out.put(transparent_);
    out.put(palette().size());
    out.put(layers().size());
    out.put(frames().size());
    out.put(layout_.links.size());
    out.put(tiles_.size());
    out.put(revision_, 8);
    out.put(next_id_, 8);
    for (auto c : palette()) out.append(std::array{c.r, c.g, c.b, c.a});
    for (auto layer : layers()) {
        out.put(layer.id, 8);
        out.put((layer.visible ? 1u : 0u) | (layer.locked ? 2u : 0u), 1);
    }
    for (auto frame : frames()) {
        out.put(frame.id, 8);
        out.put(frame.duration_ms);
        out.put(layout_.locked.contains(frame.id), 1);
    }
    for (const auto& [cell, source] : layout_.links) {
        out.put(cell.frame, 8);
        out.put(cell.layer, 8);
        out.put(source, 8);
    }
    for (const auto& [key, tile] : tiles_) {
        out.put(key.frame, 8);
        out.put(key.layer, 8);
        out.put(static_cast<unsigned>(key.row));
        out.put(static_cast<unsigned>(key.column));
        out.append(tile->pixels);
    }
    if (out.bytes.size() - out.pos != 4) throw std::length_error("sprite archive size");
    out.put(checksum(std::span(out.bytes).first(out.pos)));
    return std::move(out.bytes);
}

std::unique_ptr<Document> Document::load(std::span<const std::uint8_t> bytes) {
    Reader in{bytes};
    expect(in.word() == signature && in.word() == archive_version && in.word() == 0);
    const auto w = in.word(), h = in.word(), transparent = in.word();
    const auto colors = in.word(), layers = in.word(), frames = in.word();
    const auto links = in.word(), tiles = in.word();
    const auto rev = in.get(8), next = in.get(8);
    expect(w && w <= max_side && h && h <= max_side && transparent < colors &&
           colors <= max_colors && layers && layers <= max_layers && frames &&
           frames <= max_frames && links <= max_links && tiles <= max_tiles);
    expect(bytes.size() == archive_size(colors, layers, frames, links, tiles));
    expect(checksum(bytes.first(bytes.size() - 4)) == Reader{bytes.last(4)}.word());
    std::array<Rgba, max_colors> palette{};
    for (std::size_t i = 0; i < colors; ++i)
        palette[i] = {in.byte(), in.byte(), in.byte(), in.byte()};
    auto d = std::make_unique<Document>(static_cast<int>(w), static_cast<int>(h),
        std::span(palette).first(colors), static_cast<int>(transparent));
    d->revision_ = rev;
    d->next_id_ = next;
    auto& layout = d->layout_;
    layout.layers.clear();
    layout.frames.clear();
    layout.frame_ids.clear();
    std::set<LayerId> layer_ids;
    for (std::size_t i = 0; i < layers; ++i) {
        const auto id = in.get(8);
        const auto flags = in.byte();
        expect(id && id < next && flags <= 3 && layer_ids.insert(id).second);
        layout.layers.push_back({id, (flags & 1) != 0, (flags & 2) != 0});
    }
    for (std::size_t i = 0; i < frames; ++i) {
        const auto id = in.get(8);
        const auto ms = in.word();
        const auto locked = in.byte();
        expect(id && id < next && !layer_ids.contains(id) && ms && locked <= 1);
        layout.insert_frame(i, {id, ms});
        if (locked) layout.locked.insert(id);
    }
    std::ranges::sort(layout.frame_ids);
    expect(std::ranges::adjacent_find(layout.frame_ids) == layout.frame_ids.end());
    for (std::size_t i = 0; i < links; ++i) {
        const Cell cell{in.get(8), in.get(8)};
        const auto source = in.get(8);
        layout.check_frame(cell.frame);
        layout.check_frame(source);
        expect(layer_ids.contains(cell.layer) && source != cell.frame &&
               (layout.links.empty() || layout.links.rbegin()->first < cell));
        layout.links.emplace(cell, source);
    }
    for (const auto& [cell, source] : layout.links)
        expect(!layout.links.contains({source, cell.layer}));
    for (std::size_t i = 0; i < tiles; ++i) {
        const Cell cell{in.get(8), in.get(8)};
        const auto row = in.word(), col = in.word();
        layout.check_frame(cell.frame);
        expect(layer_ids.contains(cell.layer) && !layout.links.contains(cell) &&
               row <= (h - 1) / tile_side && col <= (w - 1) / tile_side);
        const Key key{cell.frame, cell.layer, static_cast<int>(row), static_cast<int>(col)};
        expect(d->tiles_.empty() || d->tiles_.rbegin()->first < key);
        Tile tile{};
        for (std::size_t j = 0; j < tile.pixels.size(); ++j) {
            const auto index = in.byte();
            tile.pixels[j] = index;
            if (index == transparent) continue;
            expect(index < colors && col * tile_side + j % tile_side < w &&
                   row * tile_side + j / tile_side < h);
            ++tile.used;
        }
        expect(tile.used > 0);
        d->tiles_.emplace_hint(d->tiles_.end(), key, std::make_shared<Tile>(tile));
    }
    expect(in.tail.size() == 4);
    return d;
}

namespace {
using Bytes = std::span<const std::uint8_t>;

// Both saving APIs validate the actual destination. Never allocate a mutable
// copy of unknown input or treat an alias of it as an earlier observation.
Archive checked_replacement(const Document& d, Bytes destination, Bytes expected) {
    const auto previous = Document::load(destination)->revision();
    if (previous > d.revision() || destination.data() == expected.data())
        throw std::logic_error("need an independent prior sprite snapshot");
    if (!std::ranges::equal(destination, expected))
        throw std::logic_error("sprite destination changed");
    auto replacement = d.save();
    if (previous == d.revision() && !std::ranges::equal(replacement, destination))
        throw std::logic_error("divergent sprite at same revision");
    return replacement;
}
} // namespace

void Document::save_to(Archive& destination, std::span<const std::uint8_t> expected) const {
    require_idle();
    auto replacement = checked_replacement(*this, destination, expected);
    destination.swap(replacement);
}

namespace {
using Colors = std::span<const Rgba>;
using Edits = std::span<const PixelEdit>;
using Times = std::span<const Exposure>;

struct Args {
    std::span<const Argument> values;
    template<class T> T get(std::size_t i) const { return std::get<T>(values[i]); }
    std::uint64_t id(std::size_t i) const { return get<std::uint64_t>(i); }
    std::int64_t integer(std::size_t i) const { return get<std::int64_t>(i); }
    int number(std::size_t i) const { return static_cast<int>(integer(i)); }
    std::size_t pos(std::size_t i) const { return static_cast<std::size_t>(integer(i)); }
    FrameEdit edit(std::size_t i) const { return {id(i), pos(i + 1), integer(i + 2)}; }
    Bounds area() const {
        return {number(2), number(3), number(2) + number(4), number(3) + number(5)};
    }
    std::uint32_t pointer() const { return static_cast<std::uint32_t>(integer(0)); }
    Sample sample(std::size_t i) const {
        return {number(i), number(i + 1), static_cast<std::uint16_t>(integer(i + 2)), get<bool>(i + 3)};
    }
};

bool accepts(const Parameter& p, const Argument& arg) {
    if (p.example.index() != arg.index()) return false;
    if (const auto v = std::get_if<std::int64_t>(&arg))
        return *v >= p.minimum && (*v < 0 || static_cast<std::uint64_t>(*v) <= p.maximum);
    if (const auto v = std::get_if<std::uint64_t>(&arg))
        return *v >= static_cast<std::uint64_t>(p.minimum) && *v <= p.maximum;
    return std::visit([&](const auto& value) {
        if constexpr (requires { value.size(); })
            return value.size() >= static_cast<std::size_t>(p.minimum) && value.size() <= p.maximum;
        return true;
    }, arg);
}

Status check_order(InputOrder previous, InputOrder received, History phase) {
    if (!received.session || !received.gesture || !received.sequence) return Status::Invalid;
    if (received.session != previous.session) return Status::Stale;
    if (phase == History::Begin) {
        if (received.gesture <= previous.gesture) return Status::Stale;
        return received.sequence == 1 ? Status::Ok : Status::Blocked;
    }
    if (received.gesture != previous.gesture || received.sequence <= previous.sequence)
        return Status::Stale;
    if (received.sequence - previous.sequence != 1) return Status::Blocked;
    // Leave a sequence number for a terminal event even on a very long drag.
    if (received.sequence == UINT64_MAX && phase == History::Move) return Status::Limit;
    return Status::Ok;
}

State state(const Document& d) {
    State s{d.width(), d.height(), d.transparent_index(), d.total_duration_ms(), d.tile_count(),
        d.undo_count(), d.redo_count(), d.drawing(), d.dragging(),
        {d.palette().begin(), d.palette().end()}, {d.layers().begin(), d.layers().end()},
        {d.frames().begin(), d.frames().end()}, {}, {}, d.holds()};
    for (const auto& frame : d.frames())
        if (d.frame_locked(frame.id)) s.locked_frames.push_back(frame.id);
    return s;
}

using Owner = std::unique_ptr<Document>;
constexpr std::array example_palette{Rgba{}, monochrome[1], monochrome[1]};

struct Binding {
    Operation op;
    Value (*invoke)(Owner&, Args);
    std::vector<ExampleStep> extra_setup{};
};

std::span<const Binding> bindings() {
    using A = Access;
    using O = Output;
    using I = std::int64_t;
    using U = std::uint64_t;
    constexpr auto max_bytes = archive_size(Document::max_colors, Document::max_layers,
        Document::max_frames, Document::max_links, Document::max_tiles);
    constexpr Parameter w{"width", "px", I{4}, 1, Document::max_side};
    constexpr Parameter h{"height", "px", I{2}, 1, Document::max_side};
    constexpr Parameter ms{"duration", "ms", I{60}, 1, Document::max_duration_ms};
    constexpr Parameter frame{"frame", "id", U{2}, 1, UINT64_MAX};
    constexpr Parameter layer{"layer", "id", U{1}, 1, UINT64_MAX};
    constexpr Parameter to{"position", "zero-based", I{1}, 0, Document::max_frames - 1};
    constexpr Parameter index{"index", "palette", I{1}, 0, Document::max_colors - 1};
    constexpr Parameter x{"x", "document-px", I{1}, 0, Document::max_side - 1};
    constexpr Parameter y{"y", "document-px", I{0}, 0, Document::max_side - 1};
    constexpr Parameter px{"x", "document-px", I{1}, INT32_MIN, INT32_MAX};
    constexpr Parameter py{"y", "document-px", I{0}, INT32_MIN, INT32_MAX};
    constexpr Parameter pointer{"pointer", "id", I{1}, 0, UINT32_MAX};
    constexpr Parameter pressure{"pressure", "calibrated", I{65535}, 0, 65535};
    constexpr Parameter contact{"contact", "bool", true};
    constexpr Parameter color{"color", "rgba8", Rgba{30, 60, 90, 255}};
    constexpr Parameter prev{"previous", "rgba8", OnionSkin{}.previous};
    constexpr Parameter next{"next", "rgba8", OnionSkin{}.next};
    constexpr Parameter lock{"locked", "bool", true};
    static constexpr std::array dots{PixelEdit{4, 1, 0, 2}};
    static constexpr std::array times{Exposure{4, 40}, Exposure{5, 30}};
    static constexpr std::array<Index, 8> patch{0, 1, 1, 0, 1, 0, 0, 1};
    static const auto example = Document(5, 3, example_palette, 0, 10).save();
    static const auto prior = example;
    static const Binding table[] = {
        {{"sprite.create", "索引式原稿を作成", A::Open, O::None,
          {w, h, {"palette", "rgba8[]", Colors{monochrome}, 1, Document::max_colors},
           {"transparent", "palette", I{0}, 0, 255}, ms}},
         [](Owner& d, Args a) -> Value {
             d = std::make_unique<Document>(a.number(0), a.number(1), a.get<Colors>(2), a.number(3), a.integer(4));
             return {};
         }},
        {{"sprite.load", "独立保存した原稿を開く", A::Open, O::None,
          {{"archive", "SLSP", Bytes{example}, 1, max_bytes}}},
         [](Owner& d, Args a) -> Value { d = Document::load(a.get<Bytes>(0)); return {}; }},
        {{"sprite.save", "確定した原稿を別のバイト列に保存", A::Save, O::Bytes, {}},
         [](Owner& d, Args) -> Value { return d->save(); }},
        {{"sprite.save.checked", "保存先を検査して置換用のバイト列を作成", A::Save, O::Bytes,
          {{"current", "SLSP", Bytes{example}, 1, max_bytes},
           {"expected", "SLSP", Bytes{prior}, 1, max_bytes}}},
         [](Owner& d, Args a) -> Value {
             return checked_replacement(*d, a.get<Bytes>(0), a.get<Bytes>(1));
         }},
        {{"sprite.state", "寸法・色表・層・時間軸・共有・入力・履歴を読む", A::Read, O::State, {}},
         [](Owner& d, Args) -> Value { return state(*d); }},
        {{"sprite.palette.add", "色番号を追加", A::Edit, O::Number, {color}},
         [](Owner& d, Args a) -> Value { return U{d->add_color(a.get<Rgba>(0))}; }},
        {{"sprite.palette.set", "指定番号の色を全セルで変更", A::Edit, O::None, {index, color}},
         [](Owner& d, Args a) -> Value { d->set_color(a.number(0), a.get<Rgba>(1)); return {}; }},
        {{"sprite.layer.add", "最上層を追加", A::Edit, O::Number, {}},
         [](Owner& d, Args) -> Value { return d->add_layer(); }},
        {{"sprite.layer.visible", "層の表示を変更", A::Edit, O::None, {layer, {"visible", "bool", false}}},
         [](Owner& d, Args a) -> Value { d->set_visible(a.id(0), a.get<bool>(1)); return {}; }},
        {{"sprite.layer.lock", "層の索引を保護・解除", A::Edit, O::None, {layer, lock}},
         [](Owner& d, Args a) -> Value { d->set_locked(a.id(0), a.get<bool>(1)); return {}; }},
        {{"sprite.layer.move", "層を移動", A::Edit, O::None,
          {layer, {"position", "zero-based", I{1}, 0, Document::max_layers - 1}}},
         [](Owner& d, Args a) -> Value { d->move_layer(a.id(0), a.pos(1)); return {}; }},
        {{"sprite.layer.remove", "層を削除", A::Edit, O::None, {layer}},
         [](Owner& d, Args a) -> Value { d->remove_layer(a.id(0)); return {}; }},
        {{"sprite.frame.add", "末尾に空のコマを追加", A::Edit, O::Number, {ms}},
         [](Owner& d, Args a) -> Value { return d->add_frame(a.integer(0)); }},
        {{"sprite.frame.duplicate", "直後に独立した複製を挿入", A::Edit, O::Number, {frame}},
         [](Owner& d, Args a) -> Value { return d->duplicate_frame(a.id(0)); }},
        {{"sprite.frame.duration", "表示時間を変更", A::Edit, O::None, {frame, ms}},
         [](Owner& d, Args a) -> Value { d->set_duration(a.id(0), a.integer(1)); return {}; }},
        {{"sprite.frame.move", "コマを移動", A::Edit, O::None, {frame, to}},
         [](Owner& d, Args a) -> Value { d->move_frame(a.id(0), a.pos(1)); return {}; }},
        {{"sprite.frame.edit", "順序と時間を一括変更", A::Edit, O::None, {frame, to, ms}},
         [](Owner& d, Args a) -> Value { d->edit_frame(a.edit(0)); return {}; }},
        {{"sprite.frame.remove", "コマを削除", A::Edit, O::None, {frame}},
         [](Owner& d, Args a) -> Value { d->remove_frame(a.id(0)); return {}; }},
        {{"sprite.frame.lock", "コマの画素と位置・時間を固定・解除", A::Edit, O::None, {frame, lock}},
         [](Owner& d, Args a) -> Value { d->set_frame_locked(a.id(0), a.get<bool>(1)); return {}; }},
        {{"sprite.frame.at", "経過時間から表示コマを取得", A::Read, O::Number,
          {{"elapsed", "ms", U{0}, 0, UINT64_MAX}, {"loop", "bool", true}}},
         [](Owner& d, Args a) -> Value {
             return d->frame_at_time(a.id(0), a.get<bool>(1) ? Playback::Loop : Playback::Once);
         }},
        {{"sprite.timeline.begin", "時間軸の仮編集を開始", A::Input, O::Flag,
          {pointer, frame, to, ms}, History::Begin, InputKind::Timeline},
         [](Owner& d, Args a) -> Value { return d->timeline({Event::Begin, a.pointer(), a.edit(1)}); }},
        {{"sprite.timeline.move", "時間軸の仮編集を更新", A::Input, O::Flag,
          {pointer, frame, to, ms}, History::Move, InputKind::Timeline},
         [](Owner& d, Args a) -> Value { return d->timeline({Event::Move, a.pointer(), a.edit(1)}); }},
        {{"sprite.timeline.end", "時間軸の仮編集を確定", A::Input, O::Flag,
          {pointer}, History::End, InputKind::Timeline},
         [](Owner& d, Args a) -> Value { return d->timeline({Event::End, a.pointer()}); }},
        {{"sprite.timeline.cancel", "時間軸の仮編集を破棄", A::Input, O::Flag,
          {pointer}, History::Cancel, InputKind::Timeline},
         [](Owner& d, Args a) -> Value { return d->timeline({Event::Cancel, a.pointer()}); }},
        {{"sprite.cell.link", "同じ層でセルを共有・分離", A::Edit, O::None,
          {frame, layer, {"source", "frame-id", U{3}, 1, UINT64_MAX}}},
         [](Owner& d, Args a) -> Value { d->link_cell({a.id(0), a.id(1)}, a.id(2)); return {}; }},
        {{"sprite.cell.source", "セルの参照元のコマを取得", A::Read, O::Number, {frame, layer}},
         [](Owner& d, Args a) -> Value { return d->cell_source({a.id(0), a.id(1)}); },
         {{"sprite.cell.link", {U{2}, U{1}, U{3}}}}},
        {{"sprite.cell.indices", "矩形内の色番号を等倍で取得", A::Read, O::Region, {frame, layer, x, y, w, h}},
         [](Owner& d, Args a) -> Value { return d->indices({a.id(0), a.id(1)}, a.area()); }},
        {{"sprite.cell.put", "矩形内の色番号を一括変更", A::Edit, O::Damage,
          {frame, layer, x, y, w, h, {"indices", "index8[]", Bytes{patch}, 1, Document::max_edits}}},
         [](Owner& d, Args a) -> Value { return d->put_indices({a.id(0), a.id(1)}, a.area(), a.get<Bytes>(6)); }},
        {{"sprite.interval.edit", "固定コマ間の打点と時間配分を確定", A::Edit, O::Damage,
          {layer, {"left", "frame-id", U{3}, 1, UINT64_MAX}, {"right", "frame-id", U{6}, 1, UINT64_MAX},
           {"pixels", "PixelEdit[]", Edits{dots}, 0, Document::max_edits},
           {"times", "Exposure[]", Times{times}, 0, Document::max_frames}}},
         [](Owner& d, Args a) -> Value {
             return d->edit_interval(a.id(0), a.id(1), a.id(2), a.get<Edits>(3), a.get<Times>(4));
         }, {{"sprite.pen", {U{2}, U{1}, I{1}, I{0}, I{1}}},
             {"sprite.cell.link", {U{3}, U{1}, U{2}}},
             {"sprite.cell.link", {U{4}, U{1}, U{2}}},
             {"sprite.frame.lock", {U{3}, true}},
             {"sprite.frame.lock", {U{6}, true}}}},
        {{"sprite.pixel", "セルの色番号を取得", A::Read, O::Number, {frame, layer, x, y}},
         [](Owner& d, Args a) -> Value { return U{d->pixel({a.id(0), a.id(1)}, a.number(2), a.number(3))}; }},
        {{"sprite.pen", "指定番号で一点描く", A::Edit, O::Damage, {frame, layer, x, y, index}},
         [](Owner& d, Args a) -> Value { return d->pen({a.id(0), a.id(1)}, a.number(2), a.number(3), a.number(4)); }},
        {{"sprite.erase", "一点を透過番号に戻す", A::Edit, O::Damage, {frame, layer, x, y}},
         [](Owner& d, Args a) -> Value { return d->erase({a.id(0), a.id(1)}, a.number(2), a.number(3)); },
         {{"sprite.pen", {U{2}, U{1}, I{1}, I{0}, I{1}}}}},
        {{"sprite.ink.begin", "一画素ペンの接触", A::Input, O::Damage,
          {pointer, frame, layer, index, px, py, pressure, contact}, History::Begin, InputKind::Ink},
         [](Owner& d, Args a) -> Value {
             return d->ink({a.id(1), a.id(2)}, a.number(3), {Event::Begin, a.pointer(), a.sample(4)});
         }},
        {{"sprite.ink.move", "一画素ペンの移動", A::Input, O::Damage,
          {pointer, px, py, pressure, contact}, History::Move, InputKind::Ink},
         [](Owner& d, Args a) -> Value { return d->ink({}, 0, {Event::Move, a.pointer(), a.sample(1)}); }},
        {{"sprite.ink.end", "一筆を確定", A::Input, O::Damage,
          {pointer}, History::End, InputKind::Ink},
         [](Owner& d, Args a) -> Value { return d->ink({}, 0, {Event::End, a.pointer(), {}}); }},
        {{"sprite.ink.cancel", "一筆を取り消す", A::Input, O::Damage,
          {pointer}, History::Cancel, InputKind::Ink},
         [](Owner& d, Args a) -> Value { return d->ink({}, 0, {Event::Cancel, a.pointer(), {}}); }},
        {{"sprite.composite", "通常合成を採色", A::Read, O::Color, {frame, x, y}},
         [](Owner& d, Args a) -> Value { return d->composite(a.id(0), a.number(1), a.number(2)); }},
        {{"sprite.onion", "前後を透かして採色", A::Read, O::Color, {frame, x, y, prev, next}},
         [](Owner& d, Args a) -> Value {
             return d->onion_skin(a.id(0), a.number(1), a.number(2), {a.get<Rgba>(3), a.get<Rgba>(4)});
         }},
        {{"sprite.preview", "表示用の合成画像を取得", A::Read, O::Image,
          {frame, w, h, {"previous", "rgba8", Rgba{}}, {"next", "rgba8", Rgba{}}}},
         [](Owner& d, Args a) -> Value {
             return d->preview(a.id(0), a.number(1), a.number(2), OnionSkin{a.get<Rgba>(3), a.get<Rgba>(4)});
         }},
        {{"sprite.resize", "全セルを最近傍で拡縮", A::Edit, O::None, {w, h}},
         [](Owner& d, Args a) -> Value { d->resize(a.number(0), a.number(1)); return {}; }},
        {{"sprite.undo", "一操作戻す", A::Edit, O::Flag, {}, History::Undo},
         [](Owner& d, Args) -> Value { return d->undo(); }},
        {{"sprite.redo", "一操作やり直す", A::Edit, O::Flag, {}, History::Redo},
         [](Owner& d, Args) -> Value { return d->redo(); }, {{"sprite.undo", {}}}},
    };
    return table;
}
} // namespace

std::span<const Parameter> Parameter::fields() const noexcept {
    using I = std::int64_t;
    using U = std::uint64_t;
    static constexpr Parameter rgba[]{
        {"r", "byte", I{30}, 0, 255}, {"g", "byte", I{60}, 0, 255},
        {"b", "byte", I{90}, 0, 255}, {"a", "byte", I{255}, 0, 255}
    };
    static constexpr Parameter pixel[]{
        {"frame", "id", U{4}, 1, UINT64_MAX},
        {"x", "document-px", I{1}, 0, Document::max_side - 1},
        {"y", "document-px", I{0}, 0, Document::max_side - 1},
        {"index", "palette", I{2}, 0, Document::max_colors - 1}
    };
    static constexpr Parameter exposure[]{
        {"frame", "id", U{4}, 1, UINT64_MAX},
        {"duration_ms", "ms", I{40}, 1, Document::max_duration_ms}
    };
    if (std::holds_alternative<Rgba>(example) || std::holds_alternative<Colors>(example))
        return rgba;
    if (std::holds_alternative<Edits>(example)) return pixel;
    if (std::holds_alternative<Times>(example)) return exposure;
    return {};
}

std::span<const Parameter> input_order_fields() noexcept {
    static constexpr Parameter fields[]{
        {"session", "id", std::uint64_t{91}, 1, UINT64_MAX},
        {"gesture", "id", std::uint64_t{1}, 1, UINT64_MAX},
        {"sequence", "one-based", std::uint64_t{1}, 1, UINT64_MAX}
    };
    return fields;
}

std::span<const Operation> operations() {
    static const auto catalog = [] {
        using I = std::int64_t;
        using U = std::uint64_t;
        const std::vector<ExampleStep> base{
            {"sprite.create", {I{5}, I{3}, Colors{example_palette}, I{0}, I{10}}},
            {"sprite.frame.add", {I{20}}}, {"sprite.frame.add", {I{30}}},
            {"sprite.frame.add", {I{40}}}, {"sprite.frame.add", {I{50}}},
            {"sprite.frame.add", {I{60}}}, {"sprite.layer.add", {}},
            {"sprite.pen", {U{3}, U{8}, I{1}, I{0}, I{1}}}
        };
        std::vector<Operation> result;
        result.reserve(bindings().size());
        for (const auto& binding : bindings()) {
            auto& op = result.emplace_back(binding.op);
            if (op.access == Access::Open) continue;
            op.setup = base;
            if (op.input == InputKind::Ink && op.history != History::Begin)
                op.setup.push_back({"sprite.ink.begin",
                    {I{1}, U{2}, U{1}, I{1}, I{0}, I{0}, I{2}, true}});
            if (op.input == InputKind::Timeline && op.history != History::Begin) {
                const bool moving = op.history == History::Move;
                op.setup.push_back({"sprite.timeline.begin", moving ?
                    std::vector<Argument>{I{1}, U{2}, I{0}, I{10}} :
                    std::vector<Argument>{I{1}, U{7}, I{4}, I{60}}});
            }
            op.setup.insert(op.setup.end(), binding.extra_setup.begin(), binding.extra_setup.end());
        }
        return result;
    }();
    return catalog;
}

std::span<const Recovery> errors() noexcept {
    static constexpr Recovery table[] = {
        {Status::Unsupported, "unsupported", "操作一覧から対応する版と引数を取得してください。"},
        {Status::Invalid, "invalid", "対象・値・形式を確認し、未知の原稿は保持してください。"},
        {Status::Stale, "stale", "現版と最終受理番号を取得し、適用済みか差分を調べてください。"},
        {Status::Denied, "denied", "この操作に対する権限を確認してください。"},
        {Status::Busy, "busy", "入力者の確定または取消後に版を照合してください。"},
        {Status::Blocked, "blocked", "固定・共有先・保存先・入力順と文書の状態を再確認してください。"},
        {Status::Limit, "limit", "対象範囲や出力寸法を減らしてください。"},
        {Status::NoMemory, "no_memory", "空き容量と入力状態を確認してから再試行してください。"},
    };
    return table;
}

Host::Host(std::uint64_t id, std::unique_ptr<Document>&& document)
    : Host(id, std::move(document), 0) {}

Host::Host(std::uint64_t id, std::unique_ptr<Document>&& document, std::uint64_t input_session)
    : id_(id) {
    if (!id) throw std::invalid_argument("invalid sprite document id");
    if (document && (document->drawing() || document->dragging()))
        throw std::logic_error("cannot transfer active input");
    document_ = std::move(document);
    if (input_session) last_input_ = InputOrder{input_session, 0, 0};
}

Reply Host::invoke(Request r, Access granted, Origin origin) {
    const auto revision = document_ ? document_->revision() : 0;
    if (r.document != id_ || r.revision != revision) return {Status::Stale, revision};
    if (origin != Origin::Human && origin != Origin::Assistant && origin != Origin::Automation)
        return {Status::Denied, revision};
    try {
        const auto table = bindings();
        const auto entry = std::ranges::find_if(table, [&](const Binding& b) {
            return b.op.id == r.operation && b.op.version == r.version;
        });
        if (entry == table.end()) return {Status::Unsupported, revision};
        if (granted != entry->op.access) return {Status::Denied, revision};
        if (r.order.has_value() != (granted == Access::Input && last_input_.has_value()))
            return {Status::Unsupported, revision};
        const auto prerequisite = entry->op.prerequisite();
        if ((prerequisite == Prerequisite::EmptyHost) == static_cast<bool>(document_))
            return {Status::Blocked, revision};
        const bool active = document_ && (document_->drawing() || document_->dragging());
        if (active && (prerequisite == Prerequisite::IdleDocument ||
                       (prerequisite == Prerequisite::MatchingInput && owner_ != origin)))
            return {Status::Busy, revision};
        const auto& params = entry->op.parameters;
        if (r.arguments.size() != params.size()) return {Status::Unsupported, revision};
        for (std::size_t i = 0; i < params.size(); ++i)
            if (!accepts(params[i], r.arguments[i])) return {Status::Invalid, revision};
        const Args args{r.arguments};
        if (granted == Access::Input) {
            if (r.order) {
                const auto status = check_order(*last_input_, *r.order, entry->op.history);
                if (status != Status::Ok) return {status, revision};
            }
            if (!active && prerequisite == Prerequisite::MatchingInput)
                return {Status::Blocked, revision};
            const auto kind = document_->drawing() ? InputKind::Ink : InputKind::Timeline;
            if (active && (entry->op.input != kind || args.pointer() != pointer_))
                return {Status::Busy, revision};
        }
        auto result = entry->invoke(document_, args);
        if (auto* snapshot = std::get_if<State>(&result)) snapshot->last_input = last_input_;
        if (granted == Access::Input) {
            // A Move addressing a different frame was not consumed.
            if (r.order && entry->op.input == InputKind::Timeline && !std::get<bool>(result))
                return {Status::Blocked, revision};
            last_input_ = r.order;
            owner_ = origin;
            pointer_ = args.pointer();
        }
        return {Status::Ok, document_->revision(), std::move(result)};
    } catch (const std::invalid_argument&) {
        return {Status::Invalid, revision};
    } catch (const std::length_error&) {
        return {Status::Limit, revision};
    } catch (const std::logic_error&) {
        return {Status::Blocked, revision};
    } catch (const std::bad_alloc&) {
        return {Status::NoMemory, revision};
    }
}
} // namespace slopigment::studio::sprite
