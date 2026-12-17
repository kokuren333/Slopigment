// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/gui/png.hpp"
#include "modules/integration/module.hpp"
#include "modules/color/module.hpp"
#include <stop_token>
#include <string>
namespace slopigment::studio::generation {
struct Request {
    Target target;
    Bounds region; // approved document-space half-open rectangle
    std::string prompt, model, effort;
    bool transparent{};
};
struct Reply {
    gui::RgbaImage image;
    std::string error; // safe error label, no paths or prompts
};
struct Placement {
    Target target;
    int x{},y{};
    gui::RgbaImage image;
};
Placement fit(const Request&,gui::RgbaImage,int document_width,int document_height);
// Run on a worker, only after explicit approval. Prompt only, no document upload.
Reply generate(const Request&,std::stop_token);
// Writer thread, after explicit accept. One history entry. No mutation on failure.
core::Result accept(integration::Session&,const Placement&);
bool has_color(const core::Document&) noexcept;
color::Rgba16 composite(const core::Document&,int x,int y);
color::Rgba16 layer_pixel(const core::Document&,LayerId,int x,int y);
struct Paint {
    color::Rgba16 foreground{0,0,0,65535};
    int pickup{}, deposit{65535};
    bool wet{};
};
void set_paint(integration::Session&,Paint);
}
