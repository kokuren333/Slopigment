// SPDX-License-Identifier: Apache-2.0
#include "detail.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace slopigment::studio::panels::detail {
namespace {

constexpr double epsilon = 1e-9; // document px
constexpr double max_coordinate = 1048576;
constexpr double min_length = 1e-6;

double pixels(double mm, Page page) {
    return mm * (double(page.dpi) / 25.4);
}

Point delta(Point a, Point b) {
    return {a.x - b.x, a.y - b.y};
}

double dot(Point a, Point b) {
    return a.x * b.x + a.y * b.y;
}

double length(Point v) {
    return std::hypot(v.x, v.y);
}

bool rows(Cut cut) {
    const auto v = delta(cut.b, cut.a);
    return std::abs(v.x) >= std::abs(v.y);
}

// Canonical endpoint order makes reverse drags equivalent. The normal
// points towards increasing y for a row cut and increasing x otherwise.
bool canonicalize(Cut& cut) {
    for (double x : {cut.a.x, cut.a.y, cut.b.x, cut.b.y})
        if (!(std::abs(x) <= max_coordinate)) return false;
    const auto v = delta(cut.b, cut.a);
    if (length(v) < min_length) return false;
    if (rows(cut) ? v.x < 0 : v.y < 0) std::swap(cut.a, cut.b);
    return true;
}

Point normal(Cut cut) {
    const auto v = delta(cut.b, cut.a);
    const double n = length(v);
    return rows(cut) ? Point{-v.y / n, v.x / n} : Point{v.y / n, -v.x / n};
}

void append(Polygon& ring, Point p) {
    if (ring.empty() || length(delta(p, ring.back())) > epsilon) ring.push_back(p);
}

void finish(Polygon& ring) {
    if (ring.size() > 1 && length(delta(ring.front(), ring.back())) <= epsilon)
        ring.pop_back();
    if (ring.size() < 3) ring.clear();
}

struct Parts {
    Polygon low, high;
};

// Both pieces use exactly the same intersection vertices. Clip the strip
// itself too, so a coloured gutter never extends into another division.
Parts partition(const Polygon& ring, Point origin, Point n, double offset) {
    Parts out;
    if (ring.empty()) return out;
    const auto distance = [&](Point p) { return dot(delta(p, origin), n) - offset; };
    Point a = ring.back();
    double da = distance(a);
    for (Point b : ring) {
        const double db = distance(b);
        if ((da < 0 && db > 0) || (da > 0 && db < 0)) {
            const auto t = da / (da - db);
            Point cross{std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t)};
            // Keep an exact pixel-edge clip exact through floor/ceil in
            // the redraw bounds, even after several nested cuts.
            if (n.y == 0) cross.x = origin.x + offset / n.x;
            if (n.x == 0) cross.y = origin.y + offset / n.y;
            append(out.low, cross);
            append(out.high, cross);
        }
        if (db <= 0) append(out.low, b);
        if (db >= 0) append(out.high, b);
        a = b;
        da = db;
    }
    finish(out.low);
    finish(out.high);
    return out;
}

// A convex polygon's narrowest projection has a support line along one
// edge. Axis-aligned bounds alone would admit very thin diagonal slivers.
bool wide_enough(const Polygon& ring, double minimum) {
    if (ring.size() < 3) return false;
    Point a = ring.back();
    for (Point b : ring) {
        const auto edge = delta(b, a);
        const Point inward{-edge.y, edge.x};
        const double threshold = (minimum - epsilon) * length(edge);
        if (std::none_of(ring.begin(), ring.end(), [&](Point p) {
                return dot(inward, delta(p, a)) >= threshold;
            })) return false;
        a = b;
    }
    return true;
}

Polygon rectangle(Rect r) {
    return {{r.left, r.top}, {r.right, r.top}, {r.right, r.bottom}, {r.left, r.bottom}};
}

template<class Items>
auto find_id(Items& items, PanelId id) {
    return std::find_if(items.begin(), items.end(), [=](const auto& item) { return item.id == id; });
}

bool high_first(const Division& d, Direction direction) {
    return direction == Direction::RightToLeft && !rows(d.cut);
}

