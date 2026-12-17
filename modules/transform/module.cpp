// SPDX-License-Identifier: Apache-2.0
#include "modules/transform/module.hpp"
#include "modules/core/layer_pixels.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace slopigment::studio::transform {
namespace {

Point operator-(Point p, Point q) noexcept { return {p.x - q.x, p.y - q.y}; }
bool finite(Point p) noexcept { return std::isfinite(p.x) && std::isfinite(p.y); }
bool finite(Affine m) noexcept {
    return finite(Point{m.xx, m.xy}) && finite(Point{m.yx, m.yy}) && finite(Point{m.tx, m.ty});
}

double scale(View view) noexcept { return view.zoom * (view.dpi / 96.0); }

Affine project(Affine m, View view) noexcept {
    const double s = scale(view);
    return {m.xx * s, m.xy * s, m.yx * s, m.yy * s,
            std::fma(m.tx, s, view.origin_px.x), std::fma(m.ty, s, view.origin_px.y)};
}

// In Handle order. An inactive axis stays at the midpoint.
constexpr std::array<Point, 8> directions{{
    {-1, -1}, {1, -1}, {1, 1}, {-1, 1}, {0, -1}, {1, 0}, {0, 1}, {-1, 0}
}};

Point anchor(Bounds box, Point direction = {}) noexcept {
    const auto axis = [](double lo, double hi, double d) {
        return d < 0 ? lo : d > 0 ? hi : (lo + hi) * 0.5;
    };
    return {axis(box.left, box.right, direction.x), axis(box.top, box.bottom, direction.y)};
}

// Offset only the change in basis at the pivot. An unchanged row keeps
// its original translation even when the projected pivot was rounded.
Affine pinned(Affine start, Point pivot, Affine next) noexcept {
    next.tx = std::fma(start.xx - next.xx, pivot.x, std::fma(start.xy - next.xy, pivot.y, start.tx));
    next.ty = std::fma(start.yx - next.yx, pivot.x, std::fma(start.yy - next.yy, pivot.y, start.ty));
    return next;
}

std::optional<Affine> drag_transform(Bounds box, Affine start, View view, Handle handle,
                                     Point press, Point cursor) noexcept {
    if (!finite(cursor)) return std::nullopt;
    if (cursor == press) return start;
    const Point delta = cursor - press;
    if (handle == Handle::Move) {
        start.tx += delta.x / scale(view);
        start.ty += delta.y / scale(view);
        return start;
    }

    auto screen = project(start, view);
    if (handle == Handle::Rotate) {
        const Point pivot = anchor(box);
        const Point centre = screen.map(pivot);
        const Point a = press - centre, b = cursor - centre;
        const double u = std::hypot(a.x, a.y), v = std::hypot(b.x, b.y);
        if (!(u > 0 && v > 0 && std::isfinite(u) && std::isfinite(v))) return std::nullopt;
        const double dot = (a.x / u) * (b.x / v) + (a.y / u) * (b.y / v);
        const double cross = (a.x / u) * (b.y / v) - (a.y / u) * (b.x / v);
        const double length = std::hypot(dot, cross);
        if (!(length > 0)) return std::nullopt;
        const double c = dot / length, s = cross / length;
        return pinned(start, pivot, {c * start.xx - s * start.yx, c * start.xy - s * start.yy,
                                     s * start.xx + c * start.yx, s * start.xy + c * start.yy});
    }

    const Point dir = directions[static_cast<std::size_t>(handle)];
    const Point fixed = anchor(box, {-dir.x, -dir.y});
    const Point moving = anchor(box, dir);
    // Use the original basis even after crossing the fixed edge. Subtract
    // the initial grab offset so pressing off-centre never snaps the grip.
    const Point span = (cursor - screen.map(fixed)) - (press - screen.map(moving));
    screen.tx = screen.ty = 0;
    const auto inverse = screen.inverse();
    if (!inverse) return std::nullopt;
    const Point local = inverse->map(span);
    const Point moved = inverse->map(delta);
    const double sx = dir.x == 0 || moved.x == 0 ? 1 : local.x / (moving.x - fixed.x);
    const double sy = dir.y == 0 || moved.y == 0 ? 1 : local.y / (moving.y - fixed.y);
    return pinned(start, fixed, {start.xx * sx, start.xy * sy, start.yx * sx, start.yy * sy});
}

// Limit round-trip error before accepting a projected coordinate system.
// This guards loss of resolution from a large offset, independent of rank.
constexpr double max_error = 1.0 / 1024;

// Near a grid line, compare against its actual rounded projection. Each
// device coordinate varies monotonically along the line. If both comparisons
// agree in the normal direction, the side is known. Otherwise narrow the
// interval along the line, including exact matches in the higher cell.
double resolve_edge(Point device, double estimate, double along, Point tangent, Point normal,
                    double low, double high, auto project_edge) noexcept {
    const double edge = std::round(estimate);
    if (std::abs(estimate - edge) > max_error) return estimate;
    const auto side = [](double value, double boundary, double weight) {
        if (value == boundary || weight == 0) return 0;
        return (value > boundary) == (weight > 0) ? 1 : -1;
    };
    double t = std::clamp(along, low, high);
    // Prefer cell corners and edge midpoints when rounding the other source
    // axis could explain the same device point. If one screen coordinate
    // matches that reference, the other alone determines the normal sign.
    const double reference = std::round(t * 2) * 0.5;
    const bool near_reference = std::abs(t - reference) <= max_error;
    // Try neighbouring representable values before bisection. Bound the
    // search even for subnormal coordinates and fall back to the inverse.
    for (int i = 0; i < 80; ++i) {
        const bool at_reference = i == 0 && near_reference;
        const Point q = project_edge(edge, at_reference ? reference : t);
        const int x = side(device.x, q.x, normal.x);
        const int y = side(device.y, q.y, normal.y);
        if (x == y || tangent.x == 0 || tangent.y == 0 || (at_reference && (x == 0 || y == 0))) {
            if (x + y == 0) return edge;
            if (x + y > 0) return std::max(estimate, edge);
            return std::min(estimate, std::nextafter(edge, -std::numeric_limits<double>::infinity()));
        }
        if (at_reference) continue;
        const bool up = device.x != q.x ? (device.x > q.x) == (tangent.x > 0)
                                       : (device.y > q.y) == (tangent.y > 0);
        const double limit = up ? high : low;
        if (t == limit) break;
        const double next = std::nextafter(t, limit);
        if (up) low = next;
        else high = next;
        t = i < 3 ? next : std::midpoint(low, high);
    }
    return estimate;
}

} // namespace

