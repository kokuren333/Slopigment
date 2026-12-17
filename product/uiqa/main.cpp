// SPDX-License-Identifier: Apache-2.0
#include "fixture.hpp"
#include "scratch.hpp"
#include "modules/bridge/module.hpp"
#include "modules/project/module.hpp"
#include <fstream>
#include <iostream>
#include <string_view>
#include <utility>

namespace {
using namespace uiqa;

// Additional integration diagnostics. Compare the same stamped notifications
// at the filter and at the Session boundary, with no adapter in between.
void duplicate_move() {
    Page p;
    input::InputFilter filter;
    auto down = p.packet(Edge::Down, 8);
    down.stamp = {1, 1, 1};
    auto move = p.packet(Edge::Update, 18);
    move.stamp = {1, 1, 2};
    CHECK(filter.process(down) && p.session.pointer(down));
    CHECK(filter.process(move) && p.session.pointer(move));
    CHECK(!filter.process(move) && filter.busy());
    const auto duplicate = p.session.pointer(move);
    auto next = p.packet(Edge::Update, 78);
    next.stamp = {1, 1, 3};
    CHECK(filter.process(next) && p.session.pointer(next) && p.ui.owner() == 7);
    integration::Session control(92, Page::width, Page::height);
    for (auto packet : {down, move, next}) CHECK(control.pointer(packet));
    const auto& doc = control.document();
    const auto reference = doc.layers().canvas(doc.target().layer).alpha(48, 16);
    const auto midpoint = p.doc.layers().canvas(p.doc.target().layer).alpha(48, 16);
    std::cout << "midpoint once=" << reference << " duplicate=" << midpoint << '\n';
    CHECK(!duplicate && reference && midpoint == reference);
}

void disconnect() {
    Page p;
    const auto before = p.state();
    input::InputFilter filter;
    auto down = p.packet(Edge::Down, 8);
    down.stamp = {1, 1, 1};
    auto removal = p.packet(Edge::Disconnect, 8);
    removal.stamp = {1, 0, 0};
    CHECK(filter.process(down) && p.session.pointer(down));
    CHECK(filter.process(removal).value().event == Event::Cancel && !filter.busy());
    const auto result = p.session.pointer(removal);
    const bool released = !p.doc.drawing() && !p.ui.owner();
    std::cout << "disconnect result=" << bool(result) << " released=" << released << '\n';
    if (!released) CHECK(p.session.capture_lost());
    CHECK(p.state() == before);
    CHECK(result && !result->committed && released);
}

void file() {
    Page p;
    p.dot(15);
    CHECK(p.session.create_layer(p.doc.target()) == Verdict::Ready);
    CHECK(p.point(Edge::Down, 80).verdict == Verdict::Ready);
    CHECK(!bridge::capture(p.doc));
    CHECK(p.point(Edge::Up, 80).committed);
    CHECK(p.session.set_opacity(p.doc.target(), 40000) == Verdict::Ready);
    const auto saved = p.state();
    const auto planes = bridge::to_planes(bridge::capture(p.doc).value());
    CHECK(planes.target == saved.target && planes.layers.size() == 2);
    const auto& lower = planes.layers.front();
    const auto& upper = planes.layers.back();
    CHECK(upper.id == saved.target.layer && upper.opacity == 40000);
    // Opacity belongs to the layer. The two half-pressure marks stay separate.
    constexpr auto row = 16 * Page::width;
    CHECK(lower.pixels.at(row + 15).a == 128 && !lower.pixels.at(row + 80).a);
    CHECK(upper.pixels.at(row + 80).a == 128 && !upper.pixels.at(row + 15).a);

    project::Project source{Page::width, Page::height, 144, planes.target.layer,
                            upper.id, 17, {}};
    for (const auto& layer : planes.layers) {
        project::Layer entry{layer.id, layer.visible, layer.opacity, layer.name, {}};
        for (auto pixel : layer.pixels)
            entry.rgba.insert(entry.rgba.end(), {pixel.r, pixel.g, pixel.b, pixel.a});
        source.layers.push_back(std::move(entry));
    }
    std::vector<std::uint8_t> bytes;
    CHECK(project::encode(source, bytes) == project::Error::None && !bytes.empty());
    std::filesystem::path dir;
    {
        Scratch scratch;
        dir = scratch.dir;
        const auto path = dir / "first.slpj";
        const auto count = static_cast<std::streamsize>(bytes.size());
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), count);
        out.close();
        CHECK(out && std::filesystem::file_size(path) == bytes.size());
        std::ifstream in(path, std::ios::binary);
        std::vector<std::uint8_t> copy(bytes.size());
        CHECK(in.read(reinterpret_cast<char*>(copy.data()), count) && copy == bytes);
        project::Project opened;
        CHECK(project::decode(copy, opened) == project::Error::None && opened == source);
        copy.back() ^= 1;
        CHECK(project::decode(copy, opened) == project::Error::ChecksumMismatch);
        CHECK(opened == source && p.state() == saved);
    }
    CHECK(!std::filesystem::exists(dir));
}
} // namespace

int main(int argc, char** argv) {
    using namespace uiqa;
    const std::string_view name = argc == 2 ? argv[1] : "";
    if (name == "--check-ownership") {
        constexpr qa::Case stamped[]{{"duplicate move", duplicate_move}, {"disconnect", disconnect}};
        const bool mixed = qa::run_input_mix_checks(std::cout);
        return qa::run_cases(std::cout, stamped) && mixed ? 0 : 1;
    }
    static constexpr qa::Case files[]{{"file", file}, {"psd", psd_path}};
    const std::span<const qa::Case> suites[]{memory_cases(), files};
    for (auto cases : suites)
        for (const auto& test : cases)
            if (name == test.name) return qa::run_cases(std::cout, {&test, 1}) ? 0 : 1;
    std::cerr << "usage: uiqa --check-ownership";
    for (auto cases : suites)
        for (const auto& test : cases) std::cerr << " | " << test.name;
    std::cerr << '\n';
    return 2;
}