// Start with the cut hierarchy. A continuous horizontal break takes
// precedence even if the author divided both columns independently.
void arrange_rows(std::vector<Panel>& panels) {
    struct Extent { double top, bottom; std::size_t index, row; };
    std::vector<Extent> extents;
    extents.reserve(panels.size());
    for (const auto& panel : panels) {
        double top = panel.polygon.front().y, bottom = top;
        for (auto p : panel.polygon) {
            top = std::min(top, p.y);
            bottom = std::max(bottom, p.y);
        }
        extents.push_back({top, bottom, extents.size(), 0});
    }
    std::sort(extents.begin(), extents.end(), [](auto a, auto b) { return a.top < b.top; });
    double bottom = extents.front().bottom;
    std::size_t row = 0;
    for (auto& e : extents) {
        if (e.top >= bottom - epsilon) ++row;
        e.row = row;
        bottom = std::max(bottom, e.bottom);
    }
    if (!row) return;
    std::sort(extents.begin(), extents.end(), [](auto a, auto b) {
        return a.row != b.row ? a.row < b.row : a.index < b.index;
    });
    std::vector<Panel> ordered;
    ordered.reserve(panels.size());
    for (auto e : extents) ordered.push_back(std::move(panels[e.index]));
    panels = std::move(ordered);
}

Status arrange(Layout& layout) {
    auto& panels = layout.panels;
    if (layout.order.empty()) {
        arrange_rows(panels);
        return Status::Ok;
    }
    if (layout.order.size() != panels.size()) return Status::InvalidOrder;
    auto next = panels.begin();
    for (auto id : layout.order) {
        // Search only the unplaced suffix, rejecting duplicates as well.
        auto it = std::find_if(next, panels.end(), [=](const Panel& p) { return p.id == id; });
        if (it == panels.end()) return Status::InvalidOrder;
        std::iter_swap(next++, it);
    }
    return Status::Ok;
}

Status add_split(Layout& layout, Split request, PanelId next) {
    if (find_id(layout.panels, request.panel) == layout.panels.end()) return Status::UnknownPanel;
    if (layout.panels.size() >= Editor::max_panels ||
        next > std::numeric_limits<PanelId>::max() - 2) return Status::Limit;
    if (!canonicalize(request.cut)) return Status::InvalidCut;
    Division d{request.panel, next, next + 1, request.cut, {}, {}};
    layout.divisions.push_back(d);
    if (!layout.order.empty()) {
        auto pos = std::find(layout.order.begin(), layout.order.end(), request.panel);
        const bool reverse = high_first(d, layout.direction);
        *pos = reverse ? d.high : d.low;
        layout.order.insert(pos + 1, reverse ? d.low : d.high);
    }
    return Status::Ok;
}

Status merge(Layout& layout, PanelId id) {
    auto it = find_id(layout.divisions, id);
    if (it == layout.divisions.end()) return Status::UnknownDivision;
    for (auto child : {it->low, it->high})
        if (find_id(layout.panels, child) == layout.panels.end()) return Status::HasDescendants;
    if (!layout.order.empty()) {
        auto a = std::find(layout.order.begin(), layout.order.end(), it->low);
        auto b = std::find(layout.order.begin(), layout.order.end(), it->high);
        *std::min(a, b) = id;
        layout.order.erase(std::max(a, b));
    }
    layout.divisions.erase(it);
    return Status::Ok;
}

bool contained(Rect box, Rect safe, double margin) {
    return box.left - safe.left >= margin - epsilon && box.top - safe.top >= margin - epsilon &&
           safe.right - box.right >= margin - epsilon && safe.bottom - box.bottom >= margin - epsilon;
}

// Use the corner nearest each edge. This also checks slanted boundaries
// where the box fits the panel bounds but actually straddles a gutter.
bool contained(Rect box, const Polygon& ring, double margin) {
    if (ring.empty()) return false;
    Point a = ring.back();
    for (Point b : ring) {
        const auto edge = delta(b, a);
        const Point inward{-edge.y, edge.x};
        const Point near{inward.x >= 0 ? box.left : box.right, inward.y >= 0 ? box.top : box.bottom};
        if (dot(inward, delta(near, a)) < (margin - epsilon) * length(edge)) return false;
        a = b;
    }
    return true;
}

} // namespace

