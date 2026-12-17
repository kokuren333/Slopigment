// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/contract.hpp"
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string_view>
#include <type_traits>
#include <variant>

namespace slopigment::studio::recording {

using Micros = std::uint64_t;

// Both endpoints are opaque, nonzero identifiers for in-memory test data.
struct Settings {
    std::uint64_t source{};       // document or synthetic surface
    std::uint64_t destination{};
    std::size_t slots{};
    std::size_t max_elements{};   // samples per command or pixels per frame
    bool operator==(const Settings&) const = default;
};

enum class State { Stopped, Running, Failed, Cancelled };
enum class Failure {
    None, InvalidSettings, Allocation, WrongSource,
    InvalidItem, TooLarge, CommandOverflow, SequenceExhausted, Output,
    Incomplete, StaleRevision, WrongLayer, History, Unsupported, Conflict, Inactive
};
enum class Push { Stored, ReplacedOldest, Inactive, Failed };

struct Status {
    State state{State::Stopped};
    Failure failure{};
    Settings settings{};
    Micros start_us{}, last_us{}, last_input_us{}; // last_us is the running maximum
    std::uint64_t regressions{};
    std::uint64_t accepted{}, consumed{}, dropped{};
    std::uint64_t first_dropped{}, last_dropped{}; // one-based sequence, 0 if none
    std::size_t pending{}, payload_bytes{}, reserved_bytes{};
    [[nodiscard]] Micros elapsed_us() const noexcept { return last_us - start_us; }
    [[nodiscard]] std::uint64_t discarded() const noexcept {
        return state == State::Cancelled ? accepted - consumed - dropped : 0;
    }
    bool operator==(const Status&) const = default;
};

enum class Action { Stroke, Cancel, Undo, Redo };
struct Command {
    using Element = Sample;
    Target target{}; // immediately before the operation
    Origin origin{};
    Action action{};
    Brush brush{};
    std::span<const Sample> samples{}; // complete stroke including breaks, empty for markers
    std::uint64_t stroke_id{}; // optional stable reference, shared with its undo/redo
};

struct Frame {
    using Element = std::uint32_t;
    std::uint64_t source{};
    std::uint32_t width{}, height{};
    std::span<const Element> pixels{}; // synthetic packed pixels in row order
};

// Single owner. Use a common microsecond clock. Each queue corrects regressions locally.
// Only the two queue types below are implemented.
template<class Item>
class Queue {
    static_assert(std::is_same_v<Item, Command> || std::is_same_v<Item, Frame>);
public:
    struct Entry {
        std::uint64_t sequence{};
        Micros input_us{}, elapsed_us{};
        std::uint64_t source_order{}; // optional caller tag for merging tied events
        Item item{};
    };
    static constexpr std::size_t max_bytes = 64 * 1024 * 1024;

    Queue() = default;
    Queue(const Queue&) = delete;
    Queue& operator=(const Queue&) = delete;

    // A new run requires an inactive queue with no unread entries.
    [[nodiscard]] bool start(Micros now_us, Settings settings) noexcept;
    [[nodiscard]] bool stop(Micros now_us) noexcept;
    // Abandon only this running queue. Invalidates all borrows. No ink action.
    [[nodiscard]] bool cancel(Micros now_us) noexcept;
    // A destination can fail while draining or finalizing a stopped run.
    [[nodiscard]] bool fail_output(Micros now_us) noexcept;
    [[nodiscard]] Push push(Micros now_us, Item item, std::uint64_t source_order = 0) noexcept;
    [[nodiscard]] Status status() const noexcept { return status_; }

    // through_us is relative to this run. Borrow until removal (including frame eviction).
    // Pop only after successful use.
    [[nodiscard]] const Entry* front(Micros through_us = std::numeric_limits<Micros>::max()) const noexcept;
    // Zero-based offset from the head. Same lifetime as front().
    [[nodiscard]] const Entry* at(std::size_t offset) const noexcept;
    [[nodiscard]] bool pop() noexcept;

private:
    using Element = typename Item::Element;
    Status status_{};
    std::size_t head_{};
    std::unique_ptr<Entry[]> entries_;
    std::unique_ptr<Element[]> data_;

