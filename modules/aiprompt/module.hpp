// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/core/module.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>



namespace slopigment::studio::aiprompt {

using RequestId = std::uint64_t;
enum class Mode { Consult, Redline, PartialEdit, FullRedraw, Collaborate, Generate };
// CodexDirect never invokes image generation. Consult only requests a text reply.
enum class Path { Unselected, CodexDirect, GptImage, ComfyUI };
enum class Usage { Unknown, NoCharge, Quota, Paid };
enum class Scope { SelectedLayer, TextOnly, Rectangle, Mask };

// One offer per (path, id, workflow). The host supplies only available offers
// and public display data. A workflow identifies an approved, versioned preset.
struct Model {
    Path path{};
    std::string id, name;
    Usage usage{};
    bool accepts_images{};
    std::vector<std::string> efforts;
    std::string default_effort, workflow;
    std::string usage_detail{}; // optional host-supplied estimate or limit for this offer
};

struct Catalog {
    std::string destination;
    std::uint64_t revision{}; // nonzero, bound to this connection and its offers
    std::vector<Model> models;
};

struct Context {
    Scope scope = Scope::SelectedLayer;
    Bounds region{}; // half-open, supplied only for Rectangle or Mask
    std::vector<std::uint8_t> mask; // row-major coverage within region, 0 excludes
    std::vector<LayerId> references; // same region and mask as the selected layer
};

struct Options {
    Target target{};
    Mode mode = Mode::Consult;
    Path path = Path::Unselected;
    std::string model, effort, workflow;
    Context context;
};

struct Review {
    RequestId id;
    std::string text;
    Options options; // SelectedLayer has its actual bounds here
    std::string destination, model_name;
    std::uint64_t catalog_revision;
    Usage usage;
    std::string usage_detail;
};

struct Consent {
    bool send{};
    Usage accepted_usage{}; // must match the reviewed offer
};

struct Plane {
    LayerId layer;
    std::vector<std::uint16_t> alpha;
};

struct Request {
    std::shared_ptr<const Review> review;
    std::vector<Plane> planes; // selected first, then references. Empty for TextOnly.
};

struct Selection {
    std::size_t anchor{}, caret{}; // byte offsets in the normalized UTF-8 text
    bool operator==(const Selection&) const = default;
};
enum class Move { Left, Right, Home, End, Up, Down };
enum class Phase { Draft, Reviewing, Approved, Collecting, Running, Paused, Interrupted,
                   Cancelling, Cancelled, Failed, Completed };
enum class Report { Interrupted, StillRunning, Failed, Completed, Stopped };

// One ordered UI/event stream, one outstanding job. No process or transport.
// Pass committed text (including IME commits) with explicit byte lengths.
class PromptEditor {
public:
    static constexpr std::size_t max_text_bytes = 16 * 1024;
    static constexpr std::size_t max_references = 8;
    static constexpr std::size_t max_pixels = 4096 * 4096; // sum over all planes

    PromptEditor() = default;
    PromptEditor(const PromptEditor&) = delete;
    PromptEditor& operator=(const PromptEditor&) = delete;

    [[nodiscard]] std::string_view text() const { return text_; }
    [[nodiscard]] bool has_content() const;
    [[nodiscard]] Selection selection() const { return selection_; }
    [[nodiscard]] bool select(std::size_t anchor, std::size_t caret);
    [[nodiscard]] bool move(Move, bool extend = false);
    [[nodiscard]] bool set_text(std::string_view);
    [[nodiscard]] bool insert(std::string_view); // replaces the selection
    [[nodiscard]] bool backspace();
    [[nodiscard]] bool erase_forward();
    // The host keeps preedit text. Until commit/cancel, the selection is pinned
    // and ordinary key events (including Enter) cannot edit or submit.
    [[nodiscard]] bool composing() const { return composing_; }
    [[nodiscard]] bool begin_composition();
    [[nodiscard]] bool commit_composition(std::string_view);
    [[nodiscard]] bool cancel_composition();