Status rebuild(Layout& layout) {
    const auto page = layout.page;
    const auto m = page.safe_mm;
    if (!page.dpi) return Status::InvalidPage;
    for (double mm : {m.left, m.top, m.right, m.bottom, page.min_panel_mm})
        if (!std::isfinite(mm) || mm < 0) return Status::InvalidPage;
    const double minimum = std::max(1.0, pixels(page.min_panel_mm, page));
    const Rect safe{pixels(m.left, page), pixels(m.top, page),
                    layout.width_px - pixels(m.right, page), layout.height_px - pixels(m.bottom, page)};
    if (safe.right - safe.left < minimum - epsilon || safe.bottom - safe.top < minimum - epsilon)
        return Status::InvalidPage;
    layout.safe_px = safe;
    auto& panels = layout.panels;
    panels.clear();
    panels.reserve(layout.divisions.size() + 1);
    panels.push_back({root_id, rectangle(safe)});
    for (auto& d : layout.divisions) {
        const double width = pixels(d.cut.gutter_mm, page);
        if (!std::isfinite(width) || width < 0 || (d.cut.gutter_mm != 0 && width < min_length))
            return Status::InvalidGutter;
        auto parent = find_id(panels, d.id);
        if (parent == panels.end()) return Status::UnknownPanel;
        const Point n = normal(d.cut);
        auto parts = partition(parent->polygon, d.cut.a, n, -width / 2);
        if (width > 0) {
            auto upper = partition(parts.high, d.cut.a, n, width / 2);
            d.gutter = std::move(upper.low);
            parts.high = std::move(upper.high);
        } else {
            d.gutter.clear();
        }
        if (!wide_enough(parts.low, minimum) || !wide_enough(parts.high, minimum))
            return Status::TooSmall;
        Panel first{d.low, std::move(parts.low)}, second{d.high, std::move(parts.high)};
        if (high_first(d, layout.direction)) std::swap(first, second);
        *parent = std::move(first);
        panels.insert(parent + 1, std::move(second));
    }
    return arrange(layout);
}

Status change(Layout& layout, const Command& command, PanelId next_id) {
    if (const auto* split = std::get_if<Split>(&command)) {
        const auto status = add_split(layout, *split, next_id);
        if (status != Status::Ok) return status;
    } else if (const auto* adjust = std::get_if<Adjust>(&command)) {
        auto it = find_id(layout.divisions, adjust->division);
        if (it == layout.divisions.end()) return Status::UnknownDivision;
        Cut cut = adjust->cut;
        if (!canonicalize(cut)) return Status::InvalidCut;
        // Keep the same child on the same side across a 45-degree change
        // of dominant axis, even when the canonical normal reverses.
        if (dot(normal(it->cut), normal(cut)) < 0) std::swap(it->low, it->high);
        it->cut = cut;
    } else if (const auto* join = std::get_if<Merge>(&command)) {
        const auto status = merge(layout, join->division);
        if (status != Status::Ok) return status;
    } else if (const auto* tint = std::get_if<SetGutterFill>(&command)) {
        auto it = find_id(layout.divisions, tint->division);
        if (it == layout.divisions.end()) return Status::UnknownDivision;
        const auto c = tint->fill;
        if (c.r > c.a || c.g > c.a || c.b > c.a) return Status::InvalidColor;
        it->fill = c;
        return Status::Ok;
    } else if (const auto* page = std::get_if<SetPage>(&command)) {
        layout.page = page->page;
    } else if (const auto* read = std::get_if<SetReadingOrder>(&command)) {
        if (read->direction != Direction::LeftToRight && read->direction != Direction::RightToLeft)
            return Status::InvalidOrder;
        if (read->order.size() > Editor::max_panels) return Status::InvalidOrder;
        layout.direction = read->direction;
        layout.order = read->order;
    } else {
        return Status::Unsupported;
    }
    return rebuild(layout);
}