Point Affine::map(Point p) const noexcept {
    return {std::fma(xx, p.x, std::fma(xy, p.y, tx)),
            std::fma(yx, p.x, std::fma(yy, p.y, ty))};
}

std::optional<Affine> Affine::inverse() const noexcept {
    if (!finite(*this)) return std::nullopt;
    const double n = std::max({std::abs(xx), std::abs(xy), std::abs(yx), std::abs(yy)});
    if (n == 0) return std::nullopt;
    // Scale first so a uniform magnification cannot overflow the determinant
    // or turn a well-conditioned reduction into an apparent zero determinant.
    const double a = xx / n, b = xy / n, c = yx / n, d = yy / n;
    const double det = a * d - b * c;
    if (std::abs(det) <= 1e-12) return std::nullopt;
    Affine result{(d / det) / n, (-b / det) / n, (-c / det) / n, (a / det) / n};
    const Point offset = result.map({-tx, -ty});
    result.tx = offset.x;
    result.ty = offset.y;
    if (!finite(result)) return std::nullopt;
    return result;
}

std::optional<Mapping> Mapping::make(Placement placement, View view) noexcept {
    if (placement.source.empty() || !finite(placement.transform) || !finite(view.origin_px) ||
        !(view.zoom >= 1.0 / 32768 && view.zoom <= 32768 && view.dpi >= 48 && view.dpi <= 768) ||
        !std::isfinite(view.uncertainty_px) || view.uncertainty_px < 0) return std::nullopt;
    const Affine forward = project(placement.transform, view);
    auto linear = forward;
    linear.tx = linear.ty = 0;
    const auto back = linear.inverse();
    if (!back) return std::nullopt;
    // The gradients of the source coordinates measure how many cells a
    // device-space error could cross, including for a sheared selection.
    const double stretch = std::max(std::hypot(back->xx, back->xy), std::hypot(back->yx, back->yy));
    if (!std::isfinite(stretch) || stretch * view.uncertainty_px >= 1) return std::nullopt;
    Mapping result(placement.source, forward, *back, 6.0 * (view.dpi / 96.0));
    for (std::size_t i = 0; i < 4; ++i) {
        const Point corner = anchor(placement.source, directions[i]);
        const Point device = result.to_device(corner);
        const Point error = result.unproject(device) - corner;
        if (!finite(error) || std::abs(error.x) > max_error || std::abs(error.y) > max_error)
            return std::nullopt;
        // Even exact corners can straddle indistinguishable interior cells.
        constexpr double limit = max_error / std::numeric_limits<double>::epsilon();
        if (std::abs(back->xx * device.x) + std::abs(back->xy * device.y) > limit ||
            std::abs(back->yx * device.x) + std::abs(back->yy * device.y) > limit)
            return std::nullopt;
    }
    return result;
}

Point Mapping::unproject(Point device) const noexcept {
    return back_.map(device - Point{forward_.tx, forward_.ty});
}

std::optional<Point> Mapping::source_at(Point device) const noexcept {
    if (!finite(device)) return std::nullopt;
    Point p = unproject(device);
    if (!finite(p)) return std::nullopt;
    p.x = resolve_edge(device, p.x, p.y, {forward_.xy, forward_.yy}, {back_.xx, back_.xy},
                       source_.top, source_.bottom, [this](double x, double y) { return to_device({x, y}); });
    p.y = resolve_edge(device, p.y, p.x, {forward_.xx, forward_.yx}, {back_.yx, back_.yy},
                       source_.left, source_.right, [this](double y, double x) { return to_device({x, y}); });
    if (p.x < source_.left || p.x >= source_.right || p.y < source_.top || p.y >= source_.bottom)
        return std::nullopt;
    return p;
}

