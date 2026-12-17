// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/core/module.hpp"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace slopigment::studio::aiink {

struct Limits {
    static constexpr std::size_t commands = 256, points = 4096, layers = 8;
    static constexpr std::size_t comment_bytes = 1024, text_bytes = 16384;
    static constexpr std::size_t tiles = 2048; // ink and correction surfaces together
    static constexpr std::size_t wire_bytes = 256 * 1024;
    static constexpr std::size_t stamps = core::Proposal::max_dabs;
    static constexpr std::size_t steps = commands + points;
    static constexpr int preview_side = 128;
    static constexpr int radius = 128;
    static constexpr int region_pixels = core::Proposal::max_region_pixels;
    static constexpr std::uint64_t work_pixels = core::Proposal::max_pixels;
};

// The host fixes the scope independently of the returned commands.
enum class Access { None, Draw, Correct, DrawAndCorrect };
struct Scope {
    std::uint64_t request{};
    Target target{};
    Access access{};
    std::optional<Bounds> region{}; // half-open, default to the selected layer
};

struct Point {
    int x{}, y{};          // document pixels
    int pressure{65535};   // 0 breaks interpolation
};
// A calibrated, synthetic contact in document pixels. Null pressure is a
// missing observation. End/Cancel carry only a pointer (no final stamp).
struct PenSample {
    Event event{};
    std::uint32_t pointer{};
    int x{}, y{};
    std::optional<int> pressure{};
    bool operator==(const PenSample&) const = default;
};
enum class Tool { None, Brush, Eraser, Red, Stamp };
struct Line {
    Tool tool{};
    int radius{1}, spacing{}; // zero spacing uses the core default
    std::vector<Point> points;
    // Use either legacy points or one explicit Begin..End/Cancel contact.
    // Stamp uses positive points only, spacing 0, with no interpolation.
    std::vector<PenSample> samples{};
};
// Slot 1 is initially selected. A new slot is appended and selected.
// Slots belong only to this proposal. They are never document layer IDs.
struct NewLayer {};
struct SelectLayer { int slot{}; };
struct Visibility { bool visible{}; }; // current slot
struct Opacity { int value{}; };        // current slot, 0..65535
struct Comment {
    int x{}, y{};
    std::string text; // plain UTF-8, anchored at a document pixel
    bool operator==(const Comment&) const = default;
};
using Command = std::variant<std::monostate, Line, NewLayer, SelectLayer,
                             Visibility, Opacity, Comment>;
struct Program {
    std::uint64_t request{};
    Target target{};
    std::vector<Command> commands;
};

// Both directions check the whole batch against the host's live permission.
// On failure the output is unchanged. The wire never grants authorizations.
inline constexpr int format_version = 1;
enum class Status {
    Ready, Busy, Stale, Invalid, UnsupportedVersion, Unsupported, Limit,
    Denied, OutOfOrder, Cancelled, HistoryLimit
};
[[nodiscard]] Status serialize(const core::Document&, const Scope&, const Program&, std::string&);
[[nodiscard]] Status deserialize(const core::Document&, const Scope&, std::string_view, Program&);

struct Display {
    bool ink{true}, red{true}, comments{true};
};
struct Rgb16 {
    std::uint16_t r{}, g{}, b{};
    bool operator==(const Rgb16&) const = default;
};
struct Comparison {
    std::uint16_t original{}, ink_alpha{}, red_alpha{};
    Rgb16 shown{};
    bool operator==(const Comparison&) const = default;
};

class Preview {
public:
    [[nodiscard]] const Scope& scope() const { return scope_; }
    [[nodiscard]] const LayerModel& layers() const { return layers_; }
    [[nodiscard]] const Canvas& corrections() const { return red_; }
    [[nodiscard]] Bounds damage() const { return damage_; }
    [[nodiscard]] std::span<const Comment> comments(Display display = {}) const;
    // Original gray comes from the host's local view. The proposal itself
    // never needs a copy of the manuscript, including unselected layers.
    [[nodiscard]] std::optional<Comparison> compare(int x, int y, std::uint16_t original,
                                                     Display display = {}) const;

private:
    friend class Interpreter;
    Preview(const Scope& scope, int width, int height);
    Scope scope_;
    LayerModel layers_;
    Canvas red_;
    Bounds damage_{};
    std::vector<Comment> comments_;
};

enum class Phase { Idle, Running, Paused, Complete, Cancelled };

// One request per interpreter, serialized on the document writer. No callbacks
// or I/O. A step consumes one point or one non-drawing command.
class Interpreter {
public:
    [[nodiscard]] Verdict start(const core::Document&, const Scope&, const Program&);
    [[nodiscard]] Verdict advance(const core::Document&, std::size_t steps = 1);
    [[nodiscard]] bool pause();
    [[nodiscard]] Verdict resume(const core::Document&);
    void cancel();
    // Restart from empty surfaces after completion. A shorter first batch
    // lets an interactive host continue with advance() between pen events.
    [[nodiscard]] Verdict replay(const core::Document&, std::size_t steps = Limits::commands + Limits::points);

