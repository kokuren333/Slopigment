// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/contract.hpp"
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace slopigment::studio::sprite {
using Index = std::uint8_t;
using FrameId = std::uint64_t;

struct Rgba {
    std::uint8_t r{}, g{}, b{}, a{};
    bool operator==(const Rgba&) const = default;
};

struct Layer {
    LayerId id{};
    bool visible = true;
    bool locked = false;
    bool operator==(const Layer&) const = default;
};

struct Frame {
    FrameId id{};
    std::uint32_t duration_ms{};
    bool operator==(const Frame&) const = default;
};

struct Cell {
    FrameId frame{};
    LayerId layer{};
    auto operator<=>(const Cell&) const = default;
};

struct Hold {
    Cell destination;
    FrameId source{};
    bool operator==(const Hold&) const = default;
};

enum class Playback { Loop, Once };

struct FrameEdit {
    FrameId frame{};
    std::size_t position{}; // final zero-based position
    std::int64_t duration_ms{};
};

struct TimelineEvent {
    Event event{};
    std::uint32_t pointer{};
    FrameEdit edit{}; // Begin and Move only, absolute values
};

struct OnionSkin {
    // The tint alpha scales the visible neighbour's coverage. Zero hides a side.
    Rgba previous{224, 64, 64, 96};
    Rgba next{32, 144, 240, 96};
};

struct PixelEdit {
    FrameId frame{};
    int x{}, y{}, index{};
};

struct Exposure {
    FrameId frame{};
    std::int64_t duration_ms{};
};

struct IndexedRegion {
    Bounds area{};
    std::vector<Index> indices; // row major, no compositing or scaling
};

using Archive = std::vector<std::uint8_t>;

// Single writer. Frame and layer IDs survive reordering. Positions are zero-based.
// Invalid arguments throw invalid_argument, capacity limits throw length_error,
// and attempts to edit locked pixels or interrupt another edit throw logic_error.
class Document {
public:
    static constexpr int max_side = 32768;
    static constexpr std::size_t max_colors = 256;
    static constexpr std::size_t max_layers = 256;
    static constexpr std::size_t max_frames = 4096;
    static constexpr std::int64_t max_duration_ms = 4'294'967'295;
    static constexpr int tile_side = 32;
    static constexpr std::size_t max_tiles = 65536;
    static constexpr std::size_t max_history = 64;
    static constexpr std::size_t max_links = 4096;
    static constexpr std::size_t max_edits = 65536;
    static constexpr std::size_t max_preview_pixels = 4096 * 4096;

    Document(int width, int height); // transparent 0, opaque black 1
    Document(int width, int height, std::span<const Rgba> colors, int transparent,
             std::int64_t duration_ms = 100);
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    [[nodiscard]] int width() const noexcept { return width_; }
    [[nodiscard]] int height() const noexcept { return height_; }
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }
    [[nodiscard]] std::size_t tile_count() const noexcept;

    // Views are valid until the next edit. Layers run from bottom to top.
    [[nodiscard]] std::span<const Rgba> palette() const noexcept { return layout_.colors; }
    [[nodiscard]] std::span<const Layer> layers() const noexcept { return layout_.layers; }
    [[nodiscard]] std::span<const Frame> frames() const noexcept;
    [[nodiscard]] Index transparent_index() const noexcept { return transparent_; }
    Index add_color(Rgba color);
    void set_color(int index, Rgba color);

    LayerId add_layer();
    void set_visible(LayerId layer, bool visible);
    void set_locked(LayerId layer, bool locked);
    void move_layer(LayerId layer, std::size_t position);
    void remove_layer(LayerId layer);

    FrameId add_frame(std::int64_t duration_ms);
    FrameId duplicate_frame(FrameId source); // insert immediately after source
    void set_duration(FrameId frame, std::int64_t duration_ms);
    void move_frame(FrameId frame, std::size_t position);
    void remove_frame(FrameId frame);
    void edit_frame(FrameEdit edit);
    // A drag previews frames() and playback. A matching End commits once.
    bool timeline(TimelineEvent event);
    [[nodiscard]] bool dragging() const noexcept { return drag_.has_value(); }
    void set_frame_locked(FrameId frame, bool locked);
    [[nodiscard]] bool frame_locked(FrameId frame) const;
    [[nodiscard]] std::uint64_t total_duration_ms() const noexcept;
    // Half-open intervals. Once holds the last frame after the final interval.
    [[nodiscard]] FrameId frame_at_time(std::uint64_t elapsed_ms,
                                        Playback mode = Playback::Loop) const noexcept;

    // Reads include a pending pen. The designated index is transparent regardless
    // of the stored palette alpha. Compositing never writes back to a cell.
    [[nodiscard]] Index pixel(Cell cell, int x, int y) const;
    [[nodiscard]] IndexedRegion indices(Cell cell, Bounds area) const;
    Bounds put_indices(Cell cell, Bounds area, std::span<const Index> indices);
    [[nodiscard]] Rgba composite(FrameId frame, int x, int y) const;
    [[nodiscard]] Rgba onion_skin(FrameId frame, int x, int y, OnionSkin skin = {}) const;
    // Straight RGBA8, row major. No ghosts by default. Nearest-centre sampling.
    [[nodiscard]] std::vector<Rgba> preview(FrameId frame, int width, int height,
                                           std::optional<OnionSkin> skin = {}) const;
    void resize(int width, int height);

    // A hold references an existing cel on the same layer. Paint splits the
    // held instance. To detach explicitly, pass the destination's own frame.
    void link_cell(Cell destination, FrameId source);
    [[nodiscard]] FrameId cell_source(Cell cell) const;
    [[nodiscard]] std::vector<Hold> holds() const; // committed references only
    // Strictly inside locked endpoints. Retiming must keep every lock's start
    // time. Unique points and unique durations, committed as one undo step.
    Bounds edit_interval(LayerId layer, FrameId left, FrameId right,
                         std::span<const PixelEdit> edits, std::span<const Exposure> times = {});
    Bounds pen(Cell cell, int x, int y, int index);
    Bounds erase(Cell cell, int x, int y) { return pen(cell, x, y, transparent_); }

    // Begin latches cell, index and pointer until End or Cancel. Later events
    // only use their pointer and sample. Foreign and out-of-sequence events
    // do nothing. Positive segments are clipped to the canvas. Hover and zero
    // pressure break interpolation within the same undoable stroke.
    Bounds ink(Cell cell, int index, InkEvent event);
    [[nodiscard]] bool drawing() const noexcept { return pen_.has_value(); }
    [[nodiscard]] std::size_t undo_count() const noexcept { return undo_.size(); }
    [[nodiscard]] std::size_t redo_count() const noexcept { return redo_.size(); }
    bool undo();
    bool redo();

    // Private editable snapshot, independent of any external file format.
    // save_to is replacement only. Even an empty target is unknown input.
    [[nodiscard]] Archive save() const;
    void save_to(Archive& destination, std::span<const std::uint8_t> expected) const;
    [[nodiscard]] static std::unique_ptr<Document> load(std::span<const std::uint8_t> bytes);

private:
    struct Layout {
        std::vector<Rgba> colors;
        std::vector<Layer> layers;
        std::vector<Frame> frames;
        std::vector<FrameId> frame_ids; // creation order, independent of playback order
        std::set<FrameId> locked;
        std::map<Cell, FrameId> links;
        void insert_frame(std::size_t at, Frame frame);
        void check_frame(FrameId frame) const;
        void check_shift(std::size_t first) const;
        void update(FrameEdit edit);
        [[nodiscard]] FrameId source(Cell cell) const;
        [[nodiscard]] bool referenced(Cell cell) const;
    };
    struct Key {
        FrameId frame;
        LayerId layer;
        int row, column;
        auto operator<=>(const Key&) const = default;
    };
    struct Tile {
        std::array<Index, tile_side * tile_side> pixels;
        int used{};
    };
    // Published tiles are immutable. A staged pen clones each touched tile
    // once. Holds and independent duplicates can share untouched storage.
    using Tiles = std::map<Key, std::shared_ptr<Tile>>;
    struct Change {
        std::optional<Layout> layout;
        std::vector<Key> keys;
        Tiles tiles;
        int width{}, height{}; // nonzero for a complete resize swap
        std::size_t resize_cost{};
        [[nodiscard]] std::size_t cost() const noexcept { return resize_cost + keys.size(); }
    };
    struct Drag {
        std::uint32_t pointer;
        FrameId frame;
        Change change;
    };
    struct Pen {
        Cell cell{};
        Index index{};
        std::uint32_t pointer{};
        Sample previous{};
        Bounds damage{};
        std::size_t tile_count{};
        std::set<Cell> splits;
        Change change;
    };

    int width_, height_;
    Index transparent_;
    std::uint64_t revision_{}, next_id_ = 3;
    Layout layout_;
    Tiles tiles_;
    std::optional<Pen> pen_;
    std::optional<Drag> drag_;
    std::list<Change> undo_, redo_;

    void require_idle() const;
    [[nodiscard]] bool inside(int x, int y) const noexcept;
    [[nodiscard]] std::size_t region_size(Bounds area) const;
    [[nodiscard]] Index check_index(int index) const;
    [[nodiscard]] const Tile* tile_at(Cell cell, int x, int y) const;
    [[nodiscard]] Index read(Cell cell, int x, int y) const;
    void check_writable(Cell cell) const;
    void copy_cell(Change& change, Cell destination, FrameId source, std::size_t& count) const;
    [[nodiscard]] Change edit_layout() const;
    void toggle(Change& change) noexcept;
    void commit(Change&& change);
    void commit_pixels(Pen& pen);
    bool step(std::list<Change>& from, std::list<Change>& to);
    void dot(Pen& pen, int x, int y, Bounds& damage);
    void segment(Sample from, Sample to, Bounds& damage);
    Bounds append(Sample sample);
    Bounds finish(bool cancel);
};