std::optional<Pixel> Mapping::pixel_at(Point device, const Canvas* mask) const {
    const auto source = source_at(device);
    if (!source) return std::nullopt;
    const Pixel cell{static_cast<int>(std::floor(source->x)), static_cast<int>(std::floor(source->y))};
    if (mask && mask->alpha(cell.x, cell.y) == 0) return std::nullopt;
    return cell;
}

std::array<Grip, 10> Mapping::handles() const noexcept {
    std::array<Grip, 10> grips{};
    for (std::size_t i = 0; i < directions.size(); ++i)
        grips[i] = {static_cast<Handle>(i), to_device(anchor(source_, directions[i]))};
    // The negative gradient of source y points out of the original top edge.
    const Point top = grips[static_cast<std::size_t>(Handle::Top)].device;
    const double length = std::hypot(back_.yx, back_.yy);
    grips[8] = {Handle::Rotate, {top.x - 4 * radius_ * (back_.yx / length),
                                top.y - 4 * radius_ * (back_.yy / length)}};
    grips[9] = {Handle::Move, to_device(anchor(source_))};
    return grips;
}

std::optional<Handle> Mapping::grip_at(Point device) const noexcept {
    if (!finite(device)) return std::nullopt;
    double best = radius_;
    std::optional<Handle> hit;
    for (const Grip grip : handles()) {
        const Point delta = device - grip.device;
        const double distance = std::hypot(delta.x, delta.y);
        if (distance < best || (!hit && distance == best)) {
            best = distance;
            hit = grip.handle;
        }
    }
    return hit;
}

std::optional<Handle> Mapping::hit_test(Point device, const Canvas* mask) const {
    if (const auto hit = grip_at(device)) return hit;
    if (pixel_at(device, mask)) return Handle::Move;
    return std::nullopt;
}

Session::Session(Target target, Placement initial)
    : target_(target), initial_(initial), preview_(initial) {
    if (!target.document || !target.layer || !Mapping::make(initial))
        throw std::invalid_argument("invalid transform target or placement");
}

std::optional<Handle> Session::begin_drag(std::uint32_t pointer, Point device, View view,
                                          const Canvas* mask) {
    if (!open_ || drag_) return std::nullopt;
    const auto mapping = Mapping::make(*preview_, view);
    if (!mapping) return std::nullopt;
    const auto handle = mapping->hit_test(device, mask);
    if (handle) drag_ = Drag{pointer, *handle, device, view, preview_->transform};
    return handle;
}

bool Session::update_drag(std::uint32_t pointer, Point device) noexcept {
    if (!drag_ || drag_->pointer != pointer) return false;
    const auto next = drag_transform(initial_.source, drag_->start, drag_->view,
                                     drag_->handle, drag_->press, device);
    preview_.reset();
    if (!next) return false;
    const Placement candidate{initial_.source, *next};
    if (!Mapping::make(candidate, drag_->view) || !Mapping::make(candidate)) return false;
    preview_ = candidate;
    return true;
}

bool Session::end_drag(std::uint32_t pointer, Point device) noexcept {
    if (!drag_ || drag_->pointer != pointer) return false;
    if (!update_drag(pointer, device)) {
        (void)cancel();
        return false;
    }
    drag_.reset();
    return true;
}

bool Session::set_transform(Affine transform) noexcept {
    const Placement candidate{initial_.source, transform};
    if (!open_ || drag_ || !Mapping::make(candidate)) return false;
    preview_ = candidate;
    return true;
}

bool Session::cancel() noexcept {
    if (!open_) return false;
    drag_.reset();
    preview_ = initial_;
    open_ = false;
    return true;
}

CommitResult Session::commit(Target live, bool drawing, bool locked) noexcept {
    if (!open_) return {Verdict::Invalid, {}};
    const Verdict status = check_proposal(live, target_, drawing || dragging());
    if (status != Verdict::Ready) return {status, {}};
    if (locked || !preview_) return {Verdict::Invalid, {}};
    open_ = false;
    if (preview_->transform == initial_.transform) return {Verdict::Ready, {}};
    return {Verdict::Ready, Edit{target_, initial_, *preview_}};
}

