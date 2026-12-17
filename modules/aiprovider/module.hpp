// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/integration/module.hpp"
#include <array>
#include <compare>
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

namespace slopigment::studio::aiprovider {
using integration::RequestId;
using NodeId = std::uint32_t;
enum class Provider { None, CodexCLI, GPTImage, ComfyUI };
// Edit always has a selected-layer reference. Create (tools) and Generate
// (image) both start without a source, even on a nonempty document.
enum class Mode { Advice, Annotation, Edit, Generate, Create };
enum class Output { Text, Annotations, Tools, Image };
enum class Availability { Unknown, Unavailable, Available };
enum class Usage { Unknown, Unmetered, Quota };

// A host supplies a public, destination-specific snapshot. No discovery or I/O.
using Value = std::variant<std::int64_t, std::uint64_t, double, bool, std::string>;
struct Parameter {
    std::string name;
    Value initial;
    bool editable{};
    std::optional<Value> minimum, maximum;
    std::vector<std::string> choices;
    std::string unit;
};
struct Model {
    Provider provider{};
    std::string id, label;
    Usage usage{};
    bool accepts_image{}, accepts_mask{};
    std::vector<std::string> efforts; // Codex CLI only
    std::string default_effort;
    std::vector<Parameter> parameters; // GPT Image only
};

struct Socket {
    std::string name, type;
    bool required{true};
};
struct NodeType {
    std::string name;
    std::vector<Socket> inputs;
    std::vector<std::string> outputs; // types in slot order
    bool terminal{};
};
struct Port {
    NodeId node{}; // zero denotes a GPT Image parameter
    std::string name;
    auto operator<=>(const Port&) const = default;
};
struct Node {
    NodeId id{};
    std::string type;
    std::vector<Parameter> parameters;
};
struct Edge {
    NodeId from{};
    std::uint32_t slot{};
    Port to;
};
struct Workflow {
    std::string id;
    std::uint64_t version{};
    bool approved{};
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    Port model, prompt;
    std::optional<Port> image, mask; // transport-staged input names
};
struct Endpoint {
    std::string destination; // registered public ID, never a connection string
    Availability image_tool{};
    std::vector<Model> models;
    std::vector<NodeType> types;
    std::vector<Workflow> workflows;
};

struct Draft {
    Provider provider{};
    Mode mode{};
    Target target{};
    std::string instruction, model, effort, workflow;
    std::map<Port, Value> settings; // overrides on input, resolved values on review
    std::optional<Bounds> region; // default whole selected layer for editing
    std::vector<std::uint8_t> mask; // row-major coverage within region
};
struct Key {
    RequestId id{};
    Target target{};
    Provider provider{};
    Output output{};
    bool operator==(const Key&) const = default;
};
struct Review {
    Key key;
    std::string destination;
    Draft request;
    Usage usage{};
    std::uint64_t workflow_version{};
    std::string json;
    int canvas_width{}, canvas_height{};
    std::vector<NodeId> terminals;
};
struct Approval {
    bool send{}, generate{}, use_quota{};
};

// Versioned, offline host contracts. No native service wire format is verified.
enum class Format { Unverified, CodexFixtureV1, GPTImageFixtureV1, ComfyFixtureV1 };
enum class Source { None, OptionalRegion, SelectedLayer };
enum class Missing { Reject, Forbidden, Empty, WholeLayer, ModelDefault, False, Unreported };
struct Field {
    std::string_view name, type, unit;
    std::uint64_t minimum, maximum; // inclusive, counted in unit
    Missing missing{Missing::Reject};
};
struct Operation {
    std::string_view id, purpose_ja;
    unsigned version;
    Provider provider;
    Mode mode;
    Source source;
    Output output;
    Format format;
    std::string_view field, result, example_json;
    [[nodiscard]] std::array<Field, 14> arguments() const;
    [[nodiscard]] std::span<const Field> returns() const;
};
[[nodiscard]] std::span<const Operation> operations();
[[nodiscard]] const Operation* operation(Provider, Mode);
[[nodiscard]] const Operation* operation(std::string_view id, unsigned version);

struct Limits {
    static constexpr std::size_t instruction_bytes = 16384, id_bytes = 128, overrides = 1024;
    static constexpr std::size_t json_bytes = 65536, text_bytes = 4096;
    static constexpr std::size_t commands = core::Proposal::max_dabs;
    static constexpr std::size_t pixels = core::Proposal::max_region_pixels;
    static constexpr std::size_t rgba_bytes = 4 * pixels;
    static constexpr int work_pixels = core::Proposal::max_pixels;
};
// Match the host's actual job metadata to the frozen request. The body cannot
// select an endpoint, a decoder, a local path, or a different document.
struct ReplyTag {
    Key key;
    Mode mode{};
    std::string destination, model, workflow;
    std::uint64_t workflow_version{};
    std::optional<Bounds> region;
};
struct ResponseView {
    ReplyTag tag;
    Format format{};
    std::string_view json;
    std::span<const std::uint8_t> rgba{}; // inline only, borrowed for decode
};
struct Point {
    int x{}, y{};
    bool operator==(const Point&) const = default;
};
struct RedPen { std::vector<Point> line; std::string comment; };
enum class Tool { NewLayer, Brush, Erase };
struct Command { Tool tool{}; core::Dab dab{}; }; // document px, proposal layer only
struct Drawing {
    std::vector<Command> commands;
    integration::Edit overlay; // exact surviving stamps, replayable in S3
};
struct Seed {
    NodeId node{};
    Value requested; // exact public setting, including model-specific sentinels
    std::optional<std::uint64_t> reported; // absent is distinct from zero
    bool operator==(const Seed&) const = default;
};
struct Image {
    int width{}, height{};
    std::vector<std::uint8_t> rgba; // top-down straight RGBA8, tightly packed
    std::vector<std::uint8_t> mask; // original coverage, applied once by the host
    NodeId terminal{};
    std::vector<Seed> seeds;
    [[nodiscard]] bool same_pixels(const Image&) const;
};
using Payload = std::variant<integration::Advice, RedPen, Drawing, Image>;
struct Reply { ReplyTag tag; Payload payload; Format format{}; };
enum class DecodeError {
    None, WrongRequest, Unverified, WrongFormat, Limit, Malformed, InvalidText,
    InvalidCommand, OutOfScope, InvalidImage, InvalidNode, Resource, Busy, Stale
};
using Received = std::variant<DecodeError, Reply>;

// Decode on a worker if needed. Only the issuing adapter can release a reply.
class Decoded {
public:
    Decoded(Decoded&&) noexcept = default;
    Decoded& operator=(Decoded&&) noexcept = default;
    [[nodiscard]] DecodeError error() const { return error_; }
private:
    friend class Adapter;
    friend class Decoder;
    explicit Decoded(const std::shared_ptr<const Review>& request) : request_(request) {}
    std::weak_ptr<const Review> request_;
    DecodeError error_{DecodeError::WrongRequest};
    std::optional<Reply> reply_;
};
class Decoder {
public:
    Decoder() = default;
    [[nodiscard]] ReplyTag tag() const;
    [[nodiscard]] Decoded decode(const ResponseView&) const;
private:
    friend class Adapter;
    std::shared_ptr<const Review> request_;
};

// Detached data for a queue. The transport owns staging and maps the key to
// exactly one external job. Pixel buffers are empty for text-only operations.
struct Packet {
    Key key;
    std::string destination;
    std::optional<Bounds> region;
    std::string json;
    std::vector<std::uint16_t> alpha;
    std::vector<std::uint8_t> mask;
    std::string workflow;
    std::uint64_t workflow_version{};
    Decoder decoder{};
};
enum class Failure { None, Offline, Rejected, Resource, Unknown, StopUnconfirmed, InvalidResponse };
struct Transport {
    virtual ~Transport() = default;
    // Non-blocking handoff. Deliver subsequent events on the host event loop.
    virtual Failure submit(Packet) = 0;
    virtual bool cancel(Key) = 0;
};

enum class Error {
    None, Busy, WrongRequest, Consent, Stale, InvalidTarget, InvalidInput,
    UnsupportedMode, MissingModel, UnsupportedEffort, ImageUnverified, ImageUnavailable,
    InvalidParameter, UnapprovedWorkflow, UnknownNode, MissingInput,
    InvalidEdge, TypeMismatch, Cycle, Transport, NeedsReconciliation
};
enum class Phase { Idle, Prepared, Queued, Running, Completed, Failed, Cancelled };
enum class Receipt { Unknown, NotAccepted, Stopped, Finished };
enum class Recovery { None, Reconcile, CheckEndpoint, CheckRequest, ReduceWork, RefreshTarget, CheckResponse };
struct Status {
    Key key;
    Phase phase{};
    Failure failure{};
    int percent{};
    NodeId node{}; // zero if not reported
    Receipt receipt{}; // only for a later reconciliation, never a proposal
    DecodeError decode_error{};
    Format validated_format{}; // Unverified also for legacy transport-only completion
    [[nodiscard]] Recovery recovery() const;
    [[nodiscard]] bool needs_reconciliation() const {
        return (failure == Failure::Unknown || failure == Failure::StopUnconfirmed)
            && receipt == Receipt::Unknown;
    }
};

// One active request per S3 session. Session and transport outlive the adapter.
// Access serially, including callbacks. No function applies a proposal.
class Adapter {
public:
    Adapter(integration::Session&, Endpoint, Transport&);
    ~Adapter();
    Adapter(const Adapter&) = delete;
    Adapter& operator=(const Adapter&) = delete;

