// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/contract.hpp"
#include "modules/core/module.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace slopigment::studio::aiedit {

struct Rgba8 {
    std::uint8_t r{}, g{}, b{}, a{};
    bool operator==(const Rgba8&) const = default;
};
static_assert(sizeof(Rgba8) == 4);

// Straight RGBA, top down, tightly packed. Alpha zero can still carry RGB.
struct ImageView {
    int width{}, height{};
    std::span<const Rgba8> pixels;
};

struct LayerView {
    LayerInfo info{};
    ImageView image{};
    bool locked{};
};

struct Selection {
    std::optional<Bounds> region; // half-open, absent means the whole layer
    // One byte per region pixel. Absent means full coverage, not an empty mask.
    std::optional<std::span<const std::uint8_t>> mask;
};

using RequestId = std::uint64_t;

// Detached input for the approved rectangle. Zero coverage conceals the pixel.
struct Request {
    RequestId id{};
    Target target{};
    Bounds region{};
    std::vector<Rgba8> pixels;
    std::vector<std::uint8_t> mask; // empty only for an unmasked operation
};

struct Diff {
    Bounds bounds{}; // tight document-space extent of actual changes
    std::size_t selected{}, changed{}, removed{}; // removed counts positive to zero alpha
};

struct Review {
    RequestId id{};
    Target target{};
    std::uint64_t serial{};
    bool operator==(const Review&) const = default;
};

struct Comparison {
    Review review;
    ImageView original, proposed;
    Diff diff;
    // Whole-layer magnitude, largest absolute channel difference including alpha.
    std::span<const std::uint8_t> difference;
};

// A replacement hides the selected layer. An asset is placed on a new
// transparent plane, at full layer opacity, leaving the selected layer visible.
enum class Placement { Replace, Asset };

struct Audit {
    Diff inside{};
    std::size_t unchanged{}, boundary_changed{}, outside_changed{};
};

// Independent measurement, also usable on a reference image. A change is
// strictly greater than threshold in at least one straight RGBA channel.
[[nodiscard]] std::optional<Audit> measure(ImageView before, ImageView after,
                                           Selection selection, std::uint8_t threshold = 0);

using RegionId = std::uint32_t; // first changed pixel's row-major index + 1
struct Region {
    RegionId id{};
    Bounds bounds{};
    std::size_t changed{}, removed{};
};
struct RegionReview {
    Review review{};
    Diff diff{}; // selected remains the original consent count
};
struct Preview {
    int width{}, height{};
    std::vector<Rgba8> original, proposed;
    std::vector<std::uint8_t> difference;
};
struct RowBand {
    int top{}, bottom{}; // half-open document rows
};
struct Progress {
    RequestId id{};
    Target target{};
    Placement placement{};
    Bounds region{};
    int rows_received{}, document_rows{}; // crop rows received, layer rows built
    bool reviewed{};
    std::uint64_t reserved_bytes{}; // current preview and exchange allowance
};

// Optional one-frame binding. The host owns the live value and increments
// epoch on relevant edits, including restoring an old value on its timeline.
struct Cel {
    std::uint64_t id{}, revision{};
    bool operator==(const Cel&) const = default;
};
struct Keyframe {
    std::uint64_t cut{};
    int frame{};
    Cel cel{};
    bool operator==(const Keyframe&) const = default;
};
enum class FrameRole { Unknown, Inbetween, Key, Hold, Manual };
struct Inbetween {
    Target base{};
    std::uint64_t cut{}, epoch{};
    Keyframe left{}, right{};
    int frame{};
    Cel cell{};
    FrameRole role{};
    bool locked{};
    bool operator==(const Inbetween&) const = default;
};

struct Limits {
    // These defaults are ceilings. History counts result planes and
    // corrections in both directions. Preview includes the proposal,
    // difference and mask.
    std::size_t max_pixels{4096u * 4096u};
    std::size_t max_preview_bytes{96u * 1024u * 1024u};
    core::HistoryLimits history{};
    std::uint64_t max_working_bytes{512u * 1024u * 1024u};
};

