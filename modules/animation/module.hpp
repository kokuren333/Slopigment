// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/core/module.hpp"
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace slopigment::studio::animation {
using Frame = std::uint32_t;
using TrackId = std::uint64_t;
using CelId = std::uint64_t;

enum class TrackRole { Background, Character, Effects };
enum class ReferenceKind { Storyboard, Draft2D, Draft3D };

struct Rate {
    std::uint32_t numerator{24};
    std::uint32_t denominator{1};
};
struct Range {
    Frame begin{}, end{}; // half-open frame interval, not stroke timestamps
    [[nodiscard]] bool contains(Frame frame) const noexcept { return begin <= frame && frame < end; }
};
struct Exposure {
    Range frames;
    CelId cel;
};
// The reference is only an opaque asset identifier; no raster inference or file IO.
struct Reference {
    Range frames;
    ReferenceKind kind;
    std::string asset;
};
class TimelineCheckpoint;

struct CelTarget {
    std::uint64_t timeline{}, layout_revision{};
    TrackId track{};
    Frame frame{};
    CelId cel{};
    Target document{};
    bool operator==(const CelTarget&) const = default;
};

// A single-writer timeline. Each cel owns a distinct editable core Document.
// Holds deliberately share a cel's art; unrelated cels have separate Documents.
// Every document ID must be unique across the calling app; persistent cel IDs
// are separate from the live document identity.
// Timing/metadata changes are revision guarded and forbidden during ink contact.
class Timeline {
public:
    Timeline(std::uint64_t id, int width, int height, Frame frames, Rate rate = {});
    Timeline(const Timeline&) = delete;
    Timeline& operator=(const Timeline&) = delete;

    [[nodiscard]] std::uint64_t id() const noexcept { return id_; }
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }
    [[nodiscard]] int width() const noexcept { return width_; }
    [[nodiscard]] int height() const noexcept { return height_; }
    [[nodiscard]] std::vector<TrackId> track_ids() const { std::vector<TrackId> out; for(const auto& [id,track]:tracks_) out.push_back(id); return out; }
    [[nodiscard]] std::vector<CelId> cel_ids() const { std::vector<CelId> out; for(const auto& [id,cel]:cels_) out.push_back(id); return out; }
    [[nodiscard]] Frame frame_count() const noexcept { return frames_; }
    [[nodiscard]] Rate rate() const noexcept { return rate_; }
    [[nodiscard]] bool drawing() const noexcept { return active_.has_value(); }
    [[nodiscard]] std::optional<TrackRole> role(TrackId track) const noexcept;
    [[nodiscard]] const std::map<Frame, Exposure>* exposures(TrackId track) const noexcept;
    [[nodiscard]] const std::vector<Reference>& references() const noexcept { return references_; }
    [[nodiscard]] const core::Document* document(CelId cel) const noexcept;
    [[nodiscard]] bool protected_cel(CelId cel) const noexcept;
    [[nodiscard]] std::optional<CelTarget> target_at(TrackId, Frame) const;
    // Bottom-to-top exposure order: Background, Character, Effects; ascending
    // track ID within each category. The same cel may intentionally occur twice.
    [[nodiscard]] std::vector<CelId> exposed_cels(Frame) const;

    [[nodiscard]] Verdict add_track(std::uint64_t expected, TrackId, TrackRole);
    [[nodiscard]] Verdict create_cel(std::uint64_t expected, CelId, core::HistoryLimits limits = {},
                                     std::uint64_t document_id = 0,
                                     core::ColorCapacity capacity = core::ColorCapacity::Standard);
    [[nodiscard]] Verdict protect(std::uint64_t expected, CelId, bool);
    [[nodiscard]] Verdict expose(std::uint64_t expected, TrackId, Range, CelId);
    [[nodiscard]] Verdict clear_exposure(std::uint64_t expected, TrackId, Frame start);
    [[nodiscard]] Verdict add_reference(std::uint64_t expected, Reference reference);
    [[nodiscard]] core::Result ink(CelTarget, InkEvent, Brush = {}, core::BrushPaint = {});
    [[nodiscard]] core::Result undo(CelTarget);
    [[nodiscard]] core::Result redo(CelTarget);
    [[nodiscard]] Verdict create_layer(CelTarget);
    [[nodiscard]] Verdict select_layer(CelTarget, LayerId);
    [[nodiscard]] Verdict lock_layer(CelTarget, bool);
    [[nodiscard]] Verdict set_visible(CelTarget, bool);
    [[nodiscard]] Verdict set_opacity(CelTarget, int);
    [[nodiscard]] Verdict set_name(CelTarget, std::string_view);

private:
    friend class TimelineCheckpoint;
    struct Track {
        TrackRole role;
        std::map<Frame, Exposure> exposures;
    };
    struct Cel {
        std::unique_ptr<core::Document> document;
        bool locked{};
    };
    const std::uint64_t id_;
    const int width_, height_;
    const Frame frames_;
    const Rate rate_;
    std::uint64_t revision_{};
    std::map<TrackId, Track> tracks_;
    std::map<CelId, Cel> cels_;
    std::vector<Reference> references_;
    std::optional<CelTarget> active_;

    [[nodiscard]] Verdict layout_check(std::uint64_t) const noexcept;
    [[nodiscard]] Verdict edit_check(const CelTarget&) const;
    [[nodiscard]] bool valid_range(Range frames) const noexcept;
    [[nodiscard]] core::Document& mutable_document(CelId cel);
};
} // namespace slopigment::studio::animation
