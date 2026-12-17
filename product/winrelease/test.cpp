// SPDX-License-Identifier: Apache-2.0
#include "product/shared/surface.hpp"
#include "test_support.hpp"

// Rehearse the input contract used by the release without an OS window.
int main() {
    using namespace slopigment::studio;
    using namespace desktop;
    Workspace work;
    CHECK(work.set_target({1, 0, 1}));
    CHECK(work.key(Key::Eraser) == Action::Handled);
    CHECK(work.key(Key::Next) == Action::Handled);
    const auto restore = static_cast<surface::Id>(work.focus()) + 1;
    surface::Overlay overlay;
    const auto paper = work.layout().canvas();
    CHECK(overlay.open({{42, paper}}, restore));
    CHECK(overlay.route({surface::Event::Down, paper.x, paper.y, 7}).consumed);
    work.result_arrived();
    CHECK(overlay.open({{43, paper}})); // Rebuilding cancels a pressed command.
    const auto up = overlay.route({surface::Event::Up, paper.x, paper.y, 7});
    CHECK(up.consumed && !up.invoke);
    CHECK(overlay.route({surface::Event::Escape}).dismissed && overlay.focus() == restore);
    CHECK(static_cast<surface::Id>(work.focus()) + 1 == restore);
    CHECK(!overlay.route({surface::Event::Down, paper.x, paper.y, 7}).consumed);
    CHECK(work.tool() == Control::Eraser && work.key(Key::Brush) == Action::Handled);
    CHECK(work.route({Event::Begin, 7, {0, 0, 0, true}}));
    CHECK(work.key(Key::Eraser) == Action::Ignored);
    CHECK(work.route({Event::Move, 7, {1, 0, 32768, true}}));
    CHECK(work.tool() == Control::Brush && work.owner() == 7);
    CHECK(work.route({Event::Cancel, 7, {}}) && !work.drawing());
    work.set_history(true, true);
    CHECK(work.key(Key::Undo) == Action::Undo && work.key(Key::Redo) == Action::Redo);
}
