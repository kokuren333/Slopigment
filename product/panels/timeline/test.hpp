// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "product/panels/timeline/detail.hpp"
#include "test_support.hpp"
#include "tools/assistant/json.hpp"
#include <cassert>
#include <cstdint>

#ifdef NDEBUG
#error "Assertions are required in dock_timeline, including Release"
#endif

namespace slopigment::studio::dockui::timeline::tests {
struct Fixture {
    integration::Session session{101, 32, 32};
    workbench::Workspace workspace{session};
    Context context{session, workspace, session.document().target()};
    Tools tools;
    Timeline panel;

    Snapshot state() const {
        auto s = panel.inspect(context);
        CHECK(s);
        return std::move(*s);
    }
    void sync() {
        workspace.sync();
        context.target = session.document().target();
    }
    void ink(int x, int y, std::uint16_t strength = 65535) {
        CHECK(session.mapped_ink({Event::Begin, 1, {x, y, strength, true}}, {2}).verdict == Verdict::Ready);
        CHECK(session.mapped_ink({Event::End, 1, {}}, {}).committed);
        sync();
    }
    Request request(Command cmd) const {
        return {context.target, state().revision, std::move(cmd)};
    }
    void apply(Command command, Origin origin = Origin::Automation) {
        const auto r = panel.execute(context, origin, request(std::move(command)));
        CHECK(r.verdict == Verdict::Ready && r.consumed && r.changed);
    }
    void reject(Command cmd, Verdict reason = Verdict::Invalid) {
        const auto before = state();
        const auto r = panel.execute(context, Origin::Assistant, request(std::move(cmd)));
        CHECK(r.verdict == reason && r.consumed && !r.changed);
        CHECK(state() == before);
    }
};
void ui_tests();
} // namespace slopigment::studio::dockui::timeline::tests
