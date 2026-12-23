// SPDX-License-Identifier: Apache-2.0
#include "modules/core/module.hpp"
#include <algorithm>
#include <map>
#include <stdexcept>

namespace slopigment::studio::core {
namespace {
using color::Rgba16;
using color::Surface;
constexpr int side = Canvas::side;
constexpr auto max_mask_area = 2ULL * 1024 * 1024;
constexpr std::size_t selection_tile_allowance = 3 * sizeof(LayerPixels::Tile) + 1024;
using Key = std::pair<int,int>;
using Pixels = LayerPixels::Tile;

struct Limit {};
std::size_t offset(int x, int y) {
    return static_cast<std::size_t>((y % side) * side + x % side);
}
Rgba16 scale(Rgba16 c, std::uint16_t w) {
    return color::mix_swatches({}, c, w);
}
std::pair<int,int> mapped(SelectionTransform t, int x, int y, int w, int h) {
    switch (t) {
        case SelectionTransform::Identity: return {x,y};
        case SelectionTransform::FlipHorizontal: return {w-1-x,y};
        case SelectionTransform::FlipVertical: return {x,h-1-y};
        case SelectionTransform::Rotate90CW: return {h-1-y,x};
        case SelectionTransform::Rotate180: return {w-1-x,h-1-y};
        case SelectionTransform::Rotate270CW: return {y,w-1-x};
    }
    return {x,y};
}
}

// A journal owns detached nodes. Unlike replacing the whole canvas, this
// preserves earlier Stroke tile addresses across Undo and stores only dirty
// tiles. All allocations occur before exchanging the first live node.
class SelectionEdit {
    using Gray = decltype(Canvas::tiles_);
    using Chroma = decltype(Surface::tiles_);
    std::map<int, Gray::node_type> gray_;
    std::map<Key, Chroma::node_type> chroma_;
public:
    Bounds damage{};
    std::size_t backups{};
    [[nodiscard]] std::size_t count() const noexcept { return gray_.size() + chroma_.size(); }

    void prepare(Canvas& ink, Surface* surface, const LayerPixels& original,
                 std::map<Key, Pixels>& scratch, std::size_t free_color) {
        Gray gray_ready;
        Chroma color_ready;
        std::size_t new_gray = 0, new_color = 0, erased_color = 0;
        for (auto& [key, pixels] : scratch) {
            bool changed = false, fallback = true, nonempty = false;
            std::size_t n = 0;
            for (int y=key.second; y<key.second+side; ++y) {
                for (int x=key.first; x<key.first+side; ++x) {
                    const auto p = pixels[offset(x,y)];
                    const auto a = ink.alpha(x,y);
                    const bool difference = p != original.pixel(x,y);
                    changed |= difference;
                    fallback &= p == Rgba16{0,0,0,a};
                    nonempty |= p.a != 0;
                    n += p.a != 0;
                    if (difference) damage.include({x,y,x+1,y+1});
                }
            }
            if (!changed) continue;
            if (surface) {
                const bool had = surface->tiles_.contains(key);
                // If the replacement equals the original ink fallback we may
                // omit this color override. A transparent override must remain
                // when needed to hide nonzero original black ink.
                if (!fallback) {
                    auto tile = std::make_unique<Surface::Tile>();
                    tile->pixels = pixels;
                    tile->nonempty = n;
                    auto it = color_ready.emplace(key,std::move(tile)).first;
                    chroma_.emplace(key,color_ready.extract(it));
                    new_color += !had;
                } else {
                    chroma_.try_emplace(key);
                    erased_color += had;
                }
                backups += had;
            } else {
                const auto id = ink.key(key.first,key.second);
                const bool had = ink.tiles_.contains(id);
                if (nonempty) {
                    Canvas::Tile tile{};
                    for (std::size_t i=0;i<tile.size();++i) tile[i] = pixels[i].a;
                    auto it = gray_ready.emplace(id,std::move(tile)).first;
                    gray_.emplace(id,gray_ready.extract(it));
                    new_gray += !had;
                } else {
                    gray_.try_emplace(id);
                }
                backups += had;
            }
        }
        if (surface) {
            // Enforce aggregate and per-surface capacity by final tile count.
            if (new_color > free_color + erased_color ||
                surface->tile_count() - erased_color + new_color > surface->tile_limit())
                throw Limit{};
        } else if (new_gray) {
            // Reserve for either direction and any intermediate node order.
            // Do not rehash down: earlier selection journals may need the
            // larger capacity on rollback.
            const auto needed = ink.tiles_.size() + new_gray;
            if (needed > ink.tiles_.bucket_count() * ink.tiles_.max_load_factor())
                ink.tiles_.reserve(needed);
        }
    }