    [[nodiscard]] Phase phase() const { return phase_; }
    [[nodiscard]] std::size_t completed_commands() const { return command_; }
    // Borrowed until replay, cancellation or destruction. Recheck on each
    // host turn. Incomplete and obsolete surfaces are never returned.
    [[nodiscard]] const Preview* preview(const core::Document&) const;
    [[nodiscard]] std::optional<Comparison> compare(const core::Document&, int x, int y,
                                                     Display display = {}) const;
    [[nodiscard]] const Program* recording() const;

private:
    friend class Exchange;
    Phase phase_{Phase::Idle};
    std::optional<Program> program_;
    std::optional<Preview> work_;
    std::optional<Stroke> stroke_; // holds a reference into work_
    std::size_t command_{}, point_{};

    [[nodiscard]] Verdict check(const core::Document&) const;
    void initialize(const core::Document&, const Scope&, Program);
    [[nodiscard]] Verdict restart(const core::Document&);
    void step();
};

// A host owns one Exchange per unique request on the document writer.
// Use the returned key for the next mutation. Re-sending a consumed key
// cannot advance a batch twice or affect a later comparison.
struct Key {
    std::uint64_t request{}, sequence{};
    bool operator==(const Key&) const = default;
};
enum class Signal { Continue, Pause, Manual, Cancel };
using Poll = std::function<Signal()>; // Inspect pending host events only.
struct Progress {
    Key key{};
    Target target{};
    Phase phase{};
    Signal stopped_by{};
    std::size_t completed_commands{}, commands{}, completed_steps{}, steps{};
    bool applied{}, stamp_only{}, reviewed{};
    Verdict readiness{}; // current check of the original target
};
struct Thumbnail {
    Bounds region{}; // sampled at cell centres, limited to the authorized region
    Bounds damage{};
    int width{}, height{};
    std::vector<Comparison> pixels; // row-major
    std::vector<Comment> comments;
};

// IDs and examples for the embedded documentation host. Batch items and
// request controls are deliberately separate operations.
enum class Operation {
    Line, Samples, Stamps, NewLayer, SelectLayer, Visibility, Opacity, Comment,
    Submit, Advance, Pause, Resume, Cancel, Replay, Progress, Preview, Accept
};
struct Parameter {
    std::string_view name, type;
    std::uint64_t minimum, maximum; // inclusive value or length, depending on unit
    std::string_view unit, default_json{}; // empty default means required
};
struct SampleFormat {
    std::string_view type, tag; // tag precedes the fields when nonempty
    std::span<const Parameter> fields;
};
enum class Permission { Scope, Draw, Correct, ByTool, Approve };
struct Definition {
    static constexpr int version = format_version;
    Operation operation;
    std::string_view id, purpose_ja;
    std::span<const Parameter> arguments;
    std::string_view result, example;
    Permission permission{Permission::Scope};
    [[nodiscard]] constexpr bool batch_item() const { return operation < Operation::Submit; }
};
struct Outcome {
    Status status;
    std::string_view id;
    bool retryable; // after following recovery_ja, never blind retransmission
    std::string_view recovery_ja;
};
struct InputSupport {
    std::string_view field;
    bool accepted, recorded, replayed, affects_pixels;
};
[[nodiscard]] std::span<const Definition> operations();
[[nodiscard]] std::span<const SampleFormat> sample_formats();
[[nodiscard]] std::span<const Outcome> outcomes();
[[nodiscard]] std::span<const InputSupport> input_support();

struct Reply {
    Status status{};
    Progress progress{};
    std::optional<Thumbnail> thumbnail{};
    std::optional<core::Result> edit{};
};

class Exchange {
public:
    // The document must outlive this object. Submission never writes to it.
    Exchange(const core::Document& doc, Scope scope) : doc_(doc), scope_(scope) {}
    Exchange(core::Document&&, Scope) = delete;
    // Shared host entry. Arguments are the JSON tuples in operations().
    // Pass a writable document ONLY for a separately authorized Accept.
    [[nodiscard]] Reply dispatch(std::string_view id, int version, std::string_view arguments,
                                 core::Document* approved = nullptr, const Poll& = {});
    [[nodiscard]] Status submit(std::string_view wire);
    [[nodiscard]] Progress progress() const;
    // Steps are points, contact events or non-drawing commands. Only Advance
    // and Replay take a step count. The default processes one unit.
    [[nodiscard]] Status control(Key, Operation, std::size_t steps = 1, const Poll& = {});
    // The local host calls this when routing Begin, even at zero pressure.
    // It invalidates old controls and any earlier comparison without waiting.
    void preempt();
    // Acquiring a completed stamp comparison issues the key for acceptance.
    // Read progress() again after viewing. The document is never changed.
    [[nodiscard]] const Preview* preview();
    [[nodiscard]] const Program* recording() const { return player_.recording(); }
    [[nodiscard]] Status thumbnail(Thumbnail&, int side = 64, Display = {});
    // Separate, explicitly authorized write. Only hard stamps on one proposal
    // layer can be handed to the current core without changing any pixels.
    [[nodiscard]] core::Result accept(core::Document&, Key);

private:
    const core::Document& doc_;
    const Scope scope_;
    Interpreter player_;
    std::uint64_t sequence_{};
    std::size_t done_{}, total_{}, commands_{};
    Signal stopped_{};
    bool executing_{}, applied_{}, stamp_only_{}, reviewed_{};

    [[nodiscard]] Key current_key() const { return {scope_.request, sequence_}; }
    void reviewed(bool);
    [[nodiscard]] Status run(std::size_t, const Poll&);
};

} // namespace slopigment::studio::aiink
