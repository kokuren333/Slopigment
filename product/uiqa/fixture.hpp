// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/integration/module.hpp"
#include "modules/qa/module.hpp"
#include "product/shared/surface.hpp"
#include "test_support.hpp"
#include <cstdint>
#include <optional>
#include <span>

namespace uiqa {
using namespace slopigment;
using namespace slopigment::studio;
using desktop::Control;
using desktop::Key;
using Command = desktop::Action;
using Edge = input::Action;
using Source = input::Source;
using integration::Consent;
using Modal = surface::Event;

struct Page {
    static constexpr int width = 128, height = 48;
    static constexpr Bounds sheet{0, 0, width, height};
    integration::Session session{91, width, height};
    const core::Document& doc = session.document();
    const desktop::Workspace& ui = session.workspace();

    qa::Snapshot state() const {
        CHECK(ui.target() == doc.target() && ui.drawing() == doc.drawing());
        return qa::snapshot(doc.layers(), doc.target(), doc.undo_depth());
    }

    Command click(Control control) {
        const auto& layout = ui.layout();
        const auto b = layout.bounds(control);
        CHECK(b.visible());
        const auto hit = layout.hit_test(b.x + b.width / 2, b.y + b.height / 2);
        CHECK(hit == control);
        return session.activate(*hit);
    }

    input::PointerInput packet(Edge edge, int x, std::optional<unsigned> pressure = 512,
                               std::uint32_t id = 7, Source source = Source::Pen) const {
        const auto b = ui.layout().canvas();
        return {source, id, edge, b.x + x, b.y + 16, true,
                edge == Edge::Down || edge == Edge::Update, pressure};
    }

    core::Result point(Edge edge, int x, std::optional<unsigned> pressure = 512) {
        const auto result = session.pointer(packet(edge, x, pressure));
        CHECK(result && result->verdict == Verdict::Ready);
        return *result;
    }

    void dot(int x) {
        CHECK(!point(Edge::Down, x).damage.empty());
        CHECK(point(Edge::Up, x).committed);
    }
};

void prompt();
void workbench_path();
void f8();
void psd_path();
void consent();
void review();
std::span<const qa::Case> memory_cases();
} // namespace uiqa