    // A refresh clears selection even if the destination still looks the same.
    // Reconfigure on every change to the target, context or execution options.
    [[nodiscard]] bool set_catalog(const Catalog&);
    [[nodiscard]] const Catalog& catalog() const { return catalog_; }
    [[nodiscard]] bool configure(const Options&);
    [[nodiscard]] const Options& options() const { return options_; }

    // Zero means refused. Only dispatch operations copy pixels, after approval.
    [[nodiscard]] RequestId prepare(const core::Document&);
    [[nodiscard]] std::shared_ptr<const Review> review() const { return review_; }
    // Withdrawing either grant before dispatch invalidates the approved ID.
    [[nodiscard]] bool approve(RequestId, Consent);
    [[nodiscard]] std::shared_ptr<const Request> dispatch(RequestId, const core::Document&);
    // For interactive hosts: do at most pixel_budget samples on this turn.
    // A null result in Collecting for this ID needs another turn. No partial
    // payload is exposed. Both dispatch forms share the same one-shot grant.
    [[nodiscard]] std::shared_ptr<const Request> dispatch_step(
        RequestId, const core::Document&, std::size_t pixel_budget);
    [[nodiscard]] Phase phase() const { return phase_; }
    [[nodiscard]] std::optional<int> percent() const { return percent_; }
    [[nodiscard]] bool progress(RequestId, int percent);
    [[nodiscard]] bool pause(RequestId);
    [[nodiscard]] bool resume(RequestId);
    // Revokes approval immediately. After dispatch, stop this job and report
    // Stopped only once the host has reconciled it. Never retry an unknown job.
    [[nodiscard]] bool cancel(RequestId);
    [[nodiscard]] bool report(RequestId, Target source, Report);
    // Only an unchanged draft can be retried. Always returns to review first.
    [[nodiscard]] RequestId retry(RequestId, const core::Document&);

private:
    std::string text_;
    Selection selection_;
    bool composing_{};
    Catalog catalog_;
    Options options_;
    std::shared_ptr<const Review> review_;
    std::vector<Plane> partial_;
    Phase phase_ = Phase::Draft;
    std::optional<int> percent_;
    bool edited_during_job_{};

