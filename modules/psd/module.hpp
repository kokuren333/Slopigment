// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace slopigment::studio::psd {

// Straight, unprofiled RGB8. Even fully transparent pixels retain their RGB.
struct Rgba8 {
    std::uint8_t r{}, g{}, b{}, a{};
    bool operator==(const Rgba8&) const = default;
};

enum class BlendMode { Normal, Multiply, Screen };

// The original profile composites byte values and mattes the preview.
// StraightSrgb composites the stored layers in linear light, then stores
// unassociated sRGB and transparency. Editable pixels are straight in both.
enum class MergedImage { WhiteMatte, StraightSrgb };

struct Layer {
    std::u8string_view name; // UTF-8, no embedded NUL, at most 255 UTF-16 units
    std::int32_t x{}, y{};   // top left in document pixels, may be outside
    int width{}, height{};
    std::span<const Rgba8> pixels; // exactly width * height, row-major, top down
    bool visible{true};
    int opacity{255}; // 0..255, independent of pixel alpha

    // Refuse unsupported effects even on hidden layers.
    BlendMode blend{BlendMode::Normal};
    bool clipped{};
    bool has_mask{};

    // Optional PSD lyid. Zero keeps the original writer's ID-less encoding.
    // Reject duplicate nonzero IDs and values that would require truncation.
    std::uint64_t id{};
};

struct Document {
    int width{}, height{};
    std::span<const Layer> layers; // 1..32767, bottom to top, no implicit paper
    MergedImage merged{MergedImage::WhiteMatte};
};

// Uncompressed PSD v1. Both canvas and layer sides must be in 1..30000.
// The fourth merged plane is transparency. StraightSrgb adds a versioned
// Slopigment global tagged block so rereads can verify the correct composite.
// Full names are in luni. Legacy names use ASCII or a reserved "Layer #" alias.
// Keep all borrowed views stable for the call.
// Invalid or unsupported inputs throw std::invalid_argument. The complete
// output must fit both max_file_bytes and the caller's budget. Larger exports
// than the default 256 MiB require an explicit budget. Exceeding either
// limit throws std::length_error before allocating the output buffer.
inline constexpr std::size_t max_file_bytes = 0x7fff'ffff;
inline constexpr std::size_t default_byte_limit = 256u * 1024 * 1024;
[[nodiscard]] std::vector<std::uint8_t> write_psd(
    Document document, std::size_t byte_limit = default_byte_limit);

struct ReadLimits {
    std::size_t file_bytes{default_byte_limit};    // bounds the retained source
    std::size_t decoded_bytes{default_byte_limit}; // RGBA layers + max(4, merged planes) per canvas px
    std::size_t layers{32767};
};

// A recognized input feature has no faithful interpretation in this reader.
// Both descriptions are supplied by the codec, never by the input file.
class UnsupportedFormat final : public std::invalid_argument {
public:
    UnsupportedFormat(const char* diagnostic, std::u8string_view message)
        : std::invalid_argument(diagnostic), message_(message) {}
    [[nodiscard]] std::u8string_view message() const noexcept { return message_; }

private:
    std::u8string message_;
};

struct DecodedLayer {
    std::uint32_t id{}; // Unique within this import. Never a live document ID.
    std::optional<std::uint32_t> file_id; // missing or != id means newly assigned
    std::u8string name;
    std::int32_t x{}, y{};
    int width{}, height{};
    bool visible{};
    int opacity{};
    std::vector<Rgba8> pixels; // straight, local to this layer, top row first
    bool operator==(const DecodedLayer&) const = default;
};

enum class WarningCode {
    ColorData, ImageResource, GlobalMask, GlobalTag, LayerTag, Mask, BlendRanges,
    BlendMode, Clipping, LayerFlags, ExtraChannel, LegacyName, InvalidId, PreviewMismatch
};

struct Warning {
    WarningCode code{};
    std::uint32_t layer{};  // 1-based record number from bottom, 0 for document
    std::uint32_t detail{}; // e.g. big-endian fourcc, resource ID, channel or flags
    [[nodiscard]] std::u8string_view message() const noexcept;
    bool operator==(const Warning&) const = default;
};

