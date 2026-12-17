// SPDX-License-Identifier: Apache-2.0
#include "detail.hpp"
#include <array>
#include <cmath>

namespace slopigment::studio::dockui::manga {
namespace {
constexpr std::uint32_t default_dpi = 300;

double short_edge_mm(const LayerModel& layers) {
    return std::min(layers.width(), layers.height()) * 25.4 / default_dpi;
}

Status readiness(const Context& context) {
    const auto& doc = context.session.document();
    switch (check_proposal(doc.target(), context.target,
                           context.busy || context.workspace.inking() || doc.drawing())) {
    case Verdict::Invalid: return Status::Invalid;
    case Verdict::Stale: return Status::Stale;
    case Verdict::Busy: return Status::Busy;
    case Verdict::Ready: break;
    }
    return doc.check(context.target) == Verdict::Ready ? Status::Ok : Status::Locked;
}

void restore_selection(const panels::Layout& page, Hit& hit) {
    if (find_id(page.panels, hit.id) != page.panels.end()) hit.part = Part::Panel;
    else if (find_id(page.divisions, hit.id) != page.divisions.end()) hit.part = Part::Division;
    else hit = {Part::Panel, page.panels.front().id};
}
} // namespace

std::string_view operation_guide() noexcept { return guide_json; }

std::optional<Reading> assess_order(const panels::Layout& page,
                                   std::span<const PanelId> visits,
                                   std::optional<std::uint64_t> elapsed_ms) {
    std::array<bool, panels::Editor::max_panels> seen{};
    if (page.panels.empty() || page.panels.size() > seen.size()) return {};
    Reading score{};
    score.elapsed_ms = elapsed_ms;
    for (const auto id : visits) {
        const auto it = find_id(page.panels, id);
        if (it == page.panels.end()) return {};
        auto& visited = seen[static_cast<std::size_t>(it - page.panels.begin())];
        if (visited) {
            ++score.revisits;
            continue;
        }
        visited = true;
        if (page.panels[score.visited].id != id) ++score.out_of_order;
        ++score.visited;
    }
    score.complete = score.visited == page.panels.size();
    return score;
}

Draft::Draft(const LayerModel& layers, Target host)
    : editor(layers, {host.document, 0, host.layer},
             {default_dpi, {}, std::min(1.0, short_edge_mm(layers) / 12.0)}),
      normal(std::min(2.0, std::floor(short_edge_mm(layers) / 5.0) * 0.5)), gap(normal) {
    const auto token = editor.state().token;
    saved = visible = editor.execute(token, Origin::Human, panels::Inspect{}, {token.target}).layout;
}

const panels::Division* Draft::division() const {
    if (selection.part != Part::Division) return nullptr;
    const auto it = find_id(visible->divisions, selection.id);
    return it == visible->divisions.end() ? nullptr : &*it;
}

double Draft::gutter() const {
    const auto* d = division();
    return d ? d->cut.gutter_mm : gap;
}

bool Draft::mergeable() const {
    const auto* d = division();
    const auto& leaves = visible->panels;
    return d && find_id(leaves, d->low) != leaves.end() && find_id(leaves, d->high) != leaves.end();
}

panels::Reply Draft::apply(Origin origin, const panels::Command& command) {
    // The adapter checks the live host independently. Only the draft editor
    // owns this monotonically increasing local revision.
    const auto old = editor.state();
    auto reply = editor.execute(old.token, origin, command, {old.token.target});
    if (reply.status != Status::Ok || old.token == reply.state.token) return reply;
    if (!old.owner && reply.state.owner) before = selection;
    visible = reply.layout;
    if (!reply.state.owner) saved = visible;

    if (const auto* split = std::get_if<panels::Split>(&command))
        selection = {Part::Division, split->panel};
    if (const auto* adjust = std::get_if<panels::Adjust>(&command))
        selection = {Part::Division, adjust->division};
    if (const auto* merge = std::get_if<panels::Merge>(&command))
        selection = {Part::Panel, merge->division};
    if (std::holds_alternative<panels::Cancel>(command)) selection = before;
    restore_selection(*visible, selection);
    return reply;
}

Reading MangaPanel::Impl::reading() const {
    return assess_order(displayed(), visits).value_or(Reading{});
}

const LayoutPtr& MangaPanel::Impl::displayed_page() const {
    if (press && press->staged && press->invalid) return press->initial;
    return comparing ? draft->saved : draft->visible;
}

Hit MangaPanel::Impl::displayed_selection() const {
    if (press && press->staged && press->invalid) return press->selection;
    auto selection = draft->selection;
    restore_selection(displayed(), selection);
    return selection;
}

void MangaPanel::Impl::reset_checks() {
    comparing = recording = false;
    reading_cursor.reset();
    visits.clear();
    area.reset();
    notice.clear();
}

panels::Reply MangaPanel::Impl::apply(Origin origin, const panels::Command& command) {
    const auto old = token();
    auto reply = draft->apply(origin, command);
    if (old != token()) reset_checks();
    return reply;
}

void MangaPanel::Impl::abort_press() {
    if (press && press->staged) {
        const auto& p = *press;
        // If the gesture started on a proposal, only reverse this gesture.
        // Capture excludes intervening writers, so a new cut still has two
        // leaf children. Moving a line never changes its descendants' IDs.
        bool restored = false;
        if (p.initial != draft->saved) {
            const auto id = p.hit->id;
            const auto result = p.hit->part == Part::Panel ?
                apply(p.origin, panels::Merge{id}) :
                apply(p.origin, panels::Adjust{id, find_id(p.initial->divisions, id)->cut});
            restored = result.status == Status::Ok && *result.layout == *p.initial;
            if (restored) draft->selection = p.selection;
        }
        // Also safe after layer loss or exhaustion of the editor's limits.
        if (!restored) apply(Origin::Human, panels::Cancel{});
    }
    press.reset();
    notice.clear();
}

Status MangaPanel::Impl::bind(const Context& context) {
    const auto& doc = context.session.document();
    if (&context.workspace.session() != &context.session) {
        if (document == &doc) abort_press();
        return Status::Invalid;
    }
    const auto live = doc.target();
    if (document != &doc || bound.document != live.document) {
        // Never dereference the previous document on a change of session.
        press.reset();
        layers.clear();
        draft = nullptr;
        bound = {};
        mode = Mode::Edit;
        guide = Guide::Spread;
        document = &doc;
    }
    if (bound != live) {
        abort_press();
        if (draft && draft->pending()) draft->apply(Origin::Human, panels::Cancel{});
        draft = nullptr;
        reset_checks();
        actions.clear();
        presented = {};
        if (bound.layer && bound.layer != live.layer) {
            // An ink history traversal may have removed a layer permanently.
            const auto& stack = doc.layers();
            std::erase_if(layers, [&](const auto& item) {
                for (std::size_t i = 1; i < stack.layer_count(); ++i)
                    if (stack.layer_at(i).id == item.first) return false;
                return true;
            });
        }
        bound = live;
    }
    const auto status = readiness(context);
    if (status != Status::Ok) {
        abort_press();
        return status;
    }
    if (!draft) draft = &layers.try_emplace(live.layer, doc.layers(), live).first->second;
    return Status::Ok;
}

MangaPanel::MangaPanel() : impl_(std::make_unique<Impl>()) {}
MangaPanel::~MangaPanel() = default;
gui::Text MangaPanel::title() const { return u8"コマ割り"; }

std::optional<Snapshot> MangaPanel::inspect(const Context& context) {
    auto& ui = *impl_;
    if (ui.bind(context) != Status::Ok) return {};
    const auto& d = *ui.draft;
    const auto state = d.editor.state();
    return Snapshot{ui.token(), state.token.target.revision, state.owner,
                    state.undo_depth, state.redo_depth,
                    d.saved, d.pending() ? d.visible : nullptr, ui.displayed_page(),
                    ui.displayed_selection(), d.percent, d.gap,
                    ui.mode, ui.guide, ui.comparing, ui.press.has_value(), ui.recording,
                    ui.reading(), ui.reading_cursor, ui.area};
}

Reply MangaPanel::execute_named(const Context& context, Token expected, Origin origin,
                               std::string_view id, std::uint32_t version,
                               const panels::Command& command) {
    auto& ui = *impl_;
    if (ui.document && ui.document != &context.session.document())
        return {Status::Stale, {}, {}, {}};
    if (const auto status = ui.bind(context); status != Status::Ok)
        return {status, {}, {}, {}};
    const auto current = ui.token();
    if (current != expected) return {Status::Stale, current, {}, {}};
    if (ui.press) return {Status::Busy, current, {}, {}};
    if (command.valueless_by_exception()) return {Status::Invalid, current, {}, {}};
    const auto& operation = panels::operations()[command.index()];
    if (operation.id != id || operation.version != version)
        return {Status::Unsupported, current, {}, {}};
    const auto reply = ui.apply(origin, command);
    if (current != ui.token()) {
        ui.actions.clear();
        ui.presented = {}; // re-present before accepting another GUI event
    }
    return {reply.status, ui.token(), reply.layout, reply.hit};
}

View MangaPanel::render(const Context& context, const Tools&, Rect bounds, int dpi) {
    return impl_->render(context, bounds, dpi);
}

Result MangaPanel::route(Context& context, Tools&, const Input& input) {
    return impl_->route(context, input);
}

} // namespace slopigment::studio::dockui::manga

namespace slopigment::studio::dockui {
Ptr make_manga() { return std::make_unique<manga::MangaPanel>(); }
} // namespace slopigment::studio::dockui