namespace {

constexpr double extent = std::numeric_limits<double>::max();
constexpr double low = std::numeric_limits<int>::min(), high = std::numeric_limits<int>::max();
constexpr Field fill_fields[]{
    {"source", "bounds_i32", "source_px", low, high},
    {"gray", "int", "coverage", 0, 65535}
};
constexpr Field write_fields[]{
    {"source", "bounds_i32", "source_px", 0, 32768},
    {"samples", "u16[area]", "coverage", 0, 65535}
};
constexpr Field matrix_fields[]{
    {"transform", "f64[xx,xy,yx,yy,tx,ty]", "source_to_document_px", -extent, extent}
};
constexpr Field drag_fields[]{
    {"pointer", "u32", "id", 0, 4294967295.0},
    {"device", "f64[x,y]", "device_px", -extent, extent},
    {"view.zoom", "f64", "ratio", 1.0 / 32768, 32768, "1"},
    {"view.dpi", "f64", "dpi", 48, 768, "96"},
    {"view.origin_px", "f64[x,y]", "device_px", -extent, extent, "[0,0]"},
    {"view.uncertainty_px", "f64", "device_px", 0, extent, "0"}
};
constexpr auto motion_fields = std::span{drag_fields}.first<2>();
constexpr Field preview_fields[]{
    {"clip", "bounds_i32", "document_px", low, high},
    {"step", "int", "px", 1, 32768, "1"},
    {"original", "bool", "source_space", 0, 1, "false"}
};
constexpr Field compare_fields[]{
    {"region", "bounds_i32", "document_px", 0, 32768},
    {"before", "u16[area]", "sample", 0, 65535},
    {"after", "u16[area]", "sample", 0, 65535},
    {"threshold", "int", "sample", 0, 65535, "0"}
};
constexpr std::uint16_t sample_a[]{0, 10}, sample_b[]{8, 9};
constexpr Operation catalog[]{
    {"transform.begin", 1, "選択の編集を開始", Phase::Start, Output::Damage, {}, Begin{}},
    {"transform.mask.fill", 1, "原画上の矩形の選択濃度を設定", Phase::Editing, Output::Damage,
        fill_fields, FillMask{{1, 2, 4, 5}, 32768}},
    {"transform.mask.write", 1, "原画上の選択を濃淡列で置換", Phase::Editing, Output::Damage,
        write_fields, WriteMask{{0, 0, 2, 1}, sample_a}},
    {"transform.place", 1, "原画からの絶対配置を設定", Phase::Editing, Output::Damage,
        matrix_fields, SetTransform{{1, 0, 0, 1, 2, -1}}},
    {"transform.drag.begin", 1, "操作点をつかむ", Phase::Editing, Output::Grip,
        drag_fields, BeginDrag{1, {4, 4}}},
    {"transform.drag.update", 1, "操作点を追跡", Phase::Dragging, Output::Damage,
        motion_fields, UpdateDrag{1, {5, 4}}},
    {"transform.drag.end", 1, "最後の位置で離す", Phase::Dragging, Output::Damage,
        motion_fields, EndDrag{1, {6, 3}}},
    {"transform.commit", 1, "濃度と配置をまとめて確定", Phase::Finish, Output::Damage, {}, Commit{}},
    {"transform.cancel", 1, "編集前の選択に戻す", Phase::Discard, Output::Damage, {}, Cancel{}},
    {"transform.undo", 1, "確定を一つ戻す", Phase::History, Output::Damage, {}, Undo{}},
    {"transform.redo", 1, "戻した編集を一つ進める", Phase::History, Output::Damage, {}, Redo{}},
    {"transform.preview", 1, "選択濃度とマスク適用後の層αを取得", Phase::Read, Output::Raster,
        preview_fields, Preview{{0, 0, 8, 8}}},
    {"transform.compare", 1, "選択内外の差分を数える", Phase::Read, Output::Counts,
        compare_fields, Compare{{0, 0, 2, 1}, sample_a, sample_b, 1}},
    {"transform.state", 1, "対象と版、配置、編集中の状態、履歴件数を取得", Phase::Read, Output::State,
        {}, Inspect{}}
};
static_assert(std::size(catalog) == std::variant_size_v<Command>);
static_assert([] {
    for (std::size_t i = 0; i < std::size(catalog); ++i)
        if (catalog[i].example.index() != i) return false;
    return true;
}());

constexpr StatusInfo outcomes[]{
    {Status::Ok, "ok", "応答の版と連番で次へ進む"},
    {Status::Invalid, "invalid", "対象の実在、引数、編集段階、ポインターを確認"},
    {Status::Busy, "busy", "描画や先行編集の終了後に状態を再取得"},
    {Status::Stale, "stale", "対象と版、連番を再取得して差分を照合"},
    {Status::Locked, "locked", "所有者の権限と層のロックを確認"},
    {Status::Limit, "limit", "範囲と履歴、空き容量を確認して分割または取消"},
    {Status::NoHistory, "no_history", "戻せる件数と進める件数を確認"},
    {Status::Unresolved, "unresolved", "同じ操作点の追跡を続けるか取り消す"},
    {Status::Canceled, "canceled", "開始状態に復帰済み。新しい編集として再開"},
    {Status::Unsupported, "unsupported", "操作一覧から対応するID、版、引数型を選び直す"}
};

Bounds intersection(Bounds a, Bounds b) noexcept {
    Bounds r{std::max(a.left, b.left), std::max(a.top, b.top),
             std::min(a.right, b.right), std::min(a.bottom, b.bottom)};
    return r.empty() ? Bounds{} : r;
}

bool contains(Bounds outer, Bounds inner) noexcept {
    return !inner.empty() && outer.left <= inner.left && outer.top <= inner.top &&
           outer.right >= inner.right && outer.bottom >= inner.bottom;
}

// Clip each footprint before union. Never narrow an unbounded projection
// to an integer, even if both the old and new placements are off the page.
Bounds projected(Bounds box, Affine m, Bounds clip) noexcept {
    if (box.empty() || clip.empty()) return {};
    double left = extent, top = extent, right = -extent, bottom = -extent;
    for (std::size_t i = 0; i < 4; ++i) {
        const Point p = m.map(anchor(box, directions[i]));
        left = std::min(left, p.x);
        top = std::min(top, p.y);
        right = std::max(right, p.x);
        bottom = std::max(bottom, p.y);
    }
    left = std::max(left, double(clip.left));
    top = std::max(top, double(clip.top));
    right = std::min(right, double(clip.right));
    bottom = std::min(bottom, double(clip.bottom));
    if (left >= right || top >= bottom) return {};
    return {int(std::floor(left)), int(std::floor(top)), int(std::ceil(right)), int(std::ceil(bottom))};
}

Bounds damage(std::optional<Placement> from, std::optional<Placement> to,
              Bounds mask_change, Bounds clip) {
    if (from && to && from->transform == to->transform)
        return projected(mask_change, from->transform, clip);
    Bounds result;
    if (from) result.include(projected(from->source, from->transform, clip));
    if (to) result.include(projected(to->source, to->transform, clip));
    return result;
}

// Document pixel centres only. In a whole/half-pixel translation the
// inverse floor is an exact integer offset. Other cases use the same edge
// decisions as pen hit testing. Skip transparent margins in both readers.
class RasterLookup {
    Bounds source_, area_;
    Mapping mapping_;
    std::optional<Pixel> offset_;
public:
    RasterLookup(Placement p, Bounds region)
        : source_(p.source), area_(projected(p.source, p.transform, region)),
          mapping_(*Mapping::make(p)) {
        const auto m = p.transform;
        const auto half = [](double t) { return std::abs(t) <= 32768 && t * 2 == std::floor(t * 2); };
        if (m.xx == 1 && m.yy == 1 && m.xy == 0 && m.yx == 0 && half(m.tx) && half(m.ty))
            offset_ = Pixel{int(std::floor(0.5 - m.tx)), int(std::floor(0.5 - m.ty))};
    }
    std::optional<Pixel> at(int x, int y) const {
        if (x < area_.left || x >= area_.right || y < area_.top || y >= area_.bottom)
            return std::nullopt;
        if (!offset_) return mapping_.pixel_at({x + 0.5, y + 0.5});
        const Pixel cell{x + offset_->x, y + offset_->y};
        if (cell.x < source_.left || cell.x >= source_.right ||
            cell.y < source_.top || cell.y >= source_.bottom) return std::nullopt;
        return cell;
    }
};

std::uint16_t product(std::uint32_t a, std::uint32_t b) noexcept {
    return static_cast<std::uint16_t>((a * b + 32767u) / 65535u);
}

// A null tile represents the initial gray. Each changed tile has just one
// opposite version in a frame, exchanged in place for undo, redo or cancel.
constexpr int side = 64;
using Tile = std::array<std::uint16_t, side * side>;
struct Backup {
    std::size_t index;
    std::unique_ptr<Tile> other;
};
struct Frame {
    Affine other;
    Bounds changed;
    std::vector<Backup> tiles;
};

class Mask {
    struct Slot {
        std::unique_ptr<Tile> data;
        bool editing{};
    };
    int columns_;
    std::uint16_t base_;
    std::vector<Slot> slots_;
    std::size_t allocated_{};