// Offline host contract. Arguments are positional, required and borrowed only
// for the call. The variant alternative of example is the exact input type.
using Argument = std::variant<std::int64_t, std::uint64_t, bool, Rgba,
    std::span<const Rgba>, std::span<const PixelEdit>, std::span<const Exposure>,
    std::span<const std::uint8_t>>;
struct Parameter {
    std::string_view name, unit;
    Argument example;
    std::int64_t minimum{};
    std::uint64_t maximum{}; // inclusive numeric range or element count
    static constexpr bool required = true;
    // Fields for a structured value or array element. Empty for scalars
    // and opaque bytes. Component examples describe types, not defaults.
    [[nodiscard]] std::span<const Parameter> fields() const noexcept;
};

// Assigned before delivery. A session is unique to one open Host. Gestures
// increase across both input kinds and all origins. Each starts at sequence 1.
struct InputOrder {
    std::uint64_t session{}, gesture{}, sequence{};
    bool operator==(const InputOrder&) const = default;
};
[[nodiscard]] std::span<const Parameter> input_order_fields() noexcept;

struct State {
    int width, height;
    Index transparent;
    std::uint64_t total_ms;
    std::size_t tiles, undo, redo;
    bool drawing, dragging;
    std::vector<Rgba> palette;
    std::vector<Layer> layers;
    std::vector<Frame> frames;
    std::vector<FrameId> locked_frames;
    std::optional<InputOrder> last_input{}; // null for local, unsequenced input
    std::vector<Hold> holds{};
};