// Single-writer RGBA working copy. Layers are ordered bottom to top, without
// paper. The optional monochrome source must outlive this document. It is
// checked again on every write and is never modified. Views are borrowed
// until the next mutating call. Input and reply buffers are never retained.
class Document {
public:
    Document(Target selected, std::span<const LayerView> layers, Limits limits = {});
    Document(Target selected, ImageView image, Limits limits = {});
    Document(const core::Document& source, Target expected, Limits limits = {});
    Document(const core::Document&&, Target, Limits = {}) = delete;
    // As with source, live must outlive this isolated working copy.
    Document(const Inbetween& live, Target expected, ImageView image, Limits limits = {});
    Document(const Inbetween&&, Target, ImageView, Limits = {}) = delete;
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    [[nodiscard]] Target target() const noexcept { return target_; }
    // The immutable binding at construction. check() also consults the live
    // host value, even if the working layer now has a different revision.
    [[nodiscard]] std::optional<Inbetween> frame_binding() const noexcept {
        if (live_frame_) return frame_;
        return {};
    }
    [[nodiscard]] std::size_t layer_count() const noexcept { return layers_.size(); }
    [[nodiscard]] LayerView layer_at(std::size_t index) const;
    [[nodiscard]] std::size_t undo_depth() const noexcept { return cursor_; }
    [[nodiscard]] std::size_t redo_depth() const noexcept { return history_.size() - cursor_; }
    [[nodiscard]] std::size_t history_bytes() const noexcept;
    [[nodiscard]] Limits limits() const noexcept { return limits_; }
    // Before a request, including reserved slots and both halves of history.
    [[nodiscard]] std::uint64_t storage_bytes() const noexcept { return base_bytes_ + history_bytes(); }
    [[nodiscard]] Verdict check(Target expected) const;

    // Notify every contact, even a dry or subsequently cancelled one.
    void set_drawing(bool active) noexcept;
    [[nodiscard]] Verdict set_locked(Target expected, bool locked);
    [[nodiscard]] Verdict select_layer(Target expected, LayerId layer);
    // Notify a change to the host's selection/mask even without a layer switch.
    [[nodiscard]] Verdict selection_changed(Target expected);

    // One pending request. A reply must be exactly the approved crop.
    // compare issues a new review each time. Accept only the latest one.
    // Replacement inserts directly above the source and hides it. Selection
    // stays on the source until the host explicitly selects a visible layer.
    [[nodiscard]] std::optional<Request> prepare(Target expected, Selection selection = {});
    // Placement needs no source export. The supplied image fills the approved
    // rectangle exactly. Transparent padding outside it is owned by the layer.
    [[nodiscard]] std::optional<RequestId> prepare_asset(Target expected, Selection selection);
    [[nodiscard]] std::optional<Progress> progress() const;
    [[nodiscard]] Verdict receive(RequestId id, Target expected, ImageView reply);
    // Strictly consecutive, full crop-width rows. Offset is crop-relative.
    [[nodiscard]] Verdict receive_rows(RequestId id, Target expected, int offset, ImageView rows);
    // Bound the copy cost even for tiny crops. Supply only the intersection
    // with the crop, or ImageView{} if this band is entirely outside it.
    [[nodiscard]] Verdict receive_band(RequestId id, Target expected, RowBand band, ImageView rows);
    [[nodiscard]] std::optional<Comparison> compare(RequestId id);
    [[nodiscard]] bool reviewed(Review review) const;
    // Only actual changes connect, by shared edges. A subset has its own
    // review token. Recompare to restore the complete candidate.
    static constexpr std::size_t max_regions = 4096;
    [[nodiscard]] std::optional<std::vector<Region>> regions(Review review) const;
    [[nodiscard]] std::optional<RegionReview> choose_regions(
        Review review, std::span<const RegionId> ids);
    [[nodiscard]] std::optional<Preview> preview(Review review, Bounds crop, int stride = 1) const;
    // Owned, box-filtered view for a restricted reader. Clip to both the
    // original consent and the separately granted read scope before filtering.
    // Assets use a clear background and never expose the underlying layer.
    [[nodiscard]] std::optional<Preview> scoped_preview(
        Review review, Selection allowed, Bounds crop, int stride = 1) const;
    [[nodiscard]] bool cancel(RequestId id) noexcept;
    [[nodiscard]] bool reject(RequestId id) noexcept;
    [[nodiscard]] core::Result accept(Review review);
    // A separately authorized manual patch on an accepted layer. Requires
    // explicit bounds and an exact crop. Only previously adopted changes
    // on that result layer are writable. Never writes to an input layer.
    [[nodiscard]] core::Result correct(Target expected, Selection selection, ImageView patch);
    [[nodiscard]] core::Result undo(Target expected);
    [[nodiscard]] core::Result redo(Target expected);

private:
    struct Layer {
        LayerInfo info{};
        std::vector<Rgba8> pixels;
        bool locked{};
        std::optional<std::size_t> accepted_at{};
    };
    enum class Edit { Replace, Asset, Correction };
    struct Step {
        std::size_t source{};
        Bounds damage{};
        Layer removed; // undone layer, or alternate pixels for a correction
        Edit edit{};
        std::vector<std::uint32_t> indices; // sparse patch, empty for a dense rectangle
        std::size_t adoption{}; // correction's owning acceptance, stable across fresh layer IDs
        bool solid{}; // every point of the accepted damage rectangle changed
        [[nodiscard]] std::size_t bytes(std::size_t plane) const noexcept;
    };
    struct Pending {
        RequestId id{};
        Target target{};
        Bounds region{};
        // Coverage during receipt. After receipt, nonzero still means
        // authorized and the same buffer can mark a region decision.
        std::vector<std::uint8_t> mask;
        std::vector<Rgba8> proposed;
        std::vector<std::uint8_t> difference;
        Diff diff{};
        mutable Review review{}; // observing a live pen contact revokes confirmation
        Placement placement{};
        int built{};
        std::uint64_t reservation{};
        std::vector<std::uint8_t> chosen; // within diff.bounds for unmasked subsets
        Diff reviewed_diff{};
    };

