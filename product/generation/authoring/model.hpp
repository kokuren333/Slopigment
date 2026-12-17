// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/creative_flow.hpp"
#include "product/shared/surface.hpp"
#include "modules/aiprompt/module.hpp"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace slopigment::studio::authoring {
using gui::RgbaImage;
using creative::Mode;
using Text = std::u8string;

struct Backend {
    decltype(&creative::decode_reference) decode;
    decltype(&creative::thumbnail) thumbnail;
    decltype(&creative::validate) validate;
    creative::Worker worker;
    decltype(&creative::preview_pixel) preview_pixel;
    decltype(&creative::accept) accept;
    bool available() const {
        return decode && thumbnail && validate && worker.stroke && worker.image &&
               worker.place_layer && preview_pixel && accept;
    }
};
const Backend* linked_backend();

// An explicit user choice, independent of the prompt editor. Future shortcuts
// can supply a preset and a visible rectangle here. This never grants consent.
struct Draft {
    Mode mode;
    std::string prompt;
    std::optional<Bounds> rectangle;
    bool include_composite{};
};
struct Reference {
    RgbaImage image, small;
};
struct FileResult {
    Reference reference;
    Text error;
};
struct Completion {
    creative::Ticket ticket;
    creative::Response response;
};
struct Preview {
    surface::Rect bounds;
    std::vector<std::uint32_t> pixels;
    Text caption;
};
struct Error { Text message; };
constexpr std::size_t file_limit = 16u*1024u*1024u;
constexpr int thumbnail_side = 192;
FileResult read_reference(const Backend&, const std::filesystem::path&, std::stop_token);
bool contains(Bounds visible, Bounds region);
Text mode_name(Mode);
Text layer_order(Mode);

// Event-thread only. Neither worker borrows the window, a document, or this
// state. Keep cancelled futures until ready so a stop never joins on input.
struct State {
    explicit State(Backend functions) : backend(functions) {}
    ~State() { stop.request_stop(); }
    const Backend backend;
    creative::Flow flow;
    creative::Scope scope{};
    std::uint64_t catalog{}, request{};
    std::vector<Reference> references;
    std::optional<creative::Job> collecting;
    std::size_t offset{};
    std::vector<Preview> images;
    RgbaImage context_thumb;
    bool displayed{},comparing{};
    std::stop_source stop;
    std::future<FileResult> reading;
    std::future<Completion> worker;
    bool busy() const {
        return reading.valid() || worker.valid() || collecting || flow.phase()!=creative::Phase::Idle;
    }
    bool draining() const { return stop.stop_requested() && (reading.valid() || worker.valid()); }
    void reset(bool keep_references = false);
    void begin(Draft, const core::Document&, creative::Scope, Bounds visible,
               const aiprompt::Model&, std::string_view effort, std::uint64_t revision);
    bool collect(const core::Document&, Bounds visible);
    bool compare(const core::Document&);
    bool send(creative::Scope);
    bool receive(creative::Scope);
};
} // namespace slopigment::studio::authoring