    std::size_t index(int x, int y) const noexcept {
        return static_cast<std::size_t>((y / side) * columns_ + x / side);
    }
    static std::size_t offset(int x, int y) noexcept {
        return static_cast<std::size_t>((y % side) * side + x % side);
    }
    bool initial(const Tile& tile) const noexcept {
        return std::all_of(tile.begin(), tile.end(), [this](auto v) { return v == base_; });
    }
public:
    Mask(int width, int height, int gray)
        : columns_((width + side - 1) / side), base_(static_cast<std::uint16_t>(gray)),
          slots_(static_cast<std::size_t>(columns_ * ((height + side - 1) / side))) {}

    [[nodiscard]] std::size_t size() const noexcept { return allocated_; }
    [[nodiscard]] std::uint16_t at(Pixel p) const noexcept {
        const auto& tile = slots_[index(p.x, p.y)].data;
        return tile ? (*tile)[offset(p.x, p.y)] : base_;
    }

    // Stage all allocations before swapping or writing a single sample.
    Status write(Frame& frame, Bounds r, std::uint16_t gray,
                 std::span<const std::uint16_t> samples, Bounds& changed) {
        if (r.empty()) return Status::Ok;
        const int left = r.left / side * side, top = r.top / side * side;
        const auto visit = [&](auto fn) {
            for (int y = top; y < r.bottom; y += side) for (int x = left; x < r.right; x += side)
                fn(index(x, y), intersection(r, {x, y, x + side, y + side}));
        };
        const auto value_at = [&](int x, int y) {
            if (samples.empty()) return gray;
            return samples[std::size_t((y - r.top) * (r.right - r.left) + x - r.left)];
        };
        const auto needs_copy = [&](std::size_t i, Bounds b) {
            const auto& slot = slots_[i];
            if (slot.editing) return false;
            if (!slot.data && samples.empty()) return gray != base_;
            for (int y = b.top; y < b.bottom; ++y) for (int x = b.left; x < b.right; ++x) {
                const auto old = slot.data ? (*slot.data)[offset(x, y)] : base_;
                if (old != value_at(x, y)) return true;
            }
            return false;
        };
        std::size_t needed = 0;
        visit([&](std::size_t i, Bounds b) { if (needs_copy(i, b)) ++needed; });
        if (needed > Selection::max_tiles - allocated_) return Status::Limit;
        const auto first = frame.tiles.size();
        if (needed) {
            std::vector<Backup> staged;
            staged.reserve(needed);
            visit([&](std::size_t i, Bounds b) {
                if (!needs_copy(i, b)) return;
                const auto& slot = slots_[i];
                auto copy = std::make_unique_for_overwrite<Tile>();
                if (slot.data) *copy = *slot.data;
                else copy->fill(base_);
                staged.push_back({i, std::move(copy)});
            });
            if (!first) frame.tiles = std::move(staged);
            else frame.tiles.insert(frame.tiles.end(), std::make_move_iterator(staged.begin()),
                                    std::make_move_iterator(staged.end()));
        }
        for (auto& tile : std::span{frame.tiles}.subspan(first)) {
            auto& slot = slots_[tile.index];
            slot.data.swap(tile.other);
            slot.editing = true;
        }
        allocated_ += needed;
        visit([&](std::size_t i, Bounds b) {
            const auto& slot = slots_[i];
            if (!slot.editing) return;
            for (int y = b.top; y < b.bottom; ++y) {
                auto* row = slot.data->data() + offset(b.left, y);
                int first_x = b.right, last_x = b.left;
                for (int x = b.left; x < b.right; ++x, ++row) {
                    const auto value = value_at(x, y);
                    if (*row == value) continue;
                    *row = value;
                    first_x = std::min(first_x, x);
                    last_x = x + 1;
                }
                changed.include({first_x, y, last_x, y + 1});
            }
        });
        frame.changed.include(changed);
        return Status::Ok;
    }

