// SPDX-License-Identifier: Apache-2.0
#include "modules/latency/module.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace slopigment::studio::latency {
namespace {
using enum Phase;

PressureCurve calibration(Profile profile) {
    switch (profile) {
    case Profile::Normal: return {};
    case Profile::Light: return {{102, 512, 922}};
    case Profile::Firm: return {{410, 512, 922}};
    }
    throw std::invalid_argument("unknown pressure profile");
}

// Number contacts and their packets independently of document revisions.
struct Pen {
    std::vector<Step>& steps;
    input::PacketStamp stamp{1, 0, 0};

    void point(Phase phase, int x, int y, std::optional<unsigned> raw) {
        using input::Action;
        const bool down = phase == Down || phase == DryDown;
        const bool up = phase == Up || phase == DryUp;
        const auto action = down ? Action::Down : up ? Action::Up :
                            phase == Cancel ? Action::Cancel : Action::Update;
        if (down) {
            ++stamp.contact;
            stamp.sequence = 0;
        }
        if (phase != Hover) ++stamp.sequence;
        const bool contact = !up && phase != Hover && phase != Cancel;
        steps.push_back({phase, {input::Source::Pen, 7, action, x, y, true, contact,
                                 raw, true, phase == Hover ? input::PacketStamp{} : stamp}});
    }
};

void contact(Pen& pen) {
    pen.point(Hover, 4, 16, 1024);
    pen.point(DryDown, 6, 16, 0);
    pen.point(Wait, 8, 16, std::nullopt);
    pen.point(DryUp, 10, 16, 1024);
    pen.point(DryDown, 12, 16, std::nullopt);
    pen.point(Wait, 16, 16, 0);
    pen.point(First, 24, 16, 1);
    pen.point(Move, 32, 16, 512);
    const auto duplicate = pen.steps.back().packet;
    pen.steps.push_back({Ignored, duplicate});
    auto foreign = duplicate;
    ++foreign.pointer;
    ++foreign.stamp.sequence;
    foreign.action = input::Action::Cancel;
    pen.steps.push_back({Ignored, foreign});
    pen.point(Move, 48, 16, 512);
    pen.point(Gap, 60, 16, 0);
    pen.point(Resume, 72, 16, 768);
    pen.point(Gap, 84, 16, std::nullopt);
    pen.point(Resume, 96, 16, 1024);
    pen.point(Up, 112, 16, 1024);
    pen.point(Hover, 120, 16, 1024);
}

void short_lines(Pen& pen) {
    for (unsigned i = 0; i < 20; ++i) {
        const int y = 16 + 16 * static_cast<int>(i);
        pen.point(DryDown, 4, y, 0);
        for (unsigned j = 0; j < i % 4; ++j) pen.point(Wait, 8, y, 0);
        // Hold pressure within a line to isolate the footprint from opacity.
        pen.point(First, 16, y, i + 1);
        pen.point(Move, 32, y, i + 1);
        pen.point(Move, 48, y, i + 1);
        pen.point(Up, 64, y, 0);
    }
}

void cancellation(Pen& pen) {
    // Establish real history, overwrite old ink and visit fresh tiles.
    pen.point(Down, 24, 32, 256);
    pen.point(Up, 24, 32, 0);
    pen.point(Down, 24, 32, 512);
    pen.point(Move, 90, 32, 768);
    pen.point(Gap, 112, 32, 0);
    pen.point(Resume, 24, 32, 512);
    pen.point(Gap, 128, 32, std::nullopt);
    pen.point(Resume, 176, 64, 1024);
    pen.point(Move, 232, 72, 512);
    pen.point(Cancel, 232, 72, 0);
}

// Five smooth oscillations, entirely integer arithmetic. Every sparse point
// has exactly the same position and pressure as its dense counterpart.
int curve_y(int offset) {
    constexpr std::int64_t span = 384;
    constexpr auto scale = span * span * span;
    const auto phase = offset % (2 * span);
    const auto t = std::min(phase, 2 * span - phase);
    const auto rise = 192 * t * t * (3 * span - 2 * t);
    return 2048 - 96 + static_cast<int>((rise + scale / 2) / scale);
}

void traverse(Pen& pen, Trace trace) {
    // Match stroke_bench's horizontal travel, margins and sample strides.
    constexpr int length = 4096 - 2 * 128;
    const bool straight = trace == Trace::LineDense || trace == Trace::LineSparse;
    const int stride = trace == Trace::LineSparse ? 64 : trace == Trace::CurveSparse ? 12 : 1;
    for (int i = 0; i <= length; i += stride) {
        const int y = straight ? 2048 : curve_y(i);
        const auto raw = straight ? 512u : 64u + static_cast<unsigned>(std::min(i, length - i) / 2);
        pen.point(i ? Move : Down, 128 + i, y, raw);
    }
    pen.point(Up, 128 + length, straight ? 2048 : curve_y(length), 0);
}
} // namespace

Fixture fixture(Replay command) {
    Fixture f{128, 48, 1, {}, calibration(command.profile), {}};
    Pen pen{f.steps};
    switch (command.trace) {
    case Trace::Contact: contact(pen); break;
    case Trace::Ramp:
        f.width = 1056;
        for (int i = 1; i < 256; ++i)
            pen.point(i == 1 ? Down : Move, 16 + i * 4, 16,
                      static_cast<unsigned>(8 * std::min(i, 256 - i)));
        pen.point(Up, 1050, 16, 0);
        break;
    case Trace::ShortLines:
        f.height = 336;
        f.brush.radius = 3;
        short_lines(pen);
        break;
    case Trace::Cancel:
        f.width = 256;
        f.height = 96;
        f.brush.radius = 4;
        cancellation(pen);
        break;
    case Trace::LineDense:
    case Trace::LineSparse:
    case Trace::CurveDense:
    case Trace::CurveSparse:
    case Trace::CurveThin:
        f.width = f.height = 4096;
        f.ink_layers = 8;
        f.brush.radius = command.trace == Trace::CurveThin ? 1 : 16;
        // The straight pair shares an exact one-pixel stamping grid.
        if (command.trace == Trace::LineDense || command.trace == Trace::LineSparse)
            f.brush.spacing = 1;
        traverse(pen, command.trace);
        break;
    default: throw std::invalid_argument("unknown pen trace");
    }
    return f;
}

std::string_view name(Trace trace) {
    constexpr std::array names{"contact", "ramp", "short_lines", "cancel", "line_dense",
                               "line_sparse", "curve_dense", "curve_sparse", "curve_thin"};
    return names.at(static_cast<std::size_t>(trace));
}
std::string_view name(Profile profile) {
    constexpr std::array names{"normal", "light", "firm"};
    return names.at(static_cast<std::size_t>(profile));
}
std::string_view name(Phase phase) {
    constexpr std::array names{"hover", "dry_down", "wait", "dry_up", "down", "first",
                               "move", "gap", "resume", "ignored", "up", "cancel"};
    return names.at(static_cast<std::size_t>(phase));
}
} // namespace slopigment::studio::latency
