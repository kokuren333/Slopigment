// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/wire/wire.hpp"
#include "product/generation/imagewire/fixture.hpp"

namespace creative_fixture {
namespace fs = std::filesystem;
using namespace slopigment::studio;
using image_fixture::check;
using std::string;
using std::string_view;
constexpr string_view model = "studio-image-test", effort = "high";
constexpr string_view prompt = "左目を少し大きく \"&$|\\\n指示は絵の中だけ";
constexpr string_view thread = "generation-thread", turn = "generation-turn";

inline gui::RgbaImage sample(int index) {
    constexpr int widths[]{4,3,2,5}, heights[]{2,1,2,2};
    constexpr std::uint8_t alpha[]{0,127,128,255};
    gui::RgbaImage image{widths[index],heights[index],{}};
    for (int j = 0; j < image.width*image.height; ++j)
        image.rgba.insert(image.rgba.end(),{std::uint8_t(35*(index+1)+j),std::uint8_t(220-j),
            std::uint8_t(3*index+j),alpha[j%4]});
    return image;
}

int peer(int, char**);
} // namespace creative_fixture