    Target target_;
    Limits limits_;
    std::uint64_t base_bytes_{};
    int width_{}, height_{};
    LayerId last_layer_{};
    bool drawing_{};
    const core::Document* source_{};
    Target source_target_{};
    const Inbetween* live_frame_{};
    Inbetween frame_{};
    mutable bool frame_invalidated_{};
    std::vector<Layer> layers_;
    std::vector<Step> history_;
    std::size_t cursor_{};
    std::optional<Pending> pending_;

    void initialize(int width, int height, std::size_t count);
    [[nodiscard]] std::size_t index_of(LayerId id) const noexcept;
    [[nodiscard]] Verdict idle(Target expected) const;
    [[nodiscard]] std::size_t plane_bytes() const noexcept;
    [[nodiscard]] std::uint64_t reserved_bytes() const noexcept;
    [[nodiscard]] bool can_advance(std::size_t undo, LayerId selected,
                                   std::optional<bool> lock = {}) const noexcept;
    [[nodiscard]] bool fits_history(std::size_t bytes) const noexcept;
    [[nodiscard]] std::optional<Pending> begin(Target expected, Selection, Placement) const;
    [[nodiscard]] std::optional<Preview> preview_buffer(Review, Bounds crop, int stride) const;
    [[nodiscard]] bool included(int x, int y) const noexcept;
    [[nodiscard]] bool adopted_pixel(std::size_t layer, int x, int y) const noexcept;
    struct Regions {
        std::vector<Region> list;
        std::vector<std::uint8_t> selected;
        Diff diff{};
    };
    [[nodiscard]] std::optional<Regions> partition(std::span<const RegionId> ids) const;
    void invalidate_review() const noexcept;
    void insert(const Step& step, Layer&& layer);
    void swap_correction(Step& step) noexcept;
};

// Typed application boundary. Only the host supplies Authority. A transport
// must not construct it from an untrusted command or publish borrowed views.
namespace op {
struct State {};
struct Layer { std::size_t index{}; };
struct Prepare { Selection selection{}; };
struct Asset { Selection selection{}; };
struct Receive {
    RequestId id{};
    ImageView image{};
    std::optional<int> row{};
    std::optional<RowBand> band{}; // exclusive with row, both absent means complete
};
struct Compare { RequestId id{}; };
struct Regions { Review review{}; };
struct Choose { Review review{}; std::span<const RegionId> ids; };
struct Preview { Review review{}; Bounds crop{}; int stride{1}; };
struct ScopedPreview { Review review{}; Bounds crop{}; int stride{1}; };
struct Measure { ImageView before{}, after{}; Selection selection{}; std::uint8_t threshold{}; };
struct Cancel { RequestId id{}; };
struct Reject { RequestId id{}; std::optional<std::uint64_t> serial{}; };
struct Accept { Review review{}; };
struct Correct { Selection selection{}; ImageView patch{}; };
struct Undo {};
struct Redo {};
struct Select { LayerId layer{}; };
struct Lock { bool locked{}; };
struct SelectionChanged {};
struct Drawing { bool active{}; };
} // namespace op

