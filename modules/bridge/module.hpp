// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/color/module.hpp"
#include "modules/contract.hpp"
#include "modules/core/module.hpp"
#include "modules/project/module.hpp"
#include "modules/psd/module.hpp"
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace slopigment::studio::bridge {

// Straight channels in byte order R, G, B, A. No layer opacity or paper applied.
struct Rgba8 {
    std::uint8_t r{}, g{}, b{}, a{};
    bool operator==(const Rgba8&) const = default;
};
static_assert(sizeof(Rgba8) == 4);

template<class Pixel>
struct Layer {
    LayerId id{};
    std::string name; // nonempty UTF-8 without NUL, not used as an identifier
    std::uint16_t opacity{65535};
    bool visible{true};
    bool locked{};
    std::vector<Pixel> pixels; // owned, top row first, width elements per row
    bool operator==(const Layer&) const = default;
};

template<class Pixel>
struct LayerStack {
    int width{}, height{};
    Target target{}; // source document, committed revision and selected ink ID
    static constexpr Rgba8 paper{255, 255, 255, 255};
    std::vector<Layer<Pixel>> layers; // bottom to top, excludes fixed paper
    bool operator==(const LayerStack&) const = default;
};

using Snapshot = LayerStack<std::uint16_t>; // S3 black ink, raw alpha
using Plane = Layer<Rgba8>;
using Planes = LayerStack<Rgba8>;

// Optional labels kept by the caller across revisions of one document.
struct LayerNames {
    std::uint64_t document{};
    std::map<LayerId, std::string> by_id;
};

// Total dense pixels across all ink layers, including hidden ones. Exceeding
// this limit throws std::length_error before expanding any layer.
inline constexpr std::size_t default_pixel_limit = 8u * 4096 * 4096;

// Call on the document's writer. No result during contact, even at zero pressure.
// Labels default to "Layer <ID>" and may be edited on the detached snapshot.
[[nodiscard]] std::optional<Snapshot> capture(
    const core::Document& document, std::size_t pixel_limit = default_pixel_limit);
// Names for removed IDs have no effect. A different document, an entry for
// paper or an invalid label on an ink layer throws std::invalid_argument.
[[nodiscard]] std::optional<Snapshot> capture(
    const core::Document& document, const LayerNames& names,
    std::size_t pixel_limit = default_pixel_limit);

// Both conversions return independent storage. Invalid stacks throw
// std::invalid_argument. Only pixel alpha is quantized, to the nearest byte.
[[nodiscard]] Planes to_planes(
    const Snapshot& source, std::size_t pixel_limit = default_pixel_limit);

// Expand alpha by 257. S3 cannot represent nonblack RGB, even under zero
// alpha. Such input throws std::domain_error. Never writes a live document.
[[nodiscard]] Snapshot from_planes(
    const Planes& source, std::size_t pixel_limit = default_pixel_limit);

struct CopyLayerCheck {
    LayerId id{};
    std::size_t rounded{}, lost{}; // alpha changed, and subset rounded to zero
    bool locked{}, name_fits{};
};
[[nodiscard]] std::vector<CopyLayerCheck> inspect_copy(
    const Snapshot& source, std::size_t pixel_limit = default_pixel_limit);

struct CopyInfo {
    std::uint64_t document{};   // fresh working ID, distinct from the capture
    std::uint64_t project_id{}; // stable across opens
    LayerId last_layer_id{};    // host's high water mark, including deleted IDs
    std::uint32_t dpi{};        // 0 if unknown
};

struct ProjectError final : std::exception {
    explicit ProjectError(project::Error reason) : code(reason) {}
    project::Error code;
    const char* what() const noexcept override { return "layered project conversion failed"; }
};

struct PsdLayerCheck {
    LayerId id{};
    std::size_t scalars{}, utf16_units{};
    bool duplicate_name{}, name_fits{};
    std::uint8_t opacity{};
    bool opacity_rounded{};
};

struct PsdCheck {
    bool dimensions_fit{}, omits_dpi{};
    std::vector<PsdLayerCheck> layers; // includes hidden layers, bottom to top
};

struct PsdOptions {
    bool allow_omit_dpi{};
    bool allow_round_opacity{};
    std::size_t byte_limit{psd::default_byte_limit};
};

// An isolated RGBA8 working copy. One writer. The host allocates a new,
// nonzero document ID for every create/open, including repeat opens.
class RasterCopy {
public:
    RasterCopy(const RasterCopy&) = delete;
    RasterCopy& operator=(const RasterCopy&) = delete;
    struct View {
        Target target;
        const project::Project& project; // borrow until the next edit or destruction
    };

    // Converting alpha16 to RGBA8 is a separate, explicit to_planes operation.
    // Project v1 cannot carry locks. Reject the whole copy if any layer is locked.
    [[nodiscard]] static RasterCopy create(const Planes& planes, CopyInfo info);
    [[nodiscard]] static RasterCopy open(std::span<const std::uint8_t> bytes,
                                         std::uint64_t document,
                                         std::size_t byte_limit = project::default_byte_limit);
    [[nodiscard]] View view() const & noexcept;
    View view() const && = delete;
    [[nodiscard]] std::vector<std::uint8_t> save(
        std::size_t byte_limit = project::default_byte_limit) const;

    // Every edit checks the current document, revision and selection.
    [[nodiscard]] core::Result select(Target expected, LayerId id);
    [[nodiscard]] core::Result rename(Target expected, std::string_view name);
    // A complete calibrated stroke, top-left document px. No OS events.
    // Normal paint on a visible, nonzero-opacity layer. No eraser input.
    [[nodiscard]] core::Result paint(Target expected, std::span<const Sample> samples,
                                     color::Srgba8 ink, Brush brush = {});
    [[nodiscard]] PsdCheck inspect_psd() const;
    // Editable layers only, without fixed paper. The writer owns PSD encoding.
    [[nodiscard]] std::vector<std::uint8_t> export_psd(PsdOptions options = {}) const;

private:
    RasterCopy(project::Project&& project, std::uint64_t document);
    [[nodiscard]] Verdict check(Target expected) const;
    project::Layer& selected();
    project::Project project_;
    const std::uint64_t document_;
    std::uint64_t revision_{};
};

// Host discovery and dispatch share the same typed bindings. Only complete,
// synchronous C++ operations are exposed here. All receivers are single-writer.
using Capture = std::optional<Snapshot> (*)(const core::Document&, std::size_t);
using NamedCapture = std::optional<Snapshot> (*)(const core::Document&, const LayerNames&,
                                                std::size_t);
using ReadView = RasterCopy::View (RasterCopy::*)() const & noexcept;
using Binding = std::variant<Capture, NamedCapture, decltype(&inspect_copy), decltype(&to_planes),
                             decltype(&from_planes), decltype(&RasterCopy::create), ReadView,
                             decltype(&RasterCopy::select), decltype(&RasterCopy::rename),
                             decltype(&RasterCopy::paint), decltype(&RasterCopy::save),
                             decltype(&RasterCopy::open), decltype(&RasterCopy::inspect_psd),
                             decltype(&RasterCopy::export_psd)>;
enum class Access { Read, CreateCopy, EditCopy };
struct Argument {
    std::string_view name, type, unit, range, example;
    std::string_view default_value{}; // empty means required
};
struct Operation {
    std::string_view id, purpose;
    Access access;
    std::span<const Argument> arguments;
    std::string_view result, failure_and_recovery;
    Binding call;
    std::uint16_t version{1};
    static constexpr bool cancellable = false, undoable = false;
};
[[nodiscard]] std::span<const Operation> operations() noexcept;
[[nodiscard]] const Operation* lookup(std::string_view id, std::uint16_t version) noexcept;

} // namespace slopigment::studio::bridge