enum class Access { Open, Read, Edit, Input, Save };
enum class Output { None, Number, Flag, Damage, Color, Image, Bytes, State, Region };
using Value = std::variant<std::monostate, std::uint64_t, bool, Bounds, Rgba,
                           std::vector<Rgba>, Archive, State, IndexedRegion>;
enum class History { None, Commit, Begin, Move, End, Cancel, Undo, Redo };
enum class InputKind { None, Ink, Timeline };
enum class Prerequisite { EmptyHost, OpenDocument, IdleDocument, MatchingInput };
struct ExampleStep {
    std::string_view operation;
    std::vector<Argument> arguments;
    std::uint32_t version = 1;
};
struct Operation {
    std::string_view id, purpose_ja;
    Access access;
    Output output;
    std::vector<Parameter> parameters;
    History history = access == Access::Edit ? History::Commit : History::None;
    InputKind input = InputKind::None;
    std::uint32_t version = 1;
    // From an empty Host, pass each step's returned revision to the next
    // request, then invoke this operation with the Parameter::example values.
    std::vector<ExampleStep> setup{};
    [[nodiscard]] constexpr Prerequisite prerequisite() const noexcept {
        if (access == Access::Open) return Prerequisite::EmptyHost;
        if (access == Access::Read) return Prerequisite::OpenDocument;
        if (access == Access::Input && history != History::Begin) return Prerequisite::MatchingInput;
        return Prerequisite::IdleDocument;
    }
};
[[nodiscard]] std::span<const Operation> operations();

struct Request {
    std::uint64_t document, revision;
    std::string_view operation;
    std::uint32_t version;
    std::span<const Argument> arguments;
    std::optional<InputOrder> order{}; // required only for ordered Input calls
};
enum class Status { Ok, Unsupported, Invalid, Stale, Denied, Busy, Blocked, Limit, NoMemory };
struct Recovery {
    Status status;
    std::string_view id, guidance_ja;
};
[[nodiscard]] std::span<const Recovery> errors() noexcept;
struct Reply {
    Status status;
    std::uint64_t revision;
    Value value{};
};

// One host per open document. The integrating application assigns the ID
// and grants the exact capability and origin independently of the request.
class Host {
public:
    explicit Host(std::uint64_t id, std::unique_ptr<Document>&& document = {});
    // Pass a fresh nonzero session to require ordered input, including Cancel.
    Host(std::uint64_t id, std::unique_ptr<Document>&& document, std::uint64_t input_session);
    [[nodiscard]] const Document* document() const noexcept { return document_.get(); }
    [[nodiscard]] Reply invoke(Request request, Access granted, Origin origin);
private:
    std::uint64_t id_;
    std::unique_ptr<Document> document_;
    Origin owner_{};
    std::uint32_t pointer_{};
    std::optional<InputOrder> last_input_;
};
} // namespace slopigment::studio::sprite
