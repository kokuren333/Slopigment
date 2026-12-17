// SPDX-License-Identifier: Apache-2.0
#include "product/panels/provider/provider.hpp"
#include "product/panels/provider/presentation.hpp"
#include "tools/assistant/json.hpp"
#include <limits>

namespace slopigment::studio::dockui::provider {
namespace {
using C = aiworkspace::Command;
using E = surface::Event;
using surface::Id;
using assistant::Object;
using assistant::Array;

// Indexed by the existing editor command, not by row or visible position.
// The host's public GUI inventory keeps its original IDs and bindings.
constexpr std::string_view names[]{
    "", "provider.text", "provider.consult", "provider.line", "provider.textOnly",
    "provider.layer", "provider.center", "provider.nextModel", "provider.nextEffort",
    "provider.review", "provider.back", "provider.send", "provider.close", "provider.stop",
    "provider.previous", "provider.next", "provider.compare", "provider.reject",
    "provider.accept", "provider.comment", "provider.points", "provider.edit",
    "provider.selectArea", "provider.cancelArea", "provider.generate", "provider.documentArea",
    "provider.placementArea", "provider.transparent", "provider.imageStop", "provider.imageOriginal",
    "provider.imageComposite", "provider.imageReject", "provider.imageAccept"
};
static_assert(std::size(names) == Id(C::ImageAccept)+1);

bool needs_grant(C c) { return c == C::Send || c == C::Accept || c == C::ImageAccept; }
Result refused(Verdict v) {
    return {true,false,v,v == Verdict::Stale ? u8"表示を更新して対象を確認してください" :
                         v == Verdict::Busy ? u8"操作中です" : u8"この操作は実行できません"};
}
bool attached(const Context& context,const aiworkspace::Panel& editor) {
    return &context.session == &editor.session() && &context.workspace.session() == &context.session;
}
bool busy(const Context& context) {
    return context.busy || context.workspace.captured() || context.session.document().drawing() ||
           context.session.workspace().drawing();
}
int local(int coordinate,int origin) {
    return int(std::clamp<std::int64_t>(std::int64_t(coordinate)-origin,-32768,32768));
}
} // namespace

void Bridge::cancel_press() {
    if (press_ && editor_.epoch() == epoch_) (void)editor_.route({E::Cancel});
    press_.reset();
}

View Bridge::render(const Context& context,const Tools&,surface::Rect box,int dpi) {
    View out;
    if (!attached(context,editor_) || !editor_.active() || editor_.image_mode() || !box.visible() ||
        box.width > 32768 || box.height > 32768 || dpi < 48 || dpi > 768 ||
        box.x > std::numeric_limits<int>::max()-box.width ||
        box.y > std::numeric_limits<int>::max()-box.height) {
        cancel_press();
        bounds_ = {};
        available_ = false;
        return out;
    }
    const auto current = context.session.document().target();
    const desktop::Viewport size{box.width,box.height,dpi};
    const bool resized = box != bounds_ || size != editor_.viewport();
    const bool was_available = available_;
    available_ = !busy(context) && current == context.target;
    if (resized || !available_ || current != target_ || epoch_ != editor_.epoch()) cancel_press();
    // A dry contact may end without any document revision change. Retire
    // grants made before the interruption even when no button was pressed.
    if (was_available && !available_ && editor_.epoch()==epoch_ && !editor_.editor().composing())
        (void)editor_.route({E::Cancel});
    if (resized || current != target_) editor_.resize(size);
    editor_.refresh();
    bounds_ = box;
    target_ = current;
    epoch_ = editor_.epoch();
    const auto absolute = [&](surface::Rect local) {
        local.x += box.x;
        local.y += box.y;
        return workbench::intersect(local,box);
    };
    out.paint = editor_.draw(colors(),available_);
    for (auto& d : out.paint) d.bounds = absolute(d.bounds);
    std::erase_if(out.paint,[](const auto& d){ return !d.bounds.visible(); });
    for (auto a : editor_.actions()) {
        a.bounds = absolute(a.bounds);
        if (!a.bounds.visible()) continue;
        const auto c = C(a.id);
        a.enabled &= available_ && !editor_.editor().composing() && (c != C::Send || !stop_) && c != C::Generate;
        out.controls.push_back({a,editor_.label(c),std::string(names[a.id]),editor_.selected(c)});
    }
    return out;
}

Verdict Bridge::check(const Context& context) const {
    if (!attached(context,editor_) || !editor_.active() || editor_.image_mode() || !bounds_.visible()) return Verdict::Invalid;
    if (target_ != context.target || target_ != context.session.document().target() ||
        epoch_ != editor_.epoch()) return Verdict::Stale;
    if (!available_ || busy(context) || editor_.editor().composing()) return Verdict::Busy;
    return Verdict::Ready;
}

Result Bridge::finish(Context& context,aiworkspace::Update out) {
    if (out.send) submission_ = std::move(out.send);
    if (out.stop) {
        if (submission_) submission_.reset();
        else stop_ = out.stop;
    }
    auto damage = editor_.take_damage();
    damage.include(out.change.damage);
    if (!damage.empty()) context.workspace.sync(damage,editor_.preview_id());
    const auto c = C(out.event.invoke);
    if ((c == C::Check && !editor_.review()) || (c == C::Send && !submission_) ||
        (c == C::Accept && !out.change.committed)) return refused(Verdict::Invalid);
    return {out.event.consumed,out.event.invoke != 0 || out.event.dismissed};
}

Result Bridge::route(Context& context,Tools&,const Input& input) {
    auto e = input.event;
    if (!attached(context,editor_)) return refused(Verdict::Invalid);
    if ((e.kind == E::Cancel || e.kind == E::Escape) && editor_.editor().composing()) {
        if (input.origin != Origin::Human) return refused(Verdict::Busy);
        return {true,editor_.cancel_composition()};
    }
    if (e.kind == E::Cancel || (e.kind == E::Escape && press_)) {
        if (press_ && (press_->origin != input.origin ||
            (e.kind == E::Cancel && e.pointer && press_->pointer != e.pointer)))
            return refused(Verdict::Busy);
        const bool held = press_.has_value();
        cancel_press();
        return {true,held};
    }
    if (e.kind == E::Move && !press_) return {};
    if (press_ && (press_->pointer != e.pointer || press_->origin != input.origin ||
                   (e.kind != E::Up && e.kind != E::Move))) return refused(Verdict::Busy);
    auto status = check(context);
    if ((input.expected != Target{} || input.origin != Origin::Human) && input.expected != target_)
        status = Verdict::Stale;
    if (status != Verdict::Ready) {
        cancel_press();
        return refused(status);
    }
    if (e.kind == E::Escape || e.kind == E::Next || e.kind == E::Previous) {
        const auto focus = editor_.focus();
        auto result = finish(context,editor_.route(e));
        result.changed |= editor_.focus() != focus;
        return result;
    }
    const auto c = C(input.id);
    if (c == C::Generate || (needs_grant(c) && input.origin != Origin::Human) || (c == C::Send && stop_)) {
        cancel_press();
        return refused(Verdict::Invalid);
    }
    const auto& controls = editor_.actions();
    const auto it = std::ranges::find(controls,input.id,&surface::Action::id);
    if (e.kind == E::Activate) {
        if (it == controls.end() || !it->enabled) return refused(Verdict::Invalid);
        return finish(context,editor_.invoke(c,editor_.id()));
    }
    e.x = local(e.x,bounds_.x);
    e.y = local(e.y,bounds_.y);
    if (e.kind == E::Down) {
        if (it == controls.end() || !it->enabled || !it->bounds.contains(e.x,e.y))
            return refused(Verdict::Invalid);
        press_ = Press{e.pointer,input.id,input.origin};
    } else if (!press_) return refused(Verdict::Invalid);
    else if (e.kind == E::Up) {
        if (input.id != press_->id || it == controls.end() ||
            (c != C::Text && !it->bounds.contains(e.x,e.y))) {
            cancel_press();
            return refused(Verdict::Invalid);
        }
        press_.reset();
    } else if (e.kind != E::Move) return refused(Verdict::Invalid);
    const auto focus = editor_.focus();
    const auto selection = editor_.editor().selection();
    auto result = finish(context,editor_.route(e));
    result.changed |= editor_.focus() != focus || editor_.editor().selection() != selection;
    return result;
}

std::optional<aiworkspace::Submission> Bridge::take_submission(const Context& context) {
    if (!submission_ || !attached(context,editor_) || busy(context)) return {};
    if (context.target != context.session.document().target()) return {};
    auto data = std::exchange(submission_,{});
    if (data->request().id != editor_.id() || editor_.page() != aiworkspace::Page::Running) return {};
    if (data->request().scope.target != editor_.session().document().target() ||
        data->review()->catalog_revision != editor_.editor().catalog().revision) {
        (void)editor_.fail(editor_.id(),u8"原稿またはモデル一覧が更新されました");
        return {};
    }
    return data;
}

integration::RequestId Bridge::take_stop() { return std::exchange(stop_,0); }

std::string Bridge::operations_json() const {
    Array operations;
    Object catalog;
    const Object target{{"document",target_.document},{"revision",target_.revision},{"layer",target_.layer}};
    const auto append = [&](std::string_view op,gui::View label,bool enabled,bool grant,Object args = {}) {
        Object example{{"version",1},{"op",op},{"ifTarget",target},{"epoch",epoch_},
                       {"request",editor_.id()},{"args",std::move(args)}};
        operations.emplace_back(Object{{"op",op},{"label",gui::bytes(label)},{"enabled",enabled},
                                      {"hostGrant",grant},{"example",std::move(example)}});
    };
    if (available_ && bounds_.visible() && editor_.active() && epoch_ == editor_.epoch() &&
        target_ == editor_.session().document().target() && !press_ && !editor_.editor().composing()) {
        for (const auto& a : editor_.actions()) {
            const auto c = C(a.id);
            append(names[a.id],editor_.label(c),a.enabled && (c != C::Send || !stop_) && c != C::Generate,needs_grant(c));
        }
        if (const auto* model = editor_.offer(); model && editor_.page()==aiworkspace::Page::Draft &&
            !editor_.selecting()) {
            const auto& offers = editor_.editor().catalog();
            Array choices,levels;
            for (const auto& row : offers.models) {
                if (aiworkspace::usable(row))
                    choices.emplace_back(Object{{"model",row.id},{"images",row.accepts_images},
                                                {"defaultEffort",row.default_effort}});
            }
            for (const auto& level : model->efforts) levels.emplace_back(level);
            catalog = {{"revision",offers.revision},{"choices",std::move(choices)},
                       {"model",model->id},{"effort",editor_.effort()},{"efforts",std::move(levels)}};
            append("provider.configure",u8"モデルと推論強度を指定",true,false,
                   {{"revision",offers.revision},{"model",model->id},{"effort",editor_.effort()}});
        }
        if (editor_.editing())
            append("provider.insert",u8"依頼文を入力",true,false,{{"text","余白の取り方を相談したい"}});
        if (editor_.selecting()) {
            const auto& layers = editor_.session().document().layers();
            append("provider.area",u8"矩形を確定",true,false,
                   {{"left",0},{"top",0},{"right",std::min(96,layers.width())},
                    {"bottom",std::min(96,layers.height())}});
        }
    }
    return assistant::dump(Object{{"version",1},{"scope","local"},{"catalog",std::move(catalog)},
                                  {"operations",std::move(operations)}});
}

Result Bridge::apply(Context& context,std::string_view json,Grant permission) {
    if (const auto status = check(context); status != Verdict::Ready) return refused(status);
    if (press_) return refused(Verdict::Busy);
    if (json.size() > assistant::max_line) return refused(Verdict::Invalid);
    try {
        const auto call = assistant::parse(json);
        const auto& source = call.at("ifTarget");
        const auto& args = call.at("args");
        const auto& op = call.at("op").str();
        if (call.obj().size()!=6 || call.at("version")!=1 || source.obj().size()!=3 || !args.object())
            return refused(Verdict::Invalid);
        const Target expected{source.at("document").u64(),source.at("revision").u64(),source.at("layer").u64()};
        if (expected != target_ || call.at("request").u64() != editor_.id() ||
            call.at("epoch").u64() != epoch_) return refused(Verdict::Stale);
        if (op == "provider.configure" && args.obj().size()==3) {
            if (args.at("revision").u64() != editor_.editor().catalog().revision)
                return refused(Verdict::Stale);
            if (editor_.configure(args.at("revision").u64(),args.at("model").str(),args.at("effort").str()))
                return {true,true};
        } else if (op == "provider.insert" && args.obj().size()==1 && editor_.editing()) {
            const auto& text = args.at("text").str();
            if (!text.empty() && editor_.insert(text)) return {true,true};
        } else if (op == "provider.area" && args.obj().size()==4 && editor_.selecting()) {
            if (editor_.set_area({args.at("left").as_int(),args.at("top").as_int(),
                                  args.at("right").as_int(),args.at("bottom").as_int()})) return {true,true};
        } else if (args.obj().empty()) {
            for (const auto& a : editor_.actions()) {
                if (!a.enabled || names[a.id] != op) continue;
                const auto c = C(a.id);
                if (c == C::Generate || (c == C::Send && stop_) ||
                    (needs_grant(c) && permission != Grant{target_,epoch_,editor_.id(),c}))
                    return refused(Verdict::Invalid);
                return finish(context,editor_.invoke(c,editor_.id()));
            }
        }
    } catch (const assistant::Failure&) {
    } catch (const std::bad_variant_access&) {}
    return refused(Verdict::Invalid);
}
} // namespace slopigment::studio::dockui::provider
