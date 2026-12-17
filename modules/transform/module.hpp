// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/contract.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace slopigment::studio::transform {

struct Point {
    double x{}, y{};
    bool operator==(const Point&) const = default;
};

struct Pixel {
    int x{}, y{};
    bool operator==(const Pixel&) const = default;
};

// Source to document, in pixel-edge coordinates. Rows are (xx, xy, tx)
// and (yx, yy, ty). Reflections are represented by the linear part.
struct Affine {
    double xx{1}, xy{}, yx{}, yy{1}, tx{}, ty{};
    [[nodiscard]] Point map(Point source) const noexcept;
    [[nodiscard]] std::optional<Affine> inverse() const noexcept;
    bool operator==(const Affine&) const = default;
};

struct Placement {
    Bounds source{}; // Original, half-open. Never replaced by the projected box.
    Affine transform{};
};

struct View {
    double zoom{1}, dpi{96}; // Zoom 1/32768..32768, DPI 48..768.
    Point origin_px{}; // Physical position of document (0,0).
    double uncertainty_px{}; // Optional minimum resolvable pitch, physical px.
};

// Names stay attached to source edges, even when the selection is mirrored.
enum class Handle {
    TopLeft, TopRight, BottomRight, BottomLeft, Top, Right, Bottom, Left, Rotate, Move
};

struct Grip {
    Handle handle;
    Point device;
};

// Prepared once per placement/view. With the default view, device coordinates
// are document coordinates. Pass physical pixel centres for raster lookups.
class Mapping {
public:
    // Empty for invalid, singular or insufficiently resolved projections.
    [[nodiscard]] static std::optional<Mapping> make(Placement placement, View view = {}) noexcept;
    [[nodiscard]] Point to_device(Point source) const noexcept { return forward_.map(source); }
    // Continuous inverse inside the original half-open rectangle.
    [[nodiscard]] std::optional<Point> source_at(Point device) const noexcept;
    // A nonzero alpha in the optional original-space mask selects the cell.
    // The mask is borrowed only for this call.
    [[nodiscard]] std::optional<Pixel> pixel_at(Point device, const Canvas* mask = nullptr) const;
    [[nodiscard]] std::array<Grip, 10> handles() const noexcept;
    [[nodiscard]] double radius_px() const noexcept { return radius_; }
    [[nodiscard]] std::optional<Handle> grip_at(Point device) const noexcept;
    // Grips take priority. Elsewhere only selected cells initiate a move.
    [[nodiscard]] std::optional<Handle> hit_test(Point device, const Canvas* mask = nullptr) const;

private:
    Mapping(Bounds source, Affine forward, Affine back, double radius) noexcept
        : source_(source), forward_(forward), back_(back), radius_(radius) {}
    [[nodiscard]] Point unproject(Point device) const noexcept;
    Bounds source_;
    Affine forward_, back_;
    double radius_;
};

// One reversible metadata edit for the caller's history. No pixel ownership.
struct Edit {
    Target target;
    Placement before, after;
};

struct CommitResult {
    Verdict verdict;
    std::optional<Edit> edit; // Ready with no edit for an unchanged placement.
};

// One explicit edit can contain several drags. Single writer. The host keeps
// the view fixed for each drag and supplies the live state at commit.
class Session {
public:
    // Throws invalid_argument for a missing target or unusable initial placement.
    Session(Target target, Placement initial);
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    [[nodiscard]] bool open() const noexcept { return open_; }
    [[nodiscard]] bool dragging() const noexcept { return drag_.has_value(); }
    [[nodiscard]] bool owns_drag(std::uint32_t pointer) const noexcept {
        return drag_ && drag_->pointer == pointer;
    }
    // Empty during an unresolved drag (e.g. zero width). Cancel restores the
    // initial placement. Successful commit leaves the final placement visible.
    [[nodiscard]] std::optional<Placement> preview() const noexcept { return preview_; }
    [[nodiscard]] std::optional<Handle> begin_drag(std::uint32_t pointer, Point device,
                                                   View view = {}, const Canvas* mask = nullptr);
    // A rejected sample from the owner suppresses preview until recovery.
    // Foreign pointers are ignored. Releasing at an invalid position cancels.
    [[nodiscard]] bool update_drag(std::uint32_t pointer, Point device) noexcept;
    [[nodiscard]] bool end_drag(std::uint32_t pointer, Point device) noexcept;
    // Absolute source-to-document transform. No simulated input or view scaling.
    [[nodiscard]] bool set_transform(Affine transform) noexcept;
    [[nodiscard]] bool cancel() noexcept;
    [[nodiscard]] CommitResult commit(Target live, bool drawing, bool locked) noexcept;

private:
    struct Drag {
        std::uint32_t pointer;
        Handle handle;
        Point press;
        View view;
        Affine start;
    };
    Target target_;
    Placement initial_;
    std::optional<Placement> preview_;
    std::optional<Drag> drag_;
    bool open_{true};
};