Status check_area(const Layout& layout, const CheckArea& area) {
    const Rect r = area.box_px;
    const double margin = pixels(area.clearance_mm, layout.page);
    if (!(r.left < r.right && r.top < r.bottom) || !std::isfinite(margin) || area.clearance_mm < 0)
        return Status::InvalidArea;
    for (double x : {r.left, r.top, r.right, r.bottom})
        if (!std::isfinite(x)) return Status::InvalidArea;
    const auto& screen = area.display;
    if (screen && (screen->width_px <= 0 || screen->height_px <= 0 || screen->inset_px < 0 ||
                   screen->inset_px > (std::min(screen->width_px, screen->height_px) - 1) / 2))
        return Status::InvalidArea;
    const auto panel = find_id(layout.panels, area.panel);
    if (panel == layout.panels.end()) return Status::UnknownPanel;
    if (!contained(r, layout.safe_px, margin)) return Status::OutsideSafeArea;
    if (!contained(r, panel->polygon, margin)) return Status::OutsidePanel;
    if (screen) {
        // Cross multiply to preserve exact integer slice boundaries. Ending
        // on a boundary is allowed, starting there enters the next slice.
        const double w = screen->width_px;
        const double h = double(screen->height_px) * layout.width_px;
        const double inset = double(screen->inset_px) * layout.width_px;
        const double start = std::floor(r.top * w / h) * h;
        if (r.left * w < inset || (layout.width_px - r.right) * w < inset ||
            r.top * w < start + inset || r.bottom * w > start + h - inset)
            return Status::OutsideSlice;
    }
    return Status::Ok;
}

Status pick(const Layout& layout, const Pick& request, std::optional<Hit>& hit) {
    const auto p = request.point;
    if (!std::isfinite(p.x) || !std::isfinite(p.y) ||
        !std::isfinite(request.reach_px) || request.reach_px < 0) return Status::InvalidArea;
    const Rect r = layout.safe_px;
    hit.reset();
    if (p.x < r.left || p.x >= r.right || p.y < r.top || p.y >= r.bottom) return Status::Ok;
    PanelId id = root_id;
    for (const auto& d : layout.divisions) {
        if (d.id != id) continue;
        const double distance = dot(delta(p, d.cut.a), normal(d.cut));
        const double half = pixels(d.cut.gutter_mm, layout.page) / 2 + request.reach_px;
        // Half-open strips. Parent handles have priority where two
        // expanded picking areas meet. Reading order cannot change a hit.
        if (distance >= -half && distance < half) {
            hit = Hit{Part::Division, id};
            return Status::Ok;
        }
        id = distance < 0 ? d.low : d.high;
    }
    hit = Hit{Part::Panel, id};
    return Status::Ok;
}

void clip(Layout& layout, Bounds bounds) {
    const auto trim = [&](Polygon& ring) {
        if (bounds.empty()) {
            ring.clear();
            return;
        }
        ring = partition(ring, {}, {1, 0}, bounds.left).high;
        ring = partition(ring, {}, {1, 0}, bounds.right).low;
        ring = partition(ring, {}, {0, 1}, bounds.top).high;
        ring = partition(ring, {}, {0, 1}, bounds.bottom).low;
    };
    for (auto& panel : layout.panels) trim(panel.polygon);
    for (auto& d : layout.divisions) trim(d.gutter);
}

Bounds damage(const Layout& before, const Layout& after) {
    Bounds dirty;
    const auto include = [&](const Polygon& ring) {
        if (ring.empty()) return;
        Rect r{ring[0].x, ring[0].y, ring[0].x, ring[0].y};
        for (auto p : ring) {
            r.left = std::min(r.left, p.x);
            r.top = std::min(r.top, p.y);
            r.right = std::max(r.right, p.x);
            r.bottom = std::max(r.bottom, p.y);
        }
        dirty.include({int(std::floor(r.left)), int(std::floor(r.top)),
                       int(std::ceil(r.right)), int(std::ceil(r.bottom))});
    };
    const auto compare = [&](const Layout& a, const Layout& b) {
        for (std::size_t i = 0; i < a.panels.size(); ++i)
            if (i >= b.panels.size() || a.panels[i] != b.panels[i]) include(a.panels[i].polygon);
        for (const auto& d : a.divisions) {
            auto it = find_id(b.divisions, d.id);
            if (it == b.divisions.end() || *it != d) include(d.gutter);
        }
    };
    compare(before, after);
    compare(after, before);
    return dirty;
}

} // namespace slopigment::studio::panels::detail
