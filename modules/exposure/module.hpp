// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/contract.hpp"
#include "modules/sprite/module.hpp"
#include <cstddef>
#include <cstdint>
#include <list>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

namespace slopigment::studio::exposure {

using ShotId = std::uint64_t;
using DrawingId = std::uint64_t; // immutable artwork reference on the bound layer
using Frame = std::uint32_t;     // one-based number, never an artwork or sprite ID

struct Rate {
    std::uint32_t numerator{24}, denominator{1}; // frames per second
    bool operator==(const Rate&) const = default;
};
struct ShotRange {
    Frame first{}, last{}; // inclusive, in the storyboard sequence
    Rate rate{};
    bool operator==(const ShotRange&) const = default;
};

enum class Kind { Missing, Blank, Key, Inbetween, Manual, Hold };
struct Point {
    std::int32_t x{}, y{}; // document pixels
    bool operator==(const Point&) const = default;
};
struct WidthCue {
    Point position{};
    std::uint16_t width_q8{}; // 1/256 px, annotation only
    bool operator==(const WidthCue&) const = default;
};
struct Slot {
    Kind kind{Kind::Missing};
    DrawingId drawing{}; // zero only for Missing and Blank
    Frame source{};      // direct local anchor, self for drawings, zero if absent
    std::optional<WidthCue> cue{};
    bool operator==(const Slot&) const = default;
};
struct State {
    ShotRange range{};
    bool still{};
    sprite::Playback playback{sprite::Playback::Once};
    std::vector<Slot> rows; // index = local frame - 1
    bool operator==(const State&) const = default;
};

// The request selects exactly one shot. All edit coordinates are local.
struct Create {
    ShotRange range{};
    DrawingId first{}, last{};
    bool still{}; // equal drawings alone do not imply a still
    sprite::Playback playback{sprite::Playback::Once};
};
struct SetCell {
    Frame frame{};
    Kind kind{}; // Hold has its own operation
    DrawingId drawing{};
};
struct Hold {
    Frame anchor{}, first{}, count{}; // complete new span, includes the anchor
};
enum class Notation { Counts, Starts };
struct Retime {
    Frame first{}, last{}; // inclusive, complete exposures only
    Notation notation{};
    std::vector<Frame> values; // one length or one local start per drawing, in order
};
struct Conform {
    ShotRange range{}; // update storyboard placement/rate or move the closing key
};
struct SetWidthCue {
    Frame frame{};
    std::optional<WidthCue> cue{}; // null clears the annotation
};
struct Undo {};
struct Redo {};
struct Inspect {};
struct Timing {};
struct Gaps {
    Frame left{}, right{}; // consecutive key positions
};
struct Registration {
    Point left{}, right{}, destination{}; // user-picked landmarks
};
struct References {
    Frame frame{};
    std::optional<Registration> align{}; // view only
};
enum class Clock { Shot, Sequence };
struct Sample {
    std::uint64_t elapsed_us{};
    Clock clock{Clock::Shot};
};
struct PlanSprite {
    std::vector<sprite::FrameId> frames; // one existing ID per row, in playback order
    Clock clock{Clock::Shot};
};
using Command = std::variant<Create, SetCell, Hold, Retime, Conform, SetWidthCue,
                             Undo, Redo, Inspect, Timing, Gaps, References, Sample, PlanSprite>;
[[nodiscard]] std::string_view operation_id(const Command& command) noexcept;
[[nodiscard]] std::string_view operations_json() noexcept; // embedded offline catalog

struct Reference {
    Frame frame{};
    DrawingId drawing{};
    std::int64_t dx_px{}, dy_px{}; // translation of the reference overlay
    bool operator==(const Reference&) const = default;
};
struct Guides {
    Reference left{}, right{};
    std::optional<WidthCue> cue{};
    bool operator==(const Guides&) const = default;
};
struct View {
    Frame local{}, sequence{};
    Slot slot{};
    bool operator==(const View&) const = default;
};
struct Run {
    Frame first{}, count{}; // switch frame and exposure length, both in local frames
    Kind kind{};            // kind of the anchor, or Missing/Blank for an empty row
    DrawingId drawing{};
    Frame source{};
    bool operator==(const Run&) const = default;
};
struct SpritePlan {
    std::uint64_t start_ms{};
    std::vector<sprite::Exposure> times;
    std::vector<sprite::Hold> holds;
    std::vector<sprite::FrameId> missing, blank;
};
using Value = std::variant<std::monostate, State, std::vector<Run>, std::vector<Frame>,
                           Guides, View, SpritePlan>;

enum class Error {
    Ok, Unsupported, InvalidTarget, Stale, Denied, Busy, Locked, NoSheet, AlreadyExists,
    InvalidRange, InvalidRate, InvalidDrawing, InvalidCell, Protected, InvalidInterval,
    InvalidTiming, InvalidGuide, InvalidBinding, NoHistory, Limit
};
[[nodiscard]] std::string_view error_id(Error error) noexcept;

enum class Access { Read, Edit };
// Supplied by the host at execution, never derived from the command payload.
struct Context {
    Target live{};
    Origin origin{};
    Access access{Access::Read};
    bool drawing{}, locked{};
};
struct Request {
    Target expected{}; // committed ink document revision
    ShotId shot{};
    std::uint64_t revision{}; // independent exposure revision, including undo/redo
    Command command{};
    std::uint32_t version{1};
};
struct Reply {
    Error error{};
    std::uint64_t revision{};
    std::size_t undo{}, redo{};
    bool changed{};
    Value value{};
};

// One writer per (document, layer, shot). No pixels or borrowed caller data.
class Sheet {
public:
    static constexpr Frame max_rows = sprite::Document::max_frames;
    static constexpr std::size_t max_history = sprite::Document::max_history;
    Sheet(std::uint64_t document, LayerId layer, ShotId shot);
    Sheet(const Sheet&) = delete;
    Sheet& operator=(const Sheet&) = delete;
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }
    [[nodiscard]] Reply invoke(const Context& context, const Request& request);

private:
    const std::uint64_t document_;
    const LayerId layer_;
    const ShotId shot_;
    std::uint64_t revision_{};
    State current_; // empty until Create
    std::list<State> undo_, redo_;
};

} // namespace slopigment::studio::exposure
