// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/api.hpp"
#include <optional>
#include <span>
#include <vector>

namespace slopigment::studio::creative {
enum class Mode { Paint, Retouch, Background, Canvas };
// Immutable pixel copies only. Never pass an original file path to the model.
// Empty region is invalid. Coordinates are half-open document pixels.
struct Job {
    generation::Request request;
    Mode mode{Mode::Canvas};
    int width{}, height{};
    std::optional<gui::RgbaImage> context; // exactly the approved visible crop
    std::vector<gui::RgbaImage> references; // at most 3, in prompt order
    // A missing subject image must never silently change an aligned background
    // into a text/reference-only request. The draft explicitly chooses this.
    bool independent_background{};
};
struct Proposal {
    generation::Placement layer;
    Mode mode{Mode::Canvas};
    Bounds region;
};
struct Response {
    std::optional<Proposal> proposal;
    std::string error;
};
// Bounded PNG plus Windows native JPEG. Returns canonical RGBA without EXIF.
// Throw on invalid input. Caller reads only files explicitly chosen by the user.
gui::RgbaImage decode_reference(std::span<const std::uint8_t> bytes);
gui::RgbaImage thumbnail(const gui::RgbaImage&, int max_side);
// Canonicalize and validate prior to consent, reject all subsequent mutation.
void validate(const Job&);
// Paint uses structured strokes; all other modes use imageGeneration.
// These entry points are called on a worker after consent.
generation::Reply paint(const Job&, std::stop_token);
generation::Reply generate(const Job&, std::stop_token);
// Resample to the approved rectangle. Never change the original document.
Proposal place(const Job&, gui::RgbaImage);
// Preview must use the same layer order and pixels as acceptance.
color::Rgba16 preview_pixel(const core::Document&, const Proposal&, int x, int y);
core::Result accept(integration::Session&, const Proposal&);
}