    void observe(Micros now_us) noexcept;
    void fail(Failure cause) noexcept;
    void drop(std::uint64_t sequence) noexcept;
    void remove_head() noexcept;
};

using CommandQueue = Queue<Command>;
using FrameQueue = Queue<Frame>;

// Offline, single-owner operations. Output is a synthetic test stream, never
// an animation timeline. Do not re-enter the queues from the stream buffer.
enum class Track : std::uint8_t { Commands = 1, Screen = 2 };
inline constexpr std::size_t frame_header_bytes = 112;

struct ExportOptions {
    // Even the largest legal capture must fit with its stream metadata.
    static constexpr std::size_t byte_limit = FrameQueue::max_bytes + frame_header_bytes;
    std::size_t max_frames = 256;
    std::size_t max_bytes = byte_limit; // includes all record headers
    std::uint64_t after_sequence{}; // resume the same run after a confirmed record
    Micros through_us = std::numeric_limits<Micros>::max();
    std::stop_token cancel{};
};

enum class Outcome { Complete, Gaps, Pending, Limit, Cancelled, Failed };
struct ExportResult {
    Outcome outcome{};
    Failure failure{};
    std::size_t frames{}, bytes{}; // confirmed prefix of this call only
    std::uint64_t last_sequence{}, dropped{}, unavailable{}; // missing since after_sequence
    std::uint64_t required_bytes{}; // next whole record on Limit or oversize
    std::uint64_t revision{};
    std::size_t undo{}, redo{};
    bool operator==(const ExportResult&) const = default;
};

// A stroke history entry changes just one layer. The alternate image supplies
// that layer as it should appear after the requested undo or redo.
struct HistoryImage {
    std::uint64_t stroke_id{};
    LayerId layer{};
    const LayerModel* alternate{};
};

struct ReplaySeed {
    static constexpr std::size_t tile_limit = 128 * 1024 * 1024;
    std::uint64_t document{}, revision{};
    const LayerModel* image{}; // committed state at recording start
    std::span<const HistoryImage> undo{}, redo{}; // next operation uses back()
    std::size_t max_edits = 64; // mirror the document's rolling history depth
    std::size_t max_tile_bytes = tile_limit; // replay-owned tile payload and brush scratch
};

// Both operations borrow their inputs without popping. On a short or failed
// write, keep only the first result.bytes of new output before resuming.
[[nodiscard]] ExportResult export_frames(const FrameQueue& frames, std::ostream& stream,
                                         ExportOptions options = {}) noexcept;
// One record per command, including unchanged cancellation checkpoints.
// Each word holds the target layer's alpha16 below the composited gray16.
[[nodiscard]] ExportResult replay(const CommandQueue& commands, ReplaySeed seed,
                                  std::ostream& stream, ExportOptions options = {}) noexcept;

// Typed host boundary. Only the host resolves local image, stream and stop
// handles. No paths, OS events, code strings or service requests are accepted.
struct Inspect {};
struct Start { Micros now_us{}; Settings settings{}; };
struct Stop { Micros now_us{}; };
struct CancelRun { Micros now_us{}; };
struct OutputFailed { Micros now_us{}; };
struct RecordCommand { Micros now_us{}; Command command{}; };
struct RecordFrame { Micros now_us{}; Frame frame{}; };
struct Peek {
    std::size_t offset{};
    Micros through_us = std::numeric_limits<Micros>::max();
};
struct Pop {};
struct ReplayTo { ReplaySeed seed{}; std::ostream* stream{}; ExportOptions options{}; };
struct ExportTo { std::ostream* stream{}; ExportOptions options{}; };
using Arguments = std::variant<Inspect, Start, Stop, CancelRun, OutputFailed, RecordCommand,
                               RecordFrame, Peek, Pop, ReplayTo, ExportTo>;

enum class Effect { Read, Change, Stream };
struct Operation {
    std::string_view id, input_type, purpose_ja, example_json;
    Effect effect;
    Track only{}; // zero permits either queue
    std::uint32_t version = 1;
};
// Indexed by Arguments::index(). Shared field definitions for documentation adapters.
[[nodiscard]] std::span<const Operation> operations() noexcept;
[[nodiscard]] std::string_view operation_types_json() noexcept;

struct Request {
    std::string_view id;
    std::uint32_t version{};
    Track track{};
    std::uint64_t expected_order{}; // last change of this queue, ignored only for Inspect
    Arguments arguments{};
};
struct Reply {
    Failure failure{};
    Status status{};
    std::uint64_t order{}, start_order{}, end_order{};
    Push pushed{Push::Inactive};
    const CommandQueue::Entry* command{}; // borrowed as for Queue::at
    const FrameQueue::Entry* frame{};
    std::optional<ExportResult> output{}; // ReplayTo and ExportTo only
};

class Recorder {
public:
    [[nodiscard]] Reply dispatch(const Request& request) noexcept;
private:
    struct Orders { std::uint64_t last{}, start{}, end{}; };
    CommandQueue commands_;
    FrameQueue frames_;
    Orders command_orders_, frame_orders_;
    std::uint64_t serial_{};
};

} // namespace slopigment::studio::recording
