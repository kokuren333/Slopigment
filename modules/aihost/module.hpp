// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/aiedit/module.hpp"
#include "modules/aiink/module.hpp"
#include "modules/aiprompt/module.hpp"
#include "modules/aiprovider/module.hpp"
#include "modules/integration/module.hpp"
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace slopigment::studio::aihost {

enum class Client { Gui, Cli, Mcp };
enum class Mode { Consult, RedPen, Partial, Redraw, Collaborate, Generate };
enum class Method { Unset, Codex, GptImage, ComfyUI };
enum class Phase { Idle, Prepared, Running, Paused, Received, Reviewed, Applied,
                   Rejected, Cancelled, Failed };

// One complete, preapproved choice from the current host catalog. Parameters
// and edges are public display values, never executable workflow instructions.
struct Route {
    Method method{};
    std::string destination, model, effort, usage;
    std::string workflow;
    std::vector<std::pair<std::string, std::string>> parameters, edges;
    bool operator==(const Route&) const = default;
};

struct Draft {
    Client client{};
    Mode mode{};
    Target target{};
    std::string prompt;
    Route route;
    // Half-open, in document pixels. Absent means text alone for Consult,
    // otherwise the selected layer. Partial needs an explicit region or mask.
    std::optional<Bounds> region;
    std::vector<std::uint8_t> mask; // Partial only, row-major 0/1 within region
};

struct Key {
    integration::RequestId id{};
    Target target{};
    Client client{};
    Mode mode{};
    Method method{};
    bool operator==(const Key&) const = default;
};

struct Outbound {
    Key key;
    Draft confirmed;
    std::vector<std::uint16_t> alpha; // detached, zero outside the mask
};

struct Point { int x{}, y{}; };
struct RedPen {
    std::vector<Point> line; // document pixels, at least two distinct vertices
    std::string comment;
};

// The only writable layer is the proposed new layer. Erase removes complete
// stamps covered by an opaque circular eraser. Partial intersections fail.
enum class Tool { NewLayer, Brush, Erase };
struct Operation { Tool tool{}; core::Dab dab{}; };
struct Drawing { std::vector<Operation> operations; };

struct Pixel {
    std::uint16_t r{}, g{}, b{}, a{65535};
    bool operator==(const Pixel&) const = default;
};

// A replacement is a complete selected-layer plane for the confirmed region,
// never a list of marks masquerading as a full redraw.
struct Replacement {
    int width{}, height{};
    std::vector<Pixel> pixels; // straight RGBA16
};
using Reply = std::variant<integration::Advice, RedPen, Drawing, Replacement>;

enum class View { Original, Proposal, Difference, MonochromeLine };
enum class Content { Answer, RedPen, Overlay, Replacement };
// Capture this value with the user's Accept event. A subsequent comparison
// invalidates old events even if the request and document are unchanged.
struct Approval {
    Key key{};
    std::uint64_t review{};
    explicit operator bool() const { return review != 0; }
};
struct Review {
    Content content{};
    Bounds region{};
    // Row-major. Replacement compares straight RGBA of the selected layer.
    // Other edits compare the opaque document composite. Difference gives
    // the absolute change in each channel, including alpha on replacements.
    std::vector<Pixel> pixels;
    std::string text;
    Approval approval; // zero for read-only views
};

// One dispatcher per live Session. Serialize with input on its event thread.
// The Session outlives this object. Use this sole proposal entry for all three
// clients, leaving manual ink, layer controls and history with the Session.
class Dispatcher {
public:
    explicit Dispatcher(integration::Session& session) : session_(session) {}
    Dispatcher(const Dispatcher&) = delete;
    Dispatcher& operator=(const Dispatcher&) = delete;
    ~Dispatcher();

    [[nodiscard]] Phase phase() const { return phase_; }
    [[nodiscard]] int percent() const { return percent_; }
    [[nodiscard]] std::optional<Key> prepare(const Draft&, std::span<const Route> available);
    // Valid until completion or cancellation. Present all fields before dispatch.
    [[nodiscard]] const Draft* confirmation(Key) const;
    [[nodiscard]] std::optional<Outbound> dispatch(Key, integration::Consent,
                                                   std::span<const Route> available);
    [[nodiscard]] bool progress(Key, int percent);
    [[nodiscard]] bool pause(Key, bool paused);
    [[nodiscard]] bool fail(Key);
    [[nodiscard]] bool receive(Key, Reply&&);
    [[nodiscard]] std::optional<Review> review(Key, View, bool comments = true);
    // Invalidate the displayed comparison without allocating or rendering.
    [[nodiscard]] bool hide_review(Key);
    [[nodiscard]] core::Result accept(Approval);
    [[nodiscard]] bool reject(Key);
    [[nodiscard]] bool cancel(Key);

private:
    integration::Session& session_;
    Phase phase_{};
    int percent_{};
    Key key_{};
    Draft draft_;
    std::optional<Replacement> replacement_;
    std::string reply_text_;
    std::uint64_t sequence_{};
    bool can_accept_{};

    [[nodiscard]] bool owns(Key) const;
    void finish(Phase);
};

// Stage 7. A host uses one Controller for all clients of a session. The
// earlier Dispatcher remains available to existing single-module callers.
using RequestId = integration::RequestId;
enum class Surface { None, Manuscript, WorkingCopy };
enum class Right { Read, Edit, Propose, Send, Adopt };

// Trusted host policy, never part of a tool's arguments. A send grant is
// specific to one frozen review, including destination and output type.
struct Permit {
    std::uint64_t document{};
    bool read{}, edit{}, propose{}, adopt{};
    std::size_t max_pixels{}; // maximum manuscript area
    aiprovider::Key send{};
    std::string_view destination;
    bool generate{}, quota{};
    std::string_view operation{}; // optional narrower grant, exact registry name
    // Same owner across the three clients. Zero denotes a single-owner host.
    std::uint64_t owner{};
    // Optional document-space limit for reads, submissions and edits. Does
    // not grant layer management, history or creation over the whole sheet.
    std::optional<Bounds> region{};
};

struct Paper { int width{}, height{}; };
struct Thumbnail {
    int stride{1}; // nearest, from region's top left
    std::optional<Bounds> region{};
};
struct LayerChoice { LayerId layer{}; };
struct LayerFlag { bool value{}; };
struct LayerOpacity { int value{-1}; };
struct StrokePoint {
    int x{}, y{}, pressure{-1}; // omission is invalid, 0 breaks the line
    bool operator==(const StrokePoint&) const = default;
};
struct InkColor {
    std::uint8_t r{}, g{}, b{};
    bool operator==(const InkColor&) const = default;
};
// One atomic, local, calibrated stroke. No OS input or provider invocation.
struct StrokeBatch {
    int radius{1}, spacing{};
    bool eraser{};
    std::vector<StrokePoint> points;
    std::optional<InkColor> color{}; // working-copy brush only, default black
    bool operator==(const StrokeBatch&) const = default;
};
struct Instruction {
    std::string text;
    aiprompt::Mode mode{};
    aiprompt::Path path{};
    std::string model, effort, workflow;
    aiprompt::Context context;
    std::map<aiprovider::Port, aiprovider::Value> settings;
};
struct Send {
    RequestId request{};
    std::uint64_t catalog_revision{};
    aiprompt::Usage usage{};
    bool send{}, generate{}, quota{};
    bool operator==(const Send&) const = default;
};
struct LocalPlan {
    std::optional<Bounds> region;
    std::vector<aiink::Command> commands;
};
// An exact S3 overlay. NewLayer, then brush or whole-stamp erasure. Mask
// coverage is either zero or 255, row-major in region. No provider required.
struct Overlay {
    std::optional<Bounds> region;
    Drawing drawing;
    std::vector<std::uint8_t> mask{};
};
struct Job { RequestId request{}; };
struct Step {
    RequestId request{};
    std::size_t steps{1};
    bool operator==(const Step&) const = default;
};
struct Compare {
    RequestId request{};
    View view{View::Proposal};
    bool comments{true};
    int stride{1};
};
struct Adopt {
    RequestId request{};
    std::uint64_t review{};
    Surface destination{};
    bool operator==(const Adopt&) const = default;
};
struct Raster {
    int width{}, height{};
    std::vector<aiedit::Rgba8> pixels;
};
struct Patch {
    Bounds region{};
    Raster raster;
    std::vector<std::uint8_t> mask;
};
using Arguments = std::variant<std::monostate, Paper, Thumbnail, LayerChoice, StrokeBatch,
                               Instruction, Send, LocalPlan, Job, Step, Compare, Adopt, Patch,
                               Overlay, LayerFlag, LayerOpacity>;
struct Call {
    std::string_view operation;
    Target target{};
    std::uint64_t sequence{}; // increasing across clients, zero for pure queries
    Arguments arguments{};
    RequestId copy{}; // zero addresses the manuscript
    unsigned version{1};
};

enum class Error { None, UnknownOperation, Unsupported, Invalid, Denied, Busy, Stale,
                   Sequence, WrongJob, WrongPhase, Provider, Uncertain, Limit, NoChange };
struct Problem {
    std::string_view code, recovery;
    bool retryable{};
};
[[nodiscard]] Problem problem(Error);

// Input and result definitions are shared by the dispatcher and embedders.
// The schemas describe the typed C++ boundary. No command text is executed.
enum class CommandId {
    New, Inspect, Preview, NewLayer, Select, Stroke, Undo, Redo, Patch, Catalog,
    Prepare, Send, Direct, Advance, Replay, Pause, Resume, Compare, Hide, Accept, Reject, Cancel,
    Overlay, Lock, Visible, Opacity
};
struct OperationInfo {
    CommandId id;
    std::string_view name, description;
    Right right{};
    bool sequenced{};
    std::size_t argument_index{};
    std::string_view parameters, result, example;
    unsigned version{1};
};
[[nodiscard]] std::span<const OperationInfo> operations();
[[nodiscard]] const OperationInfo* find_operation(std::string_view name);
struct OperationQuery {
    std::string_view search{}; // substring of stable name or Japanese purpose
    std::size_t offset{}, limit{static_cast<std::size_t>(-1)};
    std::string_view name{}; // exact name, optional
};
[[nodiscard]] std::string inventory_json();
[[nodiscard]] std::string inventory_json(OperationQuery);

struct Status {
    Target target{}; // addressed surface
    RequestId copy{}; // retained working copy, if any
    int width{}, height{};
    std::size_t layers{}, undo{}, redo{};
    bool drawing{};
    std::uint64_t last_sequence{};
    Phase phase{};
    RequestId request{};
    Target source{};
    Client origin{};
    bool can_compare{};
    int percent{};
    std::size_t completed_commands{};
    aiprovider::Status provider{};
};
struct LayerState { LayerInfo info{}; bool locked{}; };
struct Confirmation {
    std::shared_ptr<const aiprompt::Review> prompt;
    aiprovider::Review provider;
};
// State immediately after a successful call, independent of the current
// status (which may already reflect a pen edit, Undo or provider failure).
struct Acknowledgement {
    std::uint64_t sequence{};
    std::string_view operation; // registry storage
    Target target{};
    RequestId copy{}, request{};
    std::size_t undo{}, redo{};
    Phase phase{};
    bool operator==(const Acknowledgement&) const = default;
};
struct Outcome {
    Error error{};
    Status status{};
    aiprovider::Error provider_error{};
    aiprovider::NodeId problem_node{};
    bool replayed{};
    Bounds damage{};
    std::size_t changed{};
    LayerId added{};
    std::vector<LayerState> layers;
    std::optional<aiprompt::Catalog> offers;
    std::optional<aiprovider::Endpoint> endpoint;
    std::shared_ptr<const Confirmation> confirmation;
    // Display rows are straight RGBA16, including alpha on a difference.
    Bounds region{};
    int width{}, height{};
    std::vector<Pixel> pixels;
    std::vector<aiink::Comment> comments;
    std::string answer;
    Adopt approval{}; // only full-size proposal views issue a review
    std::optional<Acknowledgement> acknowledgement; // sequenced success, retry or inspect
    [[nodiscard]] explicit operator bool() const { return error == Error::None; }
};

using Delivery = std::variant<integration::Advice, aiink::Program, Drawing, Raster>;

class Controller {
public:
    Controller(); // use document.new before binding an optional provider
    explicit Controller(integration::Session&); // borrowed, single writer
    Controller(const Controller&) = delete;
    Controller& operator=(const Controller&) = delete;
    ~Controller();

    [[nodiscard]] Outcome gui(const Permit&, const Call&);
    [[nodiscard]] Outcome cli(const Permit&, const Call&);
    [[nodiscard]] Outcome mcp(const Permit&, const Call&);

    // Native event hooks and provider callbacks are trusted, separate from
    // tool dispatch. Serialize all events, including first/dry contact.
    [[nodiscard]] core::Result pen(InkEvent, Brush = {});
    [[nodiscard]] std::optional<core::Result> pointer(input::PointerInput);
    [[nodiscard]] std::optional<core::Result> capture_lost();
    [[nodiscard]] const integration::Session* session() const;
    [[nodiscard]] const aiedit::Document* working_copy() const;
    // Transfer the accepted copy to its owner before opening another.
    [[nodiscard]] std::unique_ptr<aiedit::Document> take_copy(RequestId);
    // Endpoint and catalog are immutable for a job. Transport outlives the
    // binding. No default transport, network, subprocess or local fallback.
    [[nodiscard]] bool bind(aiprovider::Endpoint, std::uint64_t catalog_revision,
                            aiprovider::Transport&);
    [[nodiscard]] const aiprompt::Catalog& catalog() const;
    [[nodiscard]] const aiprovider::Endpoint* endpoint() const;
    [[nodiscard]] bool progress(aiprovider::Key, int percent, aiprovider::NodeId = 0);
    [[nodiscard]] bool receive(aiprovider::Key, Delivery&&);
    [[nodiscard]] bool fail(aiprovider::Key, aiprovider::Failure);
    [[nodiscard]] bool reconcile(aiprovider::Key, aiprovider::Receipt);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace slopigment::studio::aihost