// Detached, owning snapshot. Even when re-encoding is unsafe the stored
// composite, warnings and original bytes remain available for inspection.
// The spans borrow this snapshot. Keep it alive and unmoved while using them.
class ImportedPsd {
public:
    ImportedPsd(ImportedPsd&&) noexcept = default;
    ImportedPsd& operator=(ImportedPsd&&) noexcept = default;
    [[nodiscard]] int width() const noexcept { return width_; }
    [[nodiscard]] int height() const noexcept { return height_; }
    [[nodiscard]] bool has_merged_alpha() const noexcept { return alpha_; }
    [[nodiscard]] MergedImage merged_image() const noexcept { return merged_; }
    [[nodiscard]] std::span<const DecodedLayer> layers() const noexcept { return layers_; } // bottom first
    // RGB as stored (possibly white-matted), never used as editable color.
    [[nodiscard]] std::span<const Rgba8> preview() const noexcept { return preview_; }
    [[nodiscard]] std::span<const Warning> warnings() const noexcept { return warnings_; }
    [[nodiscard]] bool can_rewrite() const noexcept { return !layers_.empty() && warnings_.empty(); }
    [[nodiscard]] std::span<const std::uint8_t> original_bytes() const noexcept { return original_; }

private:
    ImportedPsd() = default;
    friend ImportedPsd read_psd(std::span<const std::uint8_t>, ReadLimits, std::stop_token);
    int width_{}, height_{};
    bool alpha_{};
    MergedImage merged_{MergedImage::WhiteMatte};
    std::vector<DecodedLayer> layers_;
    std::vector<Rgba8> preview_;
    std::vector<Warning> warnings_;
    std::vector<std::uint8_t> original_;
};

// PSD v1 RGB8. Keep input stable for the call. Raw and PackBits rows must decode exactly. Throws
// invalid_argument on corruption/unsupported layouts (UnsupportedFormat
// provides a localized reason for known formats), length_error on limits,
// system_error(operation_canceled) on cancellation. No partial result.
[[nodiscard]] ImportedPsd read_psd(std::span<const std::uint8_t> bytes,
                                   ReadLimits limits = {}, std::stop_token stop = {});

// Export a separate raw PSD with just one layer's pixels replaced, keeping
// all IDs (including newly assigned ones). Any warning blocks this operation.
[[nodiscard]] std::vector<std::uint8_t> replace_layer_pixels(
    const ImportedPsd& source, std::uint64_t id, std::span<const Rgba8> pixels,
    std::size_t byte_limit = default_byte_limit);

struct Difference {
    std::uint64_t pixels{}, different{}, above_tolerance{}, absolute_sum{};
    std::uint8_t maximum{}; // absolute component error over RGBA
    int first_x{-1}, first_y{-1}; // first pixel above tolerance, row-major
    bool operator==(const Difference&) const = default;
};

// Compare equally sized stored previews, without color or matte conversion.
[[nodiscard]] Difference compare_previews(const ImportedPsd& a, const ImportedPsd& b,
                                          int tolerance = 0);

// In-process discovery and dispatch for hosts. The caller resolves handles
// to immutable snapshots and keeps views/references valid for the entire call.
struct ReadRequest {
    std::span<const std::uint8_t> bytes;
    ReadLimits limits{};
    std::stop_token stop{};
};
struct WriteRequest {
    Document document;
    std::size_t byte_limit{default_byte_limit};
};
struct ReplaceRequest {
    const ImportedPsd& source;
    std::uint64_t id;
    std::span<const Rgba8> pixels;
    std::size_t byte_limit{default_byte_limit};
};
struct CompareRequest {
    const ImportedPsd& a;
    const ImportedPsd& b;
    int tolerance{};
};
using Request = std::variant<ReadRequest, WriteRequest, ReplaceRequest, CompareRequest>;
using Result = std::variant<ImportedPsd, std::vector<std::uint8_t>, Difference>;

struct FieldSpec {
    std::string_view path, type;
    std::string_view unit{}; // empty if no numeric range
    std::int64_t minimum{}, maximum{};
    std::string_view default_value{}; // empty for required inputs
};
struct Operation {
    std::string_view id;
    unsigned version;
    std::u8string_view purpose;
    std::span<const FieldSpec> inputs;
    std::string_view result_type;
    std::span<const FieldSpec> outputs;
    std::span<const std::string_view> errors;
    std::string_view example;
    std::u8string_view requires_ja, recovery_ja;
    // No live target, revision, history, network, or filesystem effects.
    static constexpr bool snapshot_only = true, replayable = true;
    static constexpr bool changes_history = false, requires_device = false;
    static constexpr std::string_view permission = "read_supplied_data";
    bool cancellable;
};

[[nodiscard]] std::span<const Operation> operations() noexcept;
[[nodiscard]] Result execute(std::string_view id, unsigned version, const Request& request);

} // namespace slopigment::studio::psd
