// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/contract.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace slopigment::studio::project {

inline constexpr std::uint16_t format_version = 1;
inline constexpr std::uint16_t native_version = 2;
inline constexpr std::uint16_t color_version = 3;
inline constexpr std::uint32_t max_side = 32768;
inline constexpr std::size_t max_layers = 256;
inline constexpr std::size_t max_name_bytes = 1024;
// Four 4096-square layers by default, up to eight with an explicit budget.
// Each size includes room for metadata.
inline constexpr std::size_t default_byte_limit = 257u * 1024 * 1024;
inline constexpr std::size_t max_bytes = 513u * 1024 * 1024;

struct Layer {
    LayerId id{}; // Unique, nonzero.
    bool visible{true};
    std::uint16_t opacity{65535};
    std::string name; // UTF-8 without NUL. Empty and repeated names are allowed.
    // Full canvas, top row first, straight RGBA8. Preserve RGB even at alpha 0.
    std::vector<std::uint8_t> rgba;
    bool operator==(const Layer&) const = default;
};

struct Project {
    // Paper is always visible and opaque below every editable layer.
    static constexpr LayerId paper_id = LayerModel::paper_id;
    static constexpr std::array<std::uint8_t, 4> paper_rgba{255, 255, 255, 255};
    std::uint32_t width{}, height{};
    std::uint32_t dpi{}; // Square pixels, 0 if unspecified.
    LayerId selected_id{}; // Must name a layer, which can be hidden.
    LayerId last_layer_id{}; // Highest ID ever issued, including deleted layers.
    std::uint64_t project_id{}; // Stable, nonzero. Assign a fresh Target::document on open.
    std::vector<Layer> layers; // Bottom to top, excluding paper.
    [[nodiscard]] std::optional<LayerId> next_layer_id() const noexcept;
    bool operator==(const Project&) const = default;
};

enum class Error {
    None, BadMagic, UnsupportedVersion, Truncated, TrailingData, ChecksumMismatch,
    InvalidCanvas, InvalidProjectId, InvalidLayer, InvalidName, LimitExceeded, OutOfMemory,
    Unsupported, InvalidRequest, Denied, Busy, Missing, Stale, RecoveryPending,
    Cancelled, Io, NoSpace, Uncertain
};

// One complete snapshot per call. The entire encoded size must fit both
// byte_limit and max_bytes. On any error the destination is unchanged.
[[nodiscard]] Error encode(const Project& source, std::vector<std::uint8_t>& destination,
                           std::size_t byte_limit = default_byte_limit) noexcept;
[[nodiscard]] Error decode(std::span<const std::uint8_t> source, Project& destination,
                           std::size_t byte_limit = default_byte_limit) noexcept;

// The host binds an approved, existing, project-specific directory. No path
// comes from an operation argument. Use a fresh document ID for each session.
inline constexpr auto saved_name = "project.slpj";
inline constexpr auto recovery_name = "recovery.slpj";
enum class Access { Read, Create, Replace };
struct Binding {
    std::filesystem::path directory;
    std::uint64_t document{}, project_id{}; // project_id 0: discover on read-only open
    Access access{Access::Read};
    std::size_t byte_limit{default_byte_limit}; // SLPJ payload, excluding the file header
};

enum class Source { Empty, Saved, Recovery };
enum class Destination { Saved, Recovery };
enum class Structure : std::uint32_t {
    Raster = 0, Pages = 1, Cels = 2, Text = 4, Masks = 8, Other = 16
};

struct Status {
    std::uint64_t document{}, project_id{};
    Access access{Access::Read};
    std::optional<std::uint64_t> saved, recovery; // committed edit revisions
    Error saved_error{Error::Missing}, recovery_error{Error::Missing};
    bool recovery_pending{}; // reopen the candidate explicitly before changing either file
    bool detached{}; // unmatched recovery, open only as a copy
    bool uncertain{}; // publication or durability unconfirmed, reopen before reuse
    [[nodiscard]] bool dirty(std::uint64_t revision) const noexcept {
        return detached || uncertain || saved != revision;
    }
    bool operator==(const Status&) const = default;
};