    void exchange(Frame& frame) noexcept {
        for (auto& tile : frame.tiles) {
            auto& slot = slots_[tile.index];
            slot.data.swap(tile.other);
            slot.editing = false;
        }
    }
    void release(Frame& frame) noexcept {
        for (const auto& tile : frame.tiles) if (tile.other) --allocated_;
        frame.tiles.clear();
    }
    // An edit that returns to its initial samples cannot consume history
    // or invalidate a redo branch. Discard redundant tile copies as well.
    void finish(Frame& frame) noexcept {
        for (auto& tile : frame.tiles) {
            auto& slot = slots_[tile.index];
            slot.editing = false;
            const bool unchanged = tile.other ? *slot.data == *tile.other : initial(*slot.data);
            if (unchanged) {
                slot.data = std::move(tile.other);
                --allocated_;
                tile.index = slots_.size();
            } else if (initial(*slot.data)) {
                slot.data.reset();
                --allocated_;
            }
        }
        std::erase_if(frame.tiles, [this](const Backup& b) { return b.index == slots_.size(); });
        if (frame.tiles.empty()) frame.changed = {};
    }
};

} // namespace

std::span<const Operation> operations() noexcept { return catalog; }
std::span<const StatusInfo> statuses() noexcept { return outcomes; }

std::uint16_t PreviewPixel::over(std::uint16_t background) const noexcept {
    return static_cast<std::uint16_t>(alpha + product(65535u - alpha, background));
}

struct Selection::Impl {
    const LayerModel& model;
    Bounds page;
    Token token;
    Placement committed;
    Mask mask;
    std::optional<Session> edit;
    std::optional<Origin> owner;
    Frame pending;
    std::vector<Frame> history;
    std::size_t cursor{};

    Impl(const LayerModel& layers, Target target, Placement initial, int gray)
        : model(layers), page{0, 0, layers.width(), layers.height()}, token{target},
          committed(initial), mask(layers.width(), layers.height(), gray) {
        history.reserve(max_history); // Commit, undo, redo and cancel never allocate.
    }
    std::optional<Placement> visible() const noexcept {
        return edit ? edit->preview() : std::optional{committed};
    }