// The host owns the document and serializes access. A token protects both
// the committed revision and the in-progress edit against replay.
struct Token {
    Target target;
    std::uint64_t sequence{};
    bool operator==(const Token&) const = default;
};

struct Live {
    Target target;
    bool drawing{}, locked{};
    std::optional<Bounds> viewport{}; // Optional further clip for dirty bounds.
};

struct State {
    Token token;
    Bounds page;
    Placement committed;
    std::optional<Placement> preview;
    std::optional<Origin> owner;
    bool dragging{};
    std::size_t undo_count{}, redo_count{}, tile_count{}; // Tiles include history.
};

struct Begin {};
struct FillMask { Bounds source; int gray; }; // Replace, 0 hides, 65535 reveals.
struct WriteMask { Bounds source; std::span<const std::uint16_t> samples; }; // Row-major patch.
struct SetTransform { Affine transform; };
struct BeginDrag { std::uint32_t pointer; Point device; View view{}; };
struct UpdateDrag { std::uint32_t pointer; Point device; };
struct EndDrag { std::uint32_t pointer; Point device; };
struct Commit {};
struct Cancel {};
struct Undo {};
struct Redo {};
// Same document/layer only. Recovers a lost response even with an old
// revision/sequence, provided the host still supplies the current live target.
struct Inspect {};
struct Preview {
    Bounds clip;
    int step{1}; // Sample every step pixels starting at the clipped top left.
    bool original{}; // Read the source mask and masked ink without placement.
};
struct Compare {
    Bounds region; // In-document, row-major, both spans exactly cover region.
    std::span<const std::uint16_t> before, after;
    int threshold{}; // Absolute differences strictly above this are counted.
};
using Command = std::variant<Begin, FillMask, WriteMask, SetTransform, BeginDrag, UpdateDrag,
                             EndDrag, Commit, Cancel, Undo, Redo, Preview, Compare, Inspect>;

enum class Status {
    Ok, Invalid, Busy, Stale, Locked, Limit, NoHistory, Unresolved, Canceled, Unsupported
};
struct StatusInfo {
    Status status;
    std::string_view id, recovery_ja;
};
[[nodiscard]] std::span<const StatusInfo> statuses() noexcept;
struct PreviewPixel {
    std::uint16_t mask{}, alpha{}; // Separate selection and masked layer alpha.
    [[nodiscard]] std::uint16_t over(std::uint16_t background) const noexcept;
    bool operator==(const PreviewPixel&) const = default;
};
struct Difference {
    std::size_t selected{}, changed_inside{}, changed_outside{};
    bool operator==(const Difference&) const = default;
};
struct Reply {
    Status status{};
    Bounds dirty{}; // Conservative, half-open, in document pixels.
    std::optional<Handle> handle{};
    Bounds region{}; // Clipped preview or comparison area.
    std::vector<PreviewPixel> pixels{}; // Row-major, transparent outside selection.
    Difference difference{};
    std::optional<State> state{}; // Accepted requests, including suppressed or canceled drags.
};

// Indexed by Command::index(). The same policies drive dispatch. Examples
// use an 8x8 document with an identity placement over the whole document.
enum class Phase { Start, Editing, Dragging, Finish, Discard, History, Read };
enum class Output { Damage, Grip, Raster, Counts, State };
struct Field {
    std::string_view name, type, unit;
    double minimum, maximum;
    std::string_view default_value{}; // Empty means required.
};
struct Operation {
    std::string_view id;
    std::uint32_t version;
    std::string_view purpose_ja;
    Phase phase;
    Output output;
    std::span<const Field> arguments;
    Command example;
};
[[nodiscard]] std::span<const Operation> operations() noexcept;

// One independent selection for one layer. The model must outlive this
// object. Only the mask and placement enter the local history, never ink.
class Selection {
public:
    static constexpr std::size_t max_tiles = 16384; // 128 MiB of mask samples.
    static constexpr std::size_t max_history = 128;
    static constexpr std::size_t max_samples = 4096u * 4096u;

    // Throws invalid_argument on invalid target, source, placement or gray.
    Selection(const LayerModel& model, Target target, Placement initial, int gray = 65535);
    Selection(const LayerModel&&, Target, Placement, int = 65535) = delete;
    ~Selection();
    Selection(const Selection&) = delete;
    Selection& operator=(const Selection&) = delete;

    [[nodiscard]] State state() const noexcept;
    // Supply the caller's token separately from the trusted live host state.
    // Use the returned state's token for the next edit.
    [[nodiscard]] Reply execute(Token expected, Origin origin, const Command& command, Live live);
    // For hosts decoding a versioned command. Mismatched ID, version or
    // payload type is rejected before executing anything.
    [[nodiscard]] Reply execute_named(Token expected, Origin origin, std::string_view id,
                                      std::uint32_t version, const Command& command, Live live);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace slopigment::studio::transform