using Arguments = std::variant<op::State, op::Layer, op::Prepare, op::Asset, op::Receive,
    op::Compare, op::Regions, op::Choose, op::Preview, op::Measure, op::Cancel, op::Reject,
    op::Accept, op::Correct, op::Undo, op::Redo, op::Select, op::Lock, op::SelectionChanged, op::Drawing,
    op::ScopedPreview>;
struct Command {
    std::string_view id;
    unsigned version{};
    Target target{};
    Arguments arguments{};
    std::optional<Inbetween> frame{}; // mandatory exactly for a frame-bound document
};
enum class Access { None, Read, ExportCrop, Place, Receive, Review, Discard, Accept, Correct, History, Host,
                    ScopedPreview };
struct Authority {
    Target target{};
    Access access{};
    std::optional<Selection> scope{}; // explicitly authorized selection, even for a full layer
    RequestId request{};
    std::uint64_t serial{}; // nonzero also restricts discard to this review
    std::optional<Inbetween> frame{};
    std::string_view operation{}; // optional further restriction within an access class
};
struct State {
    Target target{};
    Verdict readiness{};
    std::size_t layers{}, undo{}, redo{}, history_bytes{};
    std::uint64_t storage_bytes{};
    std::optional<Progress> pending{};
    Limits limits{};
    std::optional<Inbetween> frame{};
    int width{}, height{};
};
using Output = std::variant<std::monostate, State, LayerView, Request, RequestId, Comparison,
    std::vector<Region>, RegionReview, Preview, Audit, core::Result>;
enum class Error {
    None, UnknownOperation, UnsupportedVersion, WrongArguments, Denied, Busy, Stale,
    Invalid, HistoryLimit, Allocation
};
struct Outcome {
    Verdict verdict{Verdict::Invalid};
    Error error{Error::Invalid};
    Output output{};
    Target current{};   // successful calls return the new binding, including after Undo
    LayerId inserted{}; // nonzero only for an added layer, including Redo
};

// Empty default_value means required. Coordinates are top-left document px,
// rectangles half-open. Every command also requires the exact target triple.
struct Field {
    std::string_view name, type, unit;
    std::uint64_t min{}, max{};
    std::string_view default_value{};
    std::size_t min_items{}, max_items{}; // nonzero max_items for arrays
};
struct Schema {
    std::string_view name;
    std::span<const Field> fields;
};
enum class Effect { Inspect, Prepare, Receive, Review, Discard, Commit, Undo, Redo, Revision, Contact };
enum class Retry { Read, CheckPending, ResumeRows, Recompare, CheckRevision, Host };
enum class RevisionChange { None, Always, IfChanged };
struct Rules {
    bool needs_scope{}, needs_request{}, needs_review{};
    RevisionChange revision{};
    Retry retry{};
    std::string_view reverse_id{}; // empty for a read or an irreversible notification
};
struct Operation {
    std::string_view id, purpose_ja;
    Access access;
    Effect effect;
    std::span<const Field> inputs;
    std::string_view result_type;
    Arguments sample;
    unsigned version{1};
    std::string_view conditions_ja{};
    [[nodiscard]] Rules rules() const noexcept;
    // Examples use a two-pixel fixture. Bind live handles during replay.
    [[nodiscard]] Command example(Target target, RequestId request = {}, Review review = {}) const;
};
// A minimal offline fixture. Move RequestId and Review results into example()
// for following commands. No transport, device or provider is required.
struct ReplayExample {
    Target target{};
    ImageView image{};
    std::span<const std::string_view> steps;
};
[[nodiscard]] ReplayExample example_replay() noexcept;
[[nodiscard]] std::span<const Operation> operations() noexcept;
// Structured fields referenced by Operation::inputs, result_type and the
// common Target. Scalars and enums are the corresponding public C++ types.
[[nodiscard]] std::span<const Schema> schemas() noexcept;
[[nodiscard]] Outcome execute(Document& doc, const Authority& granted, const Command& command);
[[nodiscard]] std::string_view recovery_ja(Error error) noexcept;
} // namespace slopigment::studio::aiedit