    Reply preview(Preview p, const Canvas& ink) const {
        if (p.step < 1 || p.step > 32768 || p.clip.left > p.clip.right || p.clip.top > p.clip.bottom)
            return {Status::Invalid};
        Reply result;
        const Bounds r = intersection(page, p.clip);
        if (r.empty()) return result;
        const auto count = [&](int length) { return std::size_t((length + p.step - 1) / p.step); };
        const auto samples = count(r.right - r.left) * count(r.bottom - r.top);
        if (samples > max_samples) return {Status::Limit};
        result.region = r;
        result.pixels.resize(samples);
        const auto place = p.original ? std::optional{Placement{committed.source, {}}} : visible();
        if (!place) return result; // Suppressed drag clears the previous preview.
        const RasterLookup lookup(*place, r);
        std::size_t i = 0;
        for (int y = r.top; y < r.bottom; y += p.step) {
            for (int x = r.left; x < r.right; x += p.step, ++i) {
                const auto cell = lookup.at(x, y);
                if (!cell) continue;
                const auto gray = mask.at(*cell);
                if (gray) result.pixels[i] = {gray, product(ink.alpha(cell->x, cell->y), gray)};
            }
        }
        return result;
    }

    Reply compare(const Compare& c) const {
        const Bounds r = c.region;
        if (!contains(page, r) || c.threshold < 0 || c.threshold > 65535) return {Status::Invalid};
        const auto count = std::size_t(r.right - r.left) * std::size_t(r.bottom - r.top);
        if (count > max_samples) return {Status::Limit};
        if (count != c.before.size() || count != c.after.size()) return {Status::Invalid};
        const auto place = visible();
        if (!place) return {Status::Unresolved};
        const RasterLookup lookup(*place, r);
        Reply result;
        result.region = r;
        std::size_t i = 0;
        auto& diff = result.difference;
        for (int y = r.top; y < r.bottom; ++y) for (int x = r.left; x < r.right; ++x, ++i) {
            const auto cell = lookup.at(x, y);
            const bool inside = cell && mask.at(*cell) != 0;
            if (inside) ++diff.selected;
            if (std::abs(int(c.after[i]) - int(c.before[i])) > c.threshold)
                ++(inside ? diff.changed_inside : diff.changed_outside);
        }
        return result;
    }

    Status modify(const Command& command, Bounds& changed, Reply& reply) {
        if (const auto* fill = std::get_if<FillMask>(&command)) {
            if (fill->source.empty() || fill->gray < 0 || fill->gray > 65535) return Status::Invalid;
            return mask.write(pending, intersection(committed.source, fill->source),
                              static_cast<std::uint16_t>(fill->gray), {}, changed);
        }
        if (const auto* patch = std::get_if<WriteMask>(&command)) {
            const auto r = patch->source;
            if (!contains(committed.source, r)) return Status::Invalid;
            const auto count = std::size_t(r.right - r.left) * std::size_t(r.bottom - r.top);
            if (count > max_samples) return Status::Limit;
            if (count != patch->samples.size()) return Status::Invalid;
            return mask.write(pending, r, 0, patch->samples, changed);
        }
        if (const auto* place = std::get_if<SetTransform>(&command))
            return edit->set_transform(place->transform) ? Status::Ok : Status::Invalid;

        const auto& drag = std::get<BeginDrag>(command);
        const auto mapping = Mapping::make(*visible(), drag.view);
        if (!mapping) return Status::Invalid;
        if (!mapping->grip_at(drag.device)) {
            const auto cell = mapping->pixel_at(drag.device);
            if (!cell || !mask.at(*cell)) return Status::Invalid;
        }
        reply.handle = edit->begin_drag(drag.pointer, drag.device, drag.view);
        return reply.handle ? Status::Ok : Status::Invalid;
    }

    Bounds discard() noexcept {
        const auto changed = pending.changed;
        mask.exchange(pending);
        mask.release(pending);
        pending = {};
        edit.reset();
        owner.reset();
        return changed;
    }

    Status publish(Live live, Bounds& changed) {
        const auto result = edit->commit(live.target, live.drawing, live.locked);
        if (result.verdict != Verdict::Ready) return Status::Invalid;
        mask.finish(pending);
        changed = pending.changed;
        if (result.edit || !pending.tiles.empty()) {
            for (auto i = cursor; i < history.size(); ++i) mask.release(history[i]);
            history.resize(cursor);
            pending.other = committed.transform;
            committed = *edit->preview();
            history.push_back(std::move(pending));
            ++cursor;
            ++token.target.revision;
        }
        pending = {};
        edit.reset();
        owner.reset();
        return Status::Ok;
    }