    bool replace(std::size_t first, std::size_t last, std::string_view);
    bool erase(bool backward);
    void draft_changed();
    [[nodiscard]] bool matches(RequestId) const;
    [[nodiscard]] bool outstanding() const;
};

// A draft carries intent, never a grant, job ID or image. A mixed offer pairs
// CodexDirect with the selected image path. Two single offers do not imply one.
enum class Intent { Unselected, Existing, Blank };
enum class Medium { Unselected, Illustration, Comic, Animation, PixelArt };
enum class Workflow { Unselected, Direct, Generated, Mixed };
struct DraftRoute {
    Workflow workflow{};
    Path path{}; // for Mixed, the image leg
    bool operator==(const DraftRoute&) const = default;
};

// The host assigns a fresh, nonzero ID whenever the region, mask or ordered
// reference list changes. Capture the target when assembling the offer.
struct ScopeOffer {
    std::uint64_t id{};
    Target target{};
    Context context;
};

struct DraftHost {
    const core::Document* document{}; // optional for a new blank document
    std::span<const ScopeOffer> scopes{};
    std::span<const DraftRoute> routes{};
    bool offer_blank{};
};

struct DraftFields {
    Intent intent{};
    Medium medium{};
    std::optional<Mode> mode; // required; absence must not silently choose Consult
    DraftRoute route{};
    Target target{};         // existing only
    std::uint64_t scope_id{}; // existing only
    int width{}, height{};    // blank only, document pixels
    bool operator==(const DraftFields&) const = default;
};

struct Draft {
    DraftFields fields;
    std::string text; // normalized UTF-8
    Context context;  // owned, ready for Options, TextOnly for blank
};

enum class DraftError {
    Cancelled, NativeFailure, Composing, InvalidText, EmptyText, InvalidMedium,
    InvalidMode, InvalidRoute, Unavailable, InvalidTarget, Stale, Busy,
    InvalidExtent, InvalidScope, Incompatible
};
using DraftResult = std::variant<Draft, DraftError>;

[[nodiscard]] DraftResult validate_draft(const DraftHost&, const DraftFields&,
                                         std::string_view text);
[[nodiscard]] std::string_view draft_message(DraftError);

// Indices are local to one presentation. Medium and mode index the operation
// tables, route indexes host.routes. Target 0 is blank, 1..N index host.scopes.
// Use stable DraftFields, not indices, for replay or an automation client.
struct DraftForm {
    int medium{-1}, mode{-1}, route{-1}, target{-1};
    std::u16string_view text, width, height;
    bool composing{};
};
[[nodiscard]] DraftResult read_draft_form(const DraftHost&, const DraftForm&);

// Atomic selection replacement in UTF-16 code units. The resulting buffer
// uses CRLF for the native edit. On rejection no text or selection changes.
struct NativeText {
    std::u16string text;
    std::size_t first{}, last{};
    bool operator==(const NativeText&) const = default;
};
[[nodiscard]] bool replace_utf16(NativeText&, std::u16string_view insertion,
                                 std::size_t max_units = 2 * PromptEditor::max_text_bytes);

// Versioned typed discovery for host adapters. No shell, JSON parser, service
// or GUI is needed to enumerate choices or execute the embedded example.
template<class T> struct Choice {
    T value;
    std::string_view id, label;
};
struct DraftParameter {
    std::string_view id, type, label, required_when, unit;
    std::uint64_t min{}, max{}; // bytes for text
    std::string_view omitted = "reject";
};
struct ReplacementOperation {
    std::string_view id;
    unsigned version;
    std::string_view purpose, result, failure;
    std::span<const DraftParameter> parameters;
    std::u16string_view example_text, example_insertion;
    std::size_t first, last, max_units;
    decltype(&replace_utf16) invoke;
};
[[nodiscard]] const ReplacementOperation& replacement_operation();

struct DraftOperation {
    std::string_view id;
    unsigned version;
    std::string_view purpose, result, effects;
    std::span<const DraftParameter> parameters;
    std::span<const Choice<Intent>> intents;
    std::span<const Choice<Medium>> media;
    std::span<const Choice<Mode>> modes;
    std::span<const Choice<DraftRoute>> routes;
    std::span<const Choice<Scope>> scopes;
    std::span<const DraftParameter> scope_parameters; // host options, not extra user input
    std::size_t max_total_pixels;
    std::span<const Choice<DraftError>> errors;
    DraftFields example;
    std::string_view example_text;
    bool (*supports)(Mode, DraftRoute, Intent, Scope);
    decltype(&validate_draft) invoke;
    decltype(&read_draft_form) read_form;
    bool native_win32; // compiled in this build, not a device test result
};
[[nodiscard]] const DraftOperation& draft_operation();

// Typed discovery of the existing editor interface. The caller supplies the
// editor and live document; an untrusted request cannot supply either handle.
// Each alternative denotes a distinct member signature, shared where possible.
using EditorMethod = std::variant<
    decltype(&PromptEditor::text), decltype(&PromptEditor::selection),
    decltype(&PromptEditor::select), decltype(&PromptEditor::move),
    decltype(&PromptEditor::set_text), decltype(&PromptEditor::backspace),
    decltype(&PromptEditor::composing), decltype(&PromptEditor::set_catalog),
    decltype(&PromptEditor::catalog), decltype(&PromptEditor::configure),
    decltype(&PromptEditor::options), decltype(&PromptEditor::prepare),
    decltype(&PromptEditor::review), decltype(&PromptEditor::approve),
    decltype(&PromptEditor::dispatch), decltype(&PromptEditor::dispatch_step),
    decltype(&PromptEditor::phase), decltype(&PromptEditor::percent),
    decltype(&PromptEditor::progress), decltype(&PromptEditor::cancel),
    decltype(&PromptEditor::report), decltype(&PromptEditor::retry)>;
enum class EditorAccess { Query, EditDraft, Prepare, Grant, Collect, Job };
struct EditorOperation {
    std::string_view id, purpose;
    EditorAccess access;
    std::span<const DraftParameter> parameters;
    EditorMethod method;
    unsigned version = 1;
};
[[nodiscard]] std::span<const EditorOperation> editor_operations();



} // namespace slopigment::studio::aiprompt