    [[nodiscard]] const Endpoint& endpoint() const { return endpoint_; }
    [[nodiscard]] const Review* review() const { return review_.get(); }
    [[nodiscard]] Status status() const { return status_; }
    // Affected graph node for the last preparation error, zero if unspecified.
    [[nodiscard]] NodeId problem_node() const { return problem_node_; }
    [[nodiscard]] Error prepare(Draft);
    [[nodiscard]] Error dispatch(RequestId, Approval);
    // Alternative for a host that already owns the S3 reservation. Bind at
    // Prepared, dispatch in the host, then submit only its approved crop.
    [[nodiscard]] Error bind(RequestId, Draft);
    [[nodiscard]] Error submit(Key, Approval, std::span<const std::uint16_t> source);
    // On Busy retain the decoded value and call again after pen-up. Never resend.
    [[nodiscard]] Received receive(Decoded&&);
    [[nodiscard]] bool progress(Key, int percent, NodeId node = 0);
    // Success leaves the S3 request available for host-side result validation.
    [[nodiscard]] bool finish(Key, Failure);
    [[nodiscard]] bool cancel(RequestId);
    // Host-supplied evidence of a terminal outcome. Never retries the old ID.
    [[nodiscard]] bool reconcile(Key, Receipt);

private:
    [[nodiscard]] bool pending() const;
    [[nodiscard]] bool matches_pending(Key);
    [[nodiscard]] Error prepare_impl(Draft, RequestId bound);
    [[nodiscard]] Error authorize(RequestId, Approval);
    [[nodiscard]] Packet packet() const;
    [[nodiscard]] Error send(Packet);
    integration::Session& session_;
    const Endpoint endpoint_;
    Transport& transport_;
    std::shared_ptr<const Review> review_;
    bool bound_{};
    Status status_{};
    NodeId problem_node_{};
};

// Host documentation hook. The member pointer gives the actual argument and
// return types. HostOnly entries must never become user-callable reply tools.
enum class Access { Inspect, Propose, Send, Cancel, HostOnly };
struct Control {
    static constexpr unsigned version = 1;
    std::string_view id, purpose_ja;
    Access access;
    std::array<std::string_view, 3> arguments{};
};
template<class Visitor>
void visit_controls(Visitor&& visit) {
    visit(Control{"aiprovider.endpoint", "実行先の公開情報", Access::Inspect}, &Adapter::endpoint);
    visit(Control{"aiprovider.review", "確定前の依頼内容", Access::Inspect}, &Adapter::review);
    visit(Control{"aiprovider.status", "進捗と終了理由", Access::Inspect}, &Adapter::status);
    visit(Control{"aiprovider.problem_node", "準備に失敗したノード", Access::Inspect}, &Adapter::problem_node);
    visit(Control{"aiprovider.recovery", "失敗後の確認事項", Access::Inspect}, &Status::recovery);
    visit(Control{"aiprovider.same_pixels", "出力の全画素を比較", Access::Inspect, {"other"}}, &Image::same_pixels);
    visit(Control{"aiprovider.prepare", "依頼を準備", Access::Propose, {"draft"}}, &Adapter::prepare);
    visit(Control{"aiprovider.dispatch", "確認済みの依頼を送信", Access::Send, {"id","approval"}}, &Adapter::dispatch);
    visit(Control{"aiprovider.cancel", "個別に取消", Access::Cancel, {"id"}}, &Adapter::cancel);
    visit(Control{"aiprovider.bind", "既存の予約に接続", Access::HostOnly, {"id","draft"}}, &Adapter::bind);
    visit(Control{"aiprovider.submit", "承認した範囲の引渡し", Access::HostOnly,
                  {"key","approval","source"}}, &Adapter::submit);
    visit(Control{"aiprovider.progress", "進捗を通知", Access::HostOnly,
                  {"key","percent","node"}}, &Adapter::progress);
    visit(Control{"aiprovider.tag", "照合用の依頼情報", Access::HostOnly}, &Decoder::tag);
    visit(Control{"aiprovider.decode", "応答の形式と範囲を検査", Access::HostOnly, {"frame"}}, &Decoder::decode);
    visit(Control{"aiprovider.receive", "現版と照合して受領", Access::HostOnly, {"decoded"}}, &Adapter::receive);
    visit(Control{"aiprovider.finish", "通信の終了を通知", Access::HostOnly, {"key","failure"}}, &Adapter::finish);
    visit(Control{"aiprovider.reconcile", "受理状態を照合", Access::HostOnly, {"key","receipt"}}, &Adapter::reconcile);
}
} // namespace slopigment::studio::aiprovider
