// SPDX-License-Identifier: Apache-2.0
#include "modules/integration/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <string_view>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using Clock = std::chrono::steady_clock;
using Samples = std::vector<double>;
struct Stats {
    Samples down, move, middle, up, undo;
    std::size_t history{}, tiles{};
};
enum Mode { Closed, Open, Pending, Arrival };

void stroke(Mode mode, Stats& stats, std::vector<std::uint16_t>& reference, bool record) {
    integration::SessionOptions options;
    options.brush.radius = 16;
    integration::Session s(1, 4096, 4096, options);
    const auto& doc = s.document();
    for (int i = 1; i < 8; ++i) CHECK(s.create_layer(doc.target()) == Verdict::Ready);
    const auto target = doc.target();
    if (mode != Closed) CHECK(s.activate(desktop::Control::Assistant) == desktop::Action::Handled);
    constexpr Bounds clip{0, 0, 640, 128};
    integration::RequestId job{};
    if (mode == Pending || mode == Arrival) {
        job = s.prepare({target, integration::Kind::Edit, "offline", "fixture", clip});
        CHECK(job && s.present(job));
        CHECK(s.activate(desktop::Control::Scope) == desktop::Action::Handled);
        CHECK(s.activate(desktop::Control::Send) == desktop::Action::Send);
        CHECK(s.dispatch(job, integration::Consent::Granted));
    }

    const integration::Result reply = integration::Edit{{{50, 30, 1, 65535}}};
    const auto canvas = s.workspace().layout().canvas();
    std::vector<std::uint16_t> pixels(640 * 128, 65535);
    const rendering::Gray16View view{clip, pixels, 640};
    for (int i = 0; i <= 97; ++i) {
        using input::Action;
        const auto edge = !i ? Action::Down : i == 97 ? Action::Up : Action::Update;
        const int x = 32 + i * 6, y = 48 + (i % 32 < 16 ? i % 32 : 32 - i % 32);
        const input::PointerInput packet{input::Source::Pen, 7, edge, canvas.x + x,
                                        canvas.y + y, true, edge != Action::Up, 512};
        const auto start = Clock::now();
        const bool received = mode == Arrival && i == 48 && s.receive(job, target, reply);
        const auto result = s.pointer(packet);
        const auto damage = s.render(view, result.value().damage, clip);
        const double us = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
        CHECK(received == (mode == Arrival && i == 48));
        CHECK(result->verdict == Verdict::Ready && result->committed == (edge == Action::Up));
        if (edge != Action::Up)
            CHECK(!damage.empty() && pixels[static_cast<std::size_t>(640 * y + x)] != 65535);
        if (record) {
            auto& samples = !i ? stats.down : edge == Action::Up ? stats.up : stats.move;
            samples.push_back(us);
            if (i == 48) stats.middle.push_back(us);
        }
    }
    if (reference.empty()) {
        for (int y = 0; y < clip.bottom; ++y) for (int x = 0; x < clip.right; ++x)
            reference.push_back(doc.layers().sample_gray(x, y));
    }
    CHECK(reference == pixels && doc.undo_depth() == 1 && !doc.drawing());
    stats.history = doc.history_bytes();
    stats.tiles = doc.layers().canvas(target.layer).tile_count();
    const auto start = Clock::now();
    const auto action = s.key(desktop::Key::Undo);
    const auto undone = s.undo();
    const auto damage = s.render(view, undone.damage, clip);
    const double us = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
    CHECK(action == desktop::Action::Undo && undone.committed && !damage.empty());
    CHECK(!doc.undo_depth() && doc.redo_depth() == 1 && !doc.layers().canvas(target.layer).tile_count());
    CHECK(std::ranges::all_of(pixels, [](auto pixel) { return pixel == 65535; }));
    if (record) stats.undo.push_back(us);
}

void report(std::string_view name, Samples& samples) {
    std::ranges::sort(samples);
    const auto n = samples.size();
    std::cout << ' ' << name << " n=" << n << " p50=" << samples[(n - 1) / 2]
              << " p95=" << samples[(95 * n - 1) / 100] << " max=" << samples.back() << '\n';
}
} // namespace

int main() try {
    std::array<Stats, 4> stats;
    std::vector<std::uint16_t> reference;
    for (int round = 0; round < 68; ++round) for (int step = 0; step < 4; ++step) {
        const auto mode = static_cast<Mode>((round + step) % 4);
        stroke(mode, stats[mode], reference, round >= 4);
    }
    std::cout << std::fixed << std::setprecision(2) << "Synthetic pointer + dirty render (us)\n";
    constexpr std::array modes{"closed", "open", "pending", "arrival"};
    for (std::size_t i = 0; i < stats.size(); ++i) {
        auto& row = stats[i];
        std::cout << modes[i] << " history_bytes=" << row.history << " tiles=" << row.tiles << '\n';
        report("down", row.down);
        report("update", row.move);
        report("update48", row.middle);
        report("up", row.up);
        report("undo", row.undo);
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