    void exchange(Canvas& ink, Surface* surface) {
        if (surface) {
            for (auto& [key,node] : chroma_) {
                auto current = surface->tiles_.extract(key);
                if (!node.empty()) surface->tiles_.insert(std::move(node));
                node = std::move(current);
            }
        } else {
            // Redoing an earlier layer insertion may recreate its Canvas
            // with a different bucket count. Ensure capacity before any
            // node is exchanged; a failed reserve leaves the edit untouched.
            std::size_t additions = 0;
            for (const auto& [key,node] : gray_)
                additions += !node.empty() && !ink.tiles_.contains(key);
            const auto needed = ink.tiles_.size()+additions;
            if (needed > ink.tiles_.bucket_count()*ink.tiles_.max_load_factor())
                ink.tiles_.reserve(needed);
            for (auto& [key,node] : gray_) {
                auto current = ink.tiles_.extract(key);
                if (!node.empty()) ink.tiles_.insert(std::move(node));
                node = std::move(current);
            }
        }
    }
};

Bounds Document::exchange_selection(Edit& edit) {
    auto& layer = layers_.layers_[layers_.ink_index(edit.layer)];
    auto& change = *std::get<MaskEdit>(edit.action);
    change.exchange(*layer.ink,layer.color.get());
    return change.damage;
}

Result Document::apply_selection(const SelectionRequest& request) {
    if (const auto status = check(request.target); status != Verdict::Ready) return {status};
    const auto b = request.region;
    if (b.empty() || b.left < 0 || b.top < 0 ||
        b.right > layers_.width() || b.bottom > layers_.height() ||
        request.action < SelectionAction::Move || request.action > SelectionAction::Erase ||
        request.transform < SelectionTransform::Identity || request.transform > SelectionTransform::Rotate270CW)
        return {Verdict::Invalid};
    if (request.action == SelectionAction::Erase &&
        (request.dx || request.dy || request.transform != SelectionTransform::Identity))
        return {Verdict::Invalid};
    const int width = b.right-b.left, height = b.bottom-b.top;
    const auto area = std::uint64_t(width)*height;
    if (area > max_mask_area || (!request.coverage.empty() && request.coverage.size()!=area))
        return {Verdict::Invalid};
    if (request.action != SelectionAction::Erase && !request.dx && !request.dy &&
        request.transform == SelectionTransform::Identity) return {Verdict::Ready};
    constexpr auto base = sizeof(Edit)+sizeof(SelectionEdit)+512;
    if (!limits_.max_edits || base > limits_.max_bytes) return {Verdict::Invalid,{},false,true};
    const auto capacity = (limits_.max_bytes-base)/selection_tile_allowance;
    auto& layer = layers_.layers_[layers_.ink_index(request.target.layer)];
    const auto original = layer_pixels(request.target.layer);
    std::map<Key,Pixels> scratch;
    const auto mask = [&](int x,int y) -> std::uint16_t {
        return request.coverage.empty() ? 65535 :
            request.coverage[static_cast<std::size_t>(y)*width+x];
    };
    const auto current = [&](int x,int y) {
        const Key key{x-x%side,y-y%side};
        const auto it = scratch.find(key);
        return it == scratch.end() ? original.pixel(x,y) : it->second[offset(x,y)];
    };
    const auto write = [&](int x,int y,Rgba16 value) {
        if (value==current(x,y)) return;
        const Key key{x-x%side,y-y%side};
        auto it = scratch.find(key);
        if (it==scratch.end()) {
            if (scratch.size()>=capacity) throw Limit{};
            it = scratch.try_emplace(key).first;
            for (int iy=0;iy<side;++iy)
                for (int ix=0;ix<side;++ix)
                    it->second[static_cast<std::size_t>(iy*side+ix)] =
                        original.pixel(key.first+ix,key.second+iy);
        }
        it->second[offset(x,y)] = value;
    };
    const auto destination = [&](int x,int y) {
        const auto [mx,my]=mapped(request.transform,x,y,width,height);
        return std::pair{std::int64_t(b.left)+request.dx+mx,
                         std::int64_t(b.top)+request.dy+my};
    };
    auto change = std::make_shared<SelectionEdit>();
    try {
        if (request.action!=SelectionAction::Copy) {
            for(int y=0;y<height;++y) for(int x=0;x<width;++x) {
                const auto a = mask(x,y);
                const auto [tx,ty]=destination(x,y);
                if (request.action==SelectionAction::Move &&
                    tx==b.left+x && ty==b.top+y) continue;
                if (a) write(b.left+x,b.top+y,
                             scale(original.pixel(b.left+x,b.top+y),std::uint16_t(65535-a)));
            }
        }
        if (request.action!=SelectionAction::Erase) {
            for(int y=0;y<height;++y) for(int x=0;x<width;++x) {
                const auto a=mask(x,y);
                if(!a) continue;
                const auto src=scale(original.pixel(b.left+x,b.top+y),a);
                if(!src.a) continue;
                const auto [tx,ty]=destination(x,y);
                if (tx==b.left+x && ty==b.top+y) continue;
                if(tx<0 || ty<0 || tx>=layers_.width() || ty>=layers_.height()) continue;
                const int px=static_cast<int>(tx), py=static_cast<int>(ty);
                write(px,py,color::source_over(src,current(px,py)));
            }
        }
        change->prepare(*layer.ink,layer.color.get(),original,scratch,free_color_tiles());
    } catch (const Limit&) {
        return {Verdict::Invalid,{},false,true};
    }
    if (!change->count()) return {Verdict::Ready};
    // Stage history metadata before touching pixels. No allocations after.
    auto& edit=edits_.emplace_back(request.target.layer,
        base+change->count()*selection_tile_allowance,std::move(change));
    edit.saved_tiles=std::get<MaskEdit>(edit.action)->backups;
    Bounds damage;
    try {
        damage=exchange_selection(edit);
    } catch (...) {
        edits_.pop_back();
        throw;
    }
    publish_edit();
    return {Verdict::Ready,damage,true};
}
}