// The host supplies elapsed monotonic time since the last successful write.
// No timer, worker, or implied save of an in-progress stroke.
[[nodiscard]] bool checkpoint_due(const Status& status, std::uint64_t revision,
                                  std::uint64_t elapsed_ms, std::uint64_t interval_ms) noexcept;

class Snapshot {
    friend class Session;
    std::weak_ptr<const void> writer_;
    Target target_{};
    LayerId last_layer_id_{};
    std::vector<std::uint8_t> bytes_;
public:
    Snapshot() = default;
    Snapshot(Snapshot&&) noexcept = default;
    Snapshot& operator=(Snapshot&&) noexcept = default;
    [[nodiscard]] Target target() const noexcept { return target_; }
};

// Host-only observer. Before publication it can yield to a newer save on
// the same serialized writer or cancel by returning false. Keep the original
// snapshot alive and unchanged. Replaced is a non-reentrant notification only.
enum class Phase { Writing, Verified, Replaced };
struct Progress {
    bool (*proceed)(void*, Phase, std::size_t written, std::size_t total) noexcept{};
    void* context{};
};

// One serialized host writer per directory. Destruction releases the lease.
// Keep I/O and capture of large immutable inputs off the pen input path.
class Session {
    struct File;
    std::shared_ptr<File> file_;
    Error start(const Binding&, Source, Project*, std::vector<std::uint8_t>*) noexcept;
public:
    Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Empty requires both files absent and leaves output untouched. Recovery
    // returns a separate editable copy. Opening never promotes a checkpoint.
    [[nodiscard]] Error open(const Binding&, Source, Project& output) noexcept;
    // Validated SLPJ v1/v2/v3 bytes without the recovery envelope. Opening
    // Empty leaves output untouched. Use status() for the committed revision.
    [[nodiscard]] Error open_payload(const Binding&, Source, std::vector<std::uint8_t>& output) noexcept;
    [[nodiscard]] Status status() const noexcept;
    // Check the lease, revision and ID high water before encoding a large
    // snapshot. On success clamp the requested budget to this writer's limit.
    [[nodiscard]] Error check_capture(Target, LayerId last_issued, std::size_t& budget) const noexcept;
    // Target::revision is the committed revision, continued across reopens.
    [[nodiscard]] Error capture(const Project&, Target, bool drawing, Structure,
                                Snapshot& output) const noexcept;
    // Transfer exclusive ownership of a complete native v2/v3 record on success.
    [[nodiscard]] Error capture_native(std::vector<std::uint8_t>&& payload, Target,
                                       Snapshot& output) const noexcept;
    [[nodiscard]] Error publish(const Snapshot&, Destination, Progress = {}) noexcept;
};

// Typed, in-process dispatch for hosts. File and buffer references are
// host-bound capabilities, not executable strings or OS paths from clients.
struct Encode { const Project& project; std::vector<std::uint8_t>& bytes; std::size_t limit{default_byte_limit}; };
struct Decode { std::span<const std::uint8_t> bytes; Project& project; std::size_t limit{default_byte_limit}; };
struct NextLayer { const Project& project; std::optional<LayerId>& id; };
struct Open { Session& session; const Binding& binding; Project& output; };
struct Capture { const Session& session; const Project& project; Target target; bool drawing; Structure structures; Snapshot& output; };
struct Publish { Session& session; const Snapshot& snapshot; Progress progress{}; };
struct Inspect { const Session& session; Status& output; };
struct Dirty { const Status& status; std::uint64_t revision; bool& output; };
struct Due { const Status& status; std::uint64_t revision, elapsed_ms, interval_ms; bool& output; };
using Arguments = std::variant<Encode, Decode, NextLayer, Open, Capture, Publish, Inspect, Dirty, Due>;

struct Operation {
    std::string_view id;
    std::uint16_t version;
    std::string_view purpose_ja;
    std::string_view schema; // JSON, includes the result and an example
    bool available;
    Error (*call)(Arguments) noexcept;
};
[[nodiscard]] std::string_view operation_types() noexcept; // shared JSON schema vocabulary
[[nodiscard]] std::span<const Operation> operations() noexcept;
[[nodiscard]] Error invoke(std::string_view id, std::uint16_t version, Arguments) noexcept;

} // namespace slopigment::studio::project