    Reply run(Token expected, Origin caller, const Command& command, Live live) {
        if (caller != Origin::Human && caller != Origin::Assistant && caller != Origin::Automation)
            return {Status::Invalid};
        if (expected != token && (!std::holds_alternative<Inspect>(command) ||
            expected.target.document != token.target.document || expected.target.layer != token.target.layer))
            return {Status::Stale};
        if (owner && *owner != caller) return {Status::Busy};
        const auto phase = catalog[command.index()].phase;
        if (phase != Phase::Discard) {
            switch (check_proposal(live.target, token.target, live.drawing)) {
            case Verdict::Invalid: return {Status::Invalid};
            case Verdict::Stale: return {Status::Stale};
            case Verdict::Busy: return {Status::Busy};
            case Verdict::Ready: break;
            }
            if (model.width() != page.right || model.height() != page.bottom) return {Status::Stale};
            // Selection geometry is valid over both layer types. The Gray16
            // preview still requires an ink canvas and must never drop RGB.
            const core::LayerPixels layer(model, token.target.layer);
            if (phase == Phase::Read) {
                if (std::holds_alternative<Inspect>(command)) return {};
                if (const auto* p = std::get_if<Preview>(&command)) {
                    if (layer.is_color()) return {Status::Invalid};
                    return preview(*p, model.canvas(token.target.layer));
                }
                return compare(std::get<Compare>(command));
            }
            if (live.locked) return {Status::Locked};
            constexpr auto last = std::numeric_limits<std::uint64_t>::max();
            if (token.target.revision == last || token.sequence >= last - 1) return {Status::Limit};
        }
        if (phase == Phase::Start || phase == Phase::History) {
            if (edit) return {Status::Busy};
        } else {
            if (!edit) return {Status::Invalid};
            if (edit->dragging() && phase != Phase::Dragging && phase != Phase::Discard)
                return {Status::Busy};
        }

        Reply reply;
        auto before = visible();
        Bounds changed;
        switch (phase) {
        case Phase::Start:
            if (cursor == max_history) return {Status::Limit};
            edit.emplace(token.target, committed);
            owner = caller;
            break;
        case Phase::Editing:
            reply.status = modify(command, changed, reply);
            if (reply.status != Status::Ok) return reply;
            break;
        case Phase::Dragging:
            if (const auto* update = std::get_if<UpdateDrag>(&command)) {
                if (!edit->owns_drag(update->pointer)) return {Status::Invalid};
                if (!edit->update_drag(update->pointer, update->device)) reply.status = Status::Unresolved;
            } else {
                const auto& end = std::get<EndDrag>(command);
                if (!edit->owns_drag(end.pointer)) return {Status::Invalid};
                if (!edit->end_drag(end.pointer, end.device)) {
                    changed = discard();
                    reply.status = Status::Canceled;
                }
            }
            break;
        case Phase::Finish:
            before = committed; // Tell a committed-only viewer what to refresh too.
            reply.status = publish(live, changed);
            if (reply.status != Status::Ok) return reply;
            break;
        case Phase::Discard:
            changed = discard();
            break;
        case Phase::History: {
            const bool undo = std::holds_alternative<Undo>(command);
            if (undo ? cursor == 0 : cursor == history.size()) return {Status::NoHistory};
            auto& frame = history[undo ? --cursor : cursor++];
            changed = frame.changed;
            mask.exchange(frame);
            std::swap(committed.transform, frame.other);
            ++token.target.revision;
            break;
        }
        case Phase::Read: return {Status::Invalid}; // Handled above.
        }
        ++token.sequence;
        const auto clip = live.viewport ? intersection(page, *live.viewport) : page;
        reply.dirty = damage(before, visible(), changed, clip);
        return reply;
    }
};

Selection::Selection(const LayerModel& model, Target target, Placement initial, int gray) {
    if (!target.document || !target.layer || gray < 0 || gray > 65535 ||
        !contains({0, 0, model.width(), model.height()}, initial.source) || !Mapping::make(initial))
        throw std::invalid_argument("invalid selection, placement or initial gray");
    (void)core::LayerPixels(model, target.layer);
    impl_ = std::make_unique<Impl>(model, target, initial, gray);
}

Selection::~Selection() = default;

State Selection::state() const noexcept {
    const auto& s = *impl_;
    return {s.token, s.page, s.committed, s.visible(), s.owner, s.edit && s.edit->dragging(),
            s.cursor, s.history.size() - s.cursor, s.mask.size()};
}

Reply Selection::execute(Token expected, Origin origin, const Command& command, Live live) {
    if (command.valueless_by_exception()) return {Status::Invalid};
    try {
        auto reply = impl_->run(expected, origin, command, live);
        if (reply.status == Status::Ok || reply.status == Status::Canceled ||
            reply.status == Status::Unresolved) reply.state = state();
        return reply;
    } catch (const std::bad_alloc&) {
        return {Status::Limit};
    } catch (const std::invalid_argument&) {
        return {Status::Invalid};
    }
}

Reply Selection::execute_named(Token expected, Origin origin, std::string_view id,
                               std::uint32_t version, const Command& command, Live live) {
    if (command.valueless_by_exception()) return {Status::Invalid};
    const auto& op = catalog[command.index()];
    if (op.id != id || op.version != version) return {Status::Unsupported};
    return execute(expected, origin, command, live);
}

} // namespace slopigment::studio::transform
