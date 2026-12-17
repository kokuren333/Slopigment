// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/aiworkspace/protocol.hpp"
#include "product/aiworkspace/controller.hpp"
#include "product/generation/generationui/review.hpp"
#include "product/shared/surface.hpp"
#include "modules/transform/module.hpp"
#include <functional>

namespace slopigment::studio::gui { class App; }
namespace slopigment::studio::aiworkspace {

enum class Page { Draft, Confirm, Running, Result };
enum class Command : surface::Id {
    Text = 1, Consult, Correct, TextOnly, Layer, Center, Model, Effort, Check,
    Back, Send, Close, Stop, Earlier, Later, Compare, Reject, Accept, Comment, Points, Edit, SelectArea, CancelArea,
    Generate, DocumentArea, PlacementArea, Transparent, ImageStop, ImageOriginal, ImageComposite,
    ImageReject, ImageAccept,
    Paint, Retouch, Background, Canvas, Document, Composite, Attach, Remove1, Remove2, Remove3
};

// Window-local feedback. No prompt, reply, image, provider identifier or
// inferred artistic judgement is retained in the decision record.
enum class Decision { Accepted, Rejected, Cancelled, Stale, Failed };
enum class Reason { Unspecified, DocumentChanged, CatalogChanged, Drawing, DeliveryFailed };
struct Outcome {
    api::RequestId request{};
    Decision decision{};
    Reason reason{};
};

struct Update {
    surface::Result event;
    std::optional<Submission> send{};
    api::RequestId stop{};
    core::Result change{Verdict::Invalid};
    bool launch_image{}, stop_image{};
};

// One event thread. No I/O. While active, route input here before any canvas
// gestures or shortcuts. Only a successful Send returns a detached request.
class Panel {
    using Rect = surface::Rect;
    using Id = surface::Id;
    using Mode = prompt::Mode;
    using Scope = prompt::Scope;
    using C = Command;
    using E = surface::Event;
public:
    // Measure a single editor unit at the supplied pixel size.
    using Measure = std::function<int(std::string_view, int)>;
    explicit Panel(api::Session& session, Measure measure = {}, bool studio = false, bool cli = false)
        : session_(session), flow_(session), cli_(cli), measure_(std::move(measure)) {
        if (studio) studio_.emplace(session);
    }
    ~Panel() { if (flow_.id()) (void)session_.cancel(flow_.id()); }

    bool active() const { return overlay_.active(); }
    const api::Session& session() const { return session_; }
    desktop::Viewport viewport() const { return view_; }
    std::uint64_t epoch() const { return epoch_; }
    std::optional<Outcome> last_outcome() const { return outcome_; }
    Id focus() const { return overlay_.focus(); }
    Page page() const { return page_; }
    api::RequestId id() const { return image_.review ? image_.review->id : hosted() ? studio_->id() : flow_.id(); }
    bool image_mode() const { return mode_ == C::Generate; }
    const generation::ui::Review* image_review() const { return image_.review ? &*image_.review : nullptr; }
    const prompt::Review* review() const { return hosted() ? studio_->review() : flow_.review(); }
    const Studio* studio() const { return studio_ ? &*studio_ : nullptr; }
    bool selecting() const { return selecting_; }
    bool creating() const { return mcp_ && mode_>=C::Paint && mode_<=C::Canvas; }
    Command mode() const { return mode_; }
    bool include_composite() const { return creating() && composite_; }
    std::optional<Bounds> rectangle() const {
        if (!selection_ || scope_!=Scope::Rectangle) return {};
        return selection_->state().committed.source;
    }
    void reference_status(std::size_t count, bool loading, std::u8string note = {}) {
        references_=std::min<std::size_t>(3,count);
        loading_=loading;
        note_=std::move(note);
        if (active() && page_==Page::Draft) layout();
    }
    const prompt::Model* offer() const { return choices_.empty() ? nullptr : choices_[model_]; }
    std::string_view effort() const {
        return choices_.empty() ? std::string_view{} : model().efforts[effort_];
    }
    // Select by the exact values from a single discovery. A failed choice
    // must not leave a partially changed model, strength or draft.
    [[nodiscard]] bool configure(std::uint64_t revision, std::string_view name, std::string_view level) {
        if (!active() || page_ != Page::Draft || selecting_ || contact_ || editor_.composing() ||
            session_.document().drawing() || revision != editor_.catalog().revision) return false;
        const auto m = std::ranges::find_if(choices_,[&](const auto* row){return row->id==name;});
        if (m == choices_.end()) return false;
        const auto& levels = (*m)->efforts;
        const auto e = std::ranges::find(levels,level);
        if (e == levels.end()) return false;
        model_ = std::size_t(m-choices_.begin());
        effort_ = std::size_t(e-levels.begin());
        note_.clear();
        layout();
        return true;
    }
    [[nodiscard]] bool set_area(Bounds area) {
        if (!selecting_ || contact_ || session_.document().drawing() ||
            selection_target_ != session_.document().target() ||
            area.empty() || area.left < 0 || area.top < 0 ||
            area.right > session_.document().layers().width() ||
            area.bottom > session_.document().layers().height()) return false;
        const auto& doc = session_.document();
        if (image_mode()) {
            // This is a destination, never a transform, crop or pixel read.
            image_.area = area;
            image_.area_target = doc.target();
        } else {
            if (!creating() && text_only_color()) return false;
            selection_.emplace(doc.layers(),doc.target(),transform::Placement{area,{}});
            scope_ = Scope::Rectangle;
        }
        selecting_ = compact_ = false;
        layout();
        return true;
    }
    [[nodiscard]] bool progress(api::RequestId request,int percent) {
        if (!hosted() || request != id() || page_ != Page::Running || !studio_->progress(percent)) return false;
        if (active()) wrap();
        return true;
    }
    const prompt::PromptEditor& editor() const { return editor_; }
    std::string_view answer() const { return answer_; }
    const auto& actions() const { return actions_; }
    std::u8string label(Command c) const;
    bool selected(Command c) const {
        if (image_mode()) {
            return c == C::Generate || (c == C::DocumentArea && !image_.area) ||
                   (c == C::PlacementArea && image_.area) || (c == C::Transparent && image_.transparent) ||
                   (c == C::ImageOriginal && image_.original) || (c == C::ImageComposite && !image_.original);
        }
        return mode_ == c || (c == C::Document && !rectangle() && mode_!=C::Retouch) ||
               (c == C::Composite && composite_) || (c == C::TextOnly && scope_ == Scope::TextOnly) ||
               (c == C::Layer && scope_ == Scope::SelectedLayer) ||
               (scope_ == Scope::Rectangle && (selection_ ? c == C::SelectArea : c == C::Center)) ||
               (c == C::Compare && preview_id());
    }
    int text_px() const { return em_ ? em_ : std::min(12, view_.height); }
    bool editing() const { return active() && page_ == Page::Draft && focus() == Id(C::Text); }
    api::RequestId preview_id() const {
        return active() && flow_.comparing_ && session_.status() == Verdict::Ready ? id() : 0;
    }
    Bounds take_damage() { return std::exchange(damage_, {}); }

    void catalog_note(std::u8string message) { catalog_note_ = std::move(message); }
    // Called only between drafts. The controller still owns the one-shot
    // consultation; MCP supplies the reviewed view instead of a layer attachment.
    void set_mcp(std::optional<McpScope> scope, bool creation_available = false) {
        if (page_ == Page::Confirm) discard();
        const bool was_connected=mcp_.has_value();
        mcp_ = scope;
        creation_available_=mcp_ && mcp_->proposals && creation_available;
        if (mcp_ || was_connected) {
            references_=0;
            loading_=composite_=false;
            mode_ = C::Consult;
            scope_ = Scope::TextOnly;
            selection_.reset();
            selecting_ = compact_ = false;
        }
    }
    // A refreshed offer, even a failed refresh, invalidates the confirmation.
    [[nodiscard]] bool catalog(const prompt::Catalog& offers) {
        const bool image_stale = image_.review && page_ != Page::Running;
        if (page_ == Page::Confirm || image_stale) {
            outcome_ = Outcome{id(),Decision::Stale,Reason::CatalogChanged};
            discard();
        }
        catalog_note_.clear();
        if (image_stale) note_ = u8"モデル一覧が変わりました。画像の依頼を確認し直してください";
        else if (page_ == Page::Draft) note_.clear();
        model_ = effort_ = 0;
        const bool valid = offers.destination == destination && editor_.set_catalog(offers);
        if (!valid) (void)editor_.set_catalog({});
        choices_.clear();
        for (const auto& m : editor_.catalog().models)
            if (usable(m) && (!mcp_ || m.accepts_images)) choices_.push_back(&m);
        select_model(0);
        if (active() && page_ == Page::Draft) layout();
        return !choices_.empty();
    }

    [[nodiscard]] bool open(desktop::Viewport view, Id restore = 0) {
        if (active() || session_.workspace().drawing() || !valid(view)) return false;
        refresh();
        if (page_ == Page::Draft && !image_mode() && !creating() && session_.document().layers().has_color()) {
            mode_ = C::Consult;
            scope_ = Scope::TextOnly;
        }
        view_ = view;
        layout(restore);
        return active();
    }
    void resize(desktop::Viewport view) {
        if (!active()) return;
        if (!valid(view)) { controls(); return; }
        refresh();
        image_.presented = false;
        view_ = view;
        layout(); // also drops any press in the previous layout
    }
    // A contact can invalidate review even if the user cancels it, leaving
    // the same document revision. Re-enable comparison only after release.
    void refresh() {
        if (active() && selecting_ && selection_target_ != session_.document().target()) {
            selecting_ = compact_ = false;
            note_ = u8"原稿が変わりました。範囲を指定し直してください";
            layout();
        }
        if (image_.review && page_ != Page::Running && !image_current()) {
            image_failure(u8"原稿またはモデルが変わったため、古い画像の依頼を破棄しました");
        }
        if (active() && !image_mode() && page_ == Page::Result && status_ != session_.status()) {
            hide();
            controls();
        }
    }
    void close() {
        if (!active()) return;
        ++epoch_;
        if (editor_.composing()) (void)cancel_composition();
        if (page_ == Page::Confirm) discard();
        image_.presented = false;
        hide();
        selecting_ = compact_ = false;
        contact_.reset();
        overlay_.close();
        attachment_.clear();
        actions_.clear();
    }

    // Committed keyboard text and clipboard paste use the same atomic edit.
    [[nodiscard]] bool insert(std::string_view s) { return edited(editing() && editor_.insert(s)); }
    [[nodiscard]] bool erase(bool backward) {
        return edited(editing() && (backward ? editor_.backspace() : editor_.erase_forward()));
    }
    [[nodiscard]] bool move(prompt::Move direction, bool extend = false) {
        if (!editing() || !editor_.move(direction, extend)) return false;
        if (!contact_) ++epoch_;
        reveal();
        return true;
    }
    [[nodiscard]] bool select(std::size_t anchor, std::size_t caret) {
        if (!editing() || !editor_.select(anchor, caret)) return false;
        if (!contact_) ++epoch_;
        reveal();
        return true;
    }
    [[nodiscard]] bool preedit(std::string_view text) {
        prompt::PromptEditor check;
        if (!editing() || !check.set_text(text) || check.text().find('\n') != text.npos) return false;
        if (!editor_.composing()) {
            if (!editor_.begin_composition()) return false;
            controls();
        }
        preedit_ = check.text();
        return true;
    }
    [[nodiscard]] bool commit(std::string_view text) {
        if (!editing() || !editor_.commit_composition(text)) return false;
        preedit_.clear();
        controls();
        return edited(true);
    }
    [[nodiscard]] bool cancel_composition() {
        if (!editor_.cancel_composition()) return false;
        preedit_.clear();
        controls();
        return true;
    }

    // Arrival is a notification. Do not open the overlay or render ink here.
    [[nodiscard]] bool receive(const Reply& r) {
        if (image_mode() || page_ != Page::Running || r.id != id() || r.target != review()->options.target ||
            consult() != r.edit.dabs.empty() || review()->catalog_revision != editor_.catalog().revision ||
            (studio_ && check_proposal(session_.document().target(),r.target,
                                       session_.document().drawing()) != Verdict::Ready)) return false;
        auto text = checked_text(r.advice, 4096);
        if (hosted() && !consult() && r.advice.empty())
            text = "加筆の候補　" + std::to_string(r.edit.dabs.size()) + " 点。原画と比較してください。";
        if (!text) return false;
        if (hosted()) {
            if (!studio_->receive(r)) return false;
        } else if (consult()) {
            // Session stores a single-line notice. Results retain the line breaks.
            auto notice = *text;
            std::replace(notice.begin(), notice.end(), '\n', ' ');
            if (!session_.receive(id(), r.target, api::Advice{std::move(notice)})) return false;
        } else {
            if ((flow_.line() ? r.edit.dabs.size() < 2 : r.edit.dabs.size() > 5) ||
                r.edit.dabs.size() > core::Proposal::max_dabs ||
                !session_.receive(id(), r.target, r.edit)) return false;
        }
        if (!consult()) {
            for (const auto& d : r.edit.dabs)
                extent_.include({d.x - d.radius, d.y - d.radius, d.x + d.radius + 1, d.y + d.radius + 1});
        }
        answer_ = std::move(*text);
        page_ = Page::Result;
        if (active()) layout();
        return true;
    }
    [[nodiscard]] bool fail(api::RequestId failed, std::u8string message = {}) {
        if (image_mode() || page_ != Page::Running || !failed || failed != id()) return false;
        const auto reason = review()->options.target != session_.document().target() ? Reason::DocumentChanged :
            review()->catalog_revision != editor_.catalog().revision ? Reason::CatalogChanged : Reason::DeliveryFailed;
        outcome_ = Outcome{failed,reason == Reason::DeliveryFailed ? Decision::Failed : Decision::Stale,reason};
        if (hosted()) studio_->fail();
        discard();
        note_ = message.empty() ? u8"応答を確認できません。自動再送はしません" : std::move(message);
        if (active()) layout();
        return true;
    }

    [[nodiscard]] Update route(surface::Input e) {
        refresh();
        if (active() && editor_.composing()) {
            if (e.kind == E::Escape || e.kind == E::Cancel) (void)cancel_composition();
            return {{true}};
        }
        if (active() && e.kind == E::Escape) {
            if (selecting_) return invoke(C::CancelArea,0);
            close();
            return {{true, 0, true}};
        }
        const auto event = overlay_.route(e);
        if (!event.consumed) return {event};
        if (e.kind == E::Cancel) {
            controls(); // restore a safe initial focus on loss of capture
            return {event};
        }
        if (e.kind == E::Down && !contact_) {
            contact_ = Contact{e.pointer, {},session_.document().target(),session_.document().drawing()};
            if (editing() && field_.contains(e.x, e.y)) contact_->anchor = position(e.x, e.y);
        }
        if ((e.kind == E::Move || e.kind == E::Up) && contact_ && contact_->pointer == e.pointer) {
            if (contact_->busy || contact_->target != session_.document().target() ||
                session_.document().drawing()) {
                // A confirmed Send against a busy document must invalidate
                // the review and return to Draft. It cannot yield a request.
                controls();
                if (event.invoke == Id(C::Send) && session_.document().drawing())
                    return invoke(C::Send,id());
                return {{true}};
            }
            if (contact_->anchor) (void)select(*contact_->anchor, position(e.x, e.y));
            if (e.kind == E::Up) {
                if (contact_->anchor) ++epoch_;
                contact_.reset();
            }
        }
        if (!event.invoke) return {event};
        if (C(event.invoke) == C::Text) {
            if (e.kind == E::Activate) (void)insert("\n");
            return {event};
        }
        return invoke(C(event.invoke), id());
    }

    // Accessibility and direct commands use the same enabled set and ID.
    [[nodiscard]] Update invoke(Command c, api::RequestId expected) {
        refresh();
        Update out{{active()}};
        if (!active() || contact_ || editor_.composing() || expected != id() ||
            !std::any_of(actions_.begin(), actions_.end(), [c](auto a) {
                return a.id == Id(c) && a.enabled;
            })) return out;
        out.event.invoke = Id(c);
        note_.clear();
        switch (c) {
        case C::Text: controls(); return out;
        case C::Consult:
            if (mcp_) { selection_.reset(); composite_=false; references_=0; }
            mode_ = c; scope_ = Scope::TextOnly; break;
        case C::Paint: case C::Retouch: case C::Background: case C::Canvas:
            mode_=c;
            if (c==C::Canvas) { selection_.reset(); composite_=false; }
            scope_=selection_ ? Scope::Rectangle : Scope::TextOnly;
            break;
        case C::Document: selection_.reset(); scope_=Scope::TextOnly; break;
        case C::Composite: composite_=!composite_; break;
        case C::Attach: case C::Remove1: case C::Remove2: case C::Remove3:
            return out; // file selection and pixels belong to the Studio window
        case C::Generate:
            if (!image_mode()) {
                image_.area.reset();
                image_.transparent = false;
            }
            // Switching out of an attachment mode never transfers permission.
            selection_.reset();
            scope_ = Scope::TextOnly;
            mode_ = c;
            break;
        case C::DocumentArea: image_.area.reset(); break;
        case C::Transparent: image_.transparent = !image_.transparent; break;
        case C::SelectArea: case C::PlacementArea:
            selection_target_ = session_.document().target();
            selecting_ = compact_ = true;
            break;
        case C::CancelArea: selecting_ = compact_ = false; break;
        case C::Edit:
            mode_ = c;
            if (scope_ == Scope::TextOnly) scope_ = Scope::SelectedLayer;
            break;
        case C::Correct: case C::Points:
            mode_ = c;
            if (scope_ == Scope::TextOnly) scope_ = Scope::SelectedLayer;
            break;
        case C::TextOnly: scope_ = Scope::TextOnly; break;
        case C::Layer: scope_ = Scope::SelectedLayer; break;
        case C::Center: selection_.reset(); scope_ = Scope::Rectangle; break;
        case C::Model: {
            const auto& next = *choices_[(model_+1)%choices_.size()];
            const auto& level = next.default_effort.empty() ? next.efforts.front() : next.default_effort;
            if (!configure(editor_.catalog().revision,next.id,level)) out.event.invoke = 0;
            return out;
        }
        case C::Effort:
            if (!configure(editor_.catalog().revision,model().id,
                           model().efforts[(effort_+1)%model().efforts.size()])) out.event.invoke = 0;
            return out;
        case C::Check:
            if (creating()) return out; // never dispatch a creation through consultation
            if (image_mode() ? image_.prepare(session_.document(),editor_,model(),effort()) : prepare())
                page_ = Page::Confirm;
            else note_ = u8"依頼文・対象層・モデルを確認してください";
            break;
        case C::Back:
            if (page_ == Page::Result) (void)editor_.select(0, editor_.text().size());
            discard();
            break;
        case C::Send:
            if (image_mode()) {
                if (!image_current() || image_.stopping) {
                    image_failure(u8"対象が変わりました。もう一度確認してください");
                    return out;
                }
                out.launch_image = true;
                page_ = Page::Running;
                close();
                break;
            }
            if (!review() || review()->options.target != session_.document().target() ||
                session_.document().drawing()) {
                outcome_ = Outcome{expected,Decision::Stale,
                    session_.document().drawing() ? Reason::Drawing : Reason::DocumentChanged};
                discard();
                note_ = u8"対象が変わりました。もう一度確認してください";
                break;
            }
            if (hosted()) out.send = studio_->send(editor_.catalog().revision);
            else if (auto request = flow_.dispatch(expected, api::Consent::Granted, editor_.catalog()))
                out.send.emplace(Submission{std::move(*request), flow_.review_, flow_.line()});
            if (out.send) {
                out.send->mcp_ = mcp_;
                page_ = Page::Running;
                close(); // return immediately to drawing
            } else {
                discard();
                note_ = u8"対象が変わりました。もう一度確認してください";
            }
            break;
        case C::Close: close(); break;
        case C::ImageStop:
            out.stop_image = image_.stopping = true;
            outcome_ = Outcome{id(),Decision::Cancelled};
            discard();
            close();
            break;
        case C::ImageOriginal: case C::ImageComposite:
            image_.original = c == C::ImageOriginal;
            image_.presented = false;
            break;
        case C::ImageReject:
            outcome_ = Outcome{id(),Decision::Rejected};
            discard();
            close();
            break;
        case C::ImageAccept:
            if (image_.accept && image_current() && image_.presented && !image_.original && image_.candidate) {
                try { out.change = image_.accept(session_,*image_.candidate); }
                catch (const std::exception&) { out.change = {Verdict::Invalid}; }
            }
            if (out.change.committed) {
                outcome_ = Outcome{expected,Decision::Accepted};
                discard();
                close();
            } else {
                note_ = u8"追加できません。層の状態と履歴の容量を確認してください";
            }
            break;
        case C::Stop:
            out.stop = id();
            outcome_ = Outcome{id(),Decision::Cancelled};
            discard();
            close();
            break;
        case C::Earlier: case C::Later:
            first_ += c == C::Earlier ? -rows_ : rows_;
            controls();
            return out;
        case C::Comment:
            // Keep the picture visible behind the critique, but retire the
            // adoption grant. A return to ink alone is a fresh comparison.
            compact_ = !compact_;
            if (flow_.comparing_) {
                if (!compact_) {
                    if (hosted()) studio_->hide();
                } else if (!(hosted() ? studio_->compare() : flow_.show(expected,true))) {
                    hide();
                    note_ = u8"比較できる変更がありません";
                }
            }
            break;
        case C::Compare:
            if (flow_.comparing_) hide();
            else if (hosted() ? studio_->compare() : flow_.show(expected,true)) {
                flow_.comparing_ = true;
                damage_.include(extent_);
                compact_ = true;
            } else note_ = u8"比較できる変更がありません";
            break;
        case C::Reject:
            outcome_ = Outcome{id(),Decision::Rejected,review()->options.target != session_.document().target()
                ? Reason::DocumentChanged : Reason::Unspecified};
            discard();
            close();
            break;
        case C::Accept:
            if (compact_ && preview_id()) out.change = hosted() ? studio_->accept() : flow_.accept(expected);
            if (out.change.committed) {
                outcome_ = Outcome{expected,Decision::Accepted};
                discard();
                close();
            }
            else hide();
            break;
        }
        out.event.dismissed = !active();
        if (active()) layout();
        return out;
    }

    // Keep the document thumbnail on white. UI colours are supplied by the
    // presentation, never inferred by matching pixels in a rendered image.
    struct Colors {
        std::uint32_t panel{desktop::Palette::panel}, head{desktop::Palette::paper},
            field{desktop::Palette::paper}, rule{0xc6c6c6}, ink{desktop::Palette::ink},
            soft{desktop::Palette::ink}, dim{0x60666e}, chosen{desktop::Palette::cyan},
            accent{desktop::Palette::ink}, focus{desktop::Palette::ink};
    };
    [[nodiscard]] surface::List draw() const { return draw({}); }
    [[nodiscard]] surface::List draw(const Colors&, bool interactive = true) const;

private:
    friend class gui::App;
    api::Session& session_;
    std::uint64_t epoch_{};
    std::optional<Outcome> outcome_;
    Workspace flow_;
    std::optional<Studio> studio_;
    std::optional<McpScope> mcp_;
    std::size_t references_{};
    bool creation_available_{}, composite_{}, loading_{};
    bool cli_{};
    generation::ui::ImageState image_;
    bool image_current() const {
        return image_.review && image_.review->current(session_.document(),editor_.catalog());
    }
    void image_failure(std::u8string message) {
        if (!image_.review) return;
        auto reason = image_.review->catalog != editor_.catalog().revision ? Reason::CatalogChanged :
                      image_current() ? Reason::DeliveryFailed : Reason::DocumentChanged;
        outcome_ = Outcome{id(),reason==Reason::DeliveryFailed ? Decision::Failed : Decision::Stale,reason};
        discard();
        note_ = std::move(message);
        if (active()) layout();
    }
    bool hosted() const { return studio_ && studio_->id(); }
    bool consult() const { return mode_ == C::Consult; }
    bool selecting_{};
    Target selection_target_{};
    std::optional<transform::Selection> selection_;
    bool stale_area() const {
        return scope_ == Scope::Rectangle && selection_ &&
               selection_->state().token.target != session_.document().target();
    }
    // A generation service is prompt-only. Never turn its colored result
    // into an attachment by switching modes. The separate ink review path
    // can send the selected plane's alpha after explicit scope and consent.
    bool text_only_color() const {
        return image_.accept && session_.document().layers().has_color();
    }
    std::u8string_view unavailable() const {
        if (loading_) return u8"参考画像を読み込み中です。外部には送りません。";
        if (creating()) {
            if (!creation_available_) return u8"作画には閲覧と提案の許可が必要です";
            if (stale_area()) return u8"原稿が変わりました。範囲を指定し直してください";
            if (session_.document().check(session_.document().target())!=Verdict::Ready)
                return u8"選択層の表示・ロック・不透明度を確認してください";
            if (mode_==C::Retouch && !rectangle()) return u8"「範囲指定」で直したい部分をドラッグしてください";
            if (mode_==C::Retouch && !composite_) return u8"範囲修正には「合成を添付」で指定範囲の画像を選んでください";
            return {};
        }
        if (image_mode()) {
            const auto& doc = session_.document();
            if (!image_.accept) return u8"画像生成はこの環境では利用できません";
            if (image_.stopping) return u8"前の画像生成を中止しています。終了後に確認できます";
            if (image_.area && image_.area_target != doc.target())
                return u8"原稿が変わりました。配置範囲を選び直してください";
            if (doc.check(doc.target()) != Verdict::Ready)
                return u8"選択層の表示・不透明度・ロックを確認してください";
            return {};
        }
        if (text_only_color() && scope_ != Scope::TextOnly)
            return u8"カラー原稿の添付は未対応です。文章のみで相談できます";
        if (mcp_ && mcp_->visible.empty()) return u8"原稿を表示してから相談を開き直してください";
        if (!studio_ || scope_ == Scope::TextOnly) return {};
        if (stale_area()) return u8"原稿が変わりました。範囲を指定し直してください";
        const auto& doc = session_.document();
        if (cli_) {
            const auto b = scope_ == Scope::SelectedLayer ? page_bounds(doc.layers())
                         : selection_ ? selection_->state().committed.source : center_bounds(doc.layers());
            if (!valid_crop(b,false)) return u8"送信可能な範囲を指定してください";
            if (!consult() && !valid_crop(b,true))
                return u8"編集範囲は幅・高さを各22ピクセル以上にしてください";
        }
        const auto id = doc.target().layer;
        if (!consult() && doc.locked(id)) return u8"選択層はロック中です。編集依頼には解除が必要です";
        const auto& layers = doc.layers();
        for (std::size_t i=1; i<layers.layer_count(); ++i) {
            const auto l = layers.layer_at(i);
            if (l.id == id && (!l.visible || !l.opacity))
                return u8"非表示または不透明度ゼロの層は添付できません";
        }
        return {};
    }
    Measure measure_;
    prompt::PromptEditor editor_;
    std::vector<const prompt::Model*> choices_;
    std::size_t model_{}, effort_{};
    C mode_{C::Consult};
    bool compact_{};
    Scope scope_{Scope::TextOnly};
    Page page_{Page::Draft};
    Verdict status_{Verdict::Invalid};
    std::string answer_, preedit_;
    std::u8string note_, catalog_note_;
    Bounds extent_{}, damage_{};
    surface::Overlay overlay_;
    struct Contact {
        std::uint32_t pointer;
        std::optional<std::size_t> anchor;
        Target target;
        bool busy;
    };
    std::optional<Contact> contact_;
    std::vector<surface::Action> actions_;
    desktop::Viewport view_;
    Rect box_{}, field_{};
    surface::List attachment_;
    int em_{}, gap_{}, row_{}, rows_{}, first_{};
    bool readable_{true};
    bool split_bar(int width) const { return page_ == Page::Result && compact_ && width < 32*em_; }
    struct Row { std::size_t from, to; int width; };
    std::vector<Row> lines_;
    std::string body_;
    std::vector<int> advance_;

    static bool valid(desktop::Viewport v) {
        return v.width > 0 && v.height > 0 && v.dpi >= 48 && v.dpi <= 768;
    }
    const prompt::Model& model() const { return *choices_[model_]; }
    void select_model(std::size_t index) {
        if (choices_.empty()) return;
        model_ = index;
        const auto& m = model();
        const auto it = std::find(m.efforts.begin(), m.efforts.end(), m.default_effort);
        effort_ = it == m.efforts.end() ? 0 : std::size_t(it - m.efforts.begin());
    }
    bool prepare() {
        prompt::Options o;
        o.target = session_.document().target();
        o.mode = mode_ == C::Consult ? Mode::Consult : Mode::Redline;
        o.path = prompt::Path::CodexDirect;
        o.model = model().id;
        o.effort = model().efforts[effort_];
        o.context.scope = scope_;
        if (scope_ == Scope::Rectangle) {
            if (stale_area()) return false;
            o.context.region = selection_ ? selection_->state().committed.source
                                          : center_bounds(session_.document().layers());
        }
        if (studio_ && (consult() || mode_ == C::Edit)) {
            if (!consult()) o.mode = scope_ == Scope::Rectangle ? Mode::PartialEdit : Mode::Collaborate;
            return studio_->prepare({std::move(o),std::string(editor_.text())},editor_.catalog());
        }
        return flow_.bind({std::move(o), std::string(editor_.text()), mode_ == C::Correct},
                          editor_.catalog(), false);
    }
    void hide() {
        if (flow_.comparing_) {
            if (hosted()) studio_->hide();
            damage_.include(extent_);
            flow_.comparing_ = false;
        }
    }
    void discard() {
        if (image_mode()) {
            image_.discard();
            page_ = Page::Draft;
            return;
        }
        hide();
        if (hosted()) studio_->discard(page_ == Page::Result);
        if (page_ == Page::Result) {
            if (flow_.id() && session_.proposals().scope(id())) (void)session_.reject(id());
            mode_ = C::Consult;
            scope_ = Scope::TextOnly;
        } else if (id()) (void)session_.cancel(id());
        flow_.clear();
        page_ = Page::Draft;
        answer_.clear();
        extent_ = {};
        compact_ = false;
    }
    void cancel_press() {
        (void)overlay_.route({E::Cancel});
        contact_.reset();
    }
    bool edited(bool ok) {
        if (ok) {
            note_.clear();
            cancel_press();
            wrap();
            reveal();
            controls();
        } else if (editing() && !editor_.composing()) note_ = u8"入力できませんでした";
        return ok;
    }
    void layout(Id restore = 0);
    void preview_attachment();
    void controls(Id restore = 0);
    void wrap();
    std::u8string fit(std::u8string value, int width) const;
    void reveal();
    std::size_t position(int x, int y) const;
};

// Show only the approved layer alpha on white, exactly as in the attachment.
// Never include RGB, paper, other layers, or a pending suggestion.
// Cache a small area-averaged rendering while paging through the instructions.
inline void Panel::preview_attachment() {
    using Op = surface::Op;
    using P = desktop::Palette;
    if (image_mode()) {
        // Schematic only. No manuscript pixels are captured for confirmation.
        const auto& layers = session_.document().layers();
        const int side = std::min({field_.width/3,12*em_,field_.height-row_});
        if (side < 7*em_) return;
        field_.width -= side+gap_;
        const int left = field_.x+field_.width+gap_;
        const int longest = std::max(layers.width(),layers.height());
        const int w = std::max(1,side*layers.width()/longest);
        const int h = std::max(1,side*layers.height()/longest);
        const Rect page{left+(side-w)/2,field_.y+row_,w,h};
        const auto [l,t,r,b] = image_.review->request.region;
        const auto x = [&](int v) { return page.x+v*w/layers.width(); };
        const auto y = [&](int v) { return page.y+v*h/layers.height(); };
        const Rect area{x(l),y(t),std::max(1,x(r)-x(l)),std::max(1,y(b)-y(t))};
        attachment_.push_back({Op::Text,{left,field_.y,side,row_},P::ink,u8"配置枠・端末内"});
        attachment_.push_back({Op::Fill,page,0x767779});
        attachment_.push_back({Op::Fill,area,0xf2f2f2});
        attachment_.push_back({Op::Outline,area,0xc67729});
        return;
    }
    const auto& o = review()->options;
    const auto& doc = session_.document();
    if (o.context.scope == Scope::TextOnly || o.target != doc.target()) return;
    const auto b = o.context.region;
    const auto ink = doc.layer_pixels(o.target.layer);
    const int w = b.right-b.left, h = b.bottom-b.top;
    const int side = std::min({field_.width/3,12*em_,field_.height-row_});
    field_.width -= side+gap_;
    const int left = field_.x+field_.width+gap_;
    attachment_.push_back({Op::Text,{left,field_.y,side,row_},P::ink,ink.is_color() ? u8"送信画像（濃度）" : u8"送信画像"});
    const int width = std::max(1,side*w/std::max(w,h)), height = std::max(1,side*h/std::max(w,h));
    const Rect image{left+(side-width)/2,field_.y+row_,width,height};
    attachment_.push_back({Op::Fill,image,P::paper});
    const int nx = std::min({w,width,120}), ny = std::min({h,height,120});
    for (int y=0; y<ny; ++y) {
        const int y0 = b.top+y*h/ny, y1 = b.top+(y+1)*h/ny;
        for (int x=0; x<nx; ++x) {
            const int x0 = b.left+x*w/nx, x1 = b.left+(x+1)*w/nx;
            std::uint64_t sum{};
            for (int j=y0; j<y1; ++j)
                for (int i=x0; i<x1; ++i) sum += ink.pixel(i,j).a;
            if (!sum) continue;
            const auto count = std::uint64_t(x1-x0)*std::uint64_t(y1-y0)*257;
            const auto gray = 255u-unsigned((sum+count/2)/count);
            const Rect cell{image.x+x*width/nx,image.y+y*height/ny,
                            (x+1)*width/nx-x*width/nx,(y+1)*height/ny-y*height/ny};
            attachment_.push_back({Op::Fill,cell,gray*0x010101u});
        }
    }
}

inline void Panel::layout(Id restore) {
    attachment_.clear();
    em_ = std::min({(15 * view_.dpi + 48) / 96, view_.width / 20, view_.height / 19});
    first_ = 0;
    if (em_ < 8) {
        em_ = 0;
        box_ = {0, 0, view_.width, view_.height};
        field_ = {};
    } else {
        gap_ = em_ / 3;
        row_ = 2 * em_ + gap_;
        const bool preview = image_mode() && page_ == Page::Result;
        const int w = std::min(view_.width, (preview ? 72 : 46) * em_);
        const int h = compact_ ? (split_bar(w) ? 2 : 1) * (row_ + gap_) + gap_ : std::min(view_.height,
                      (preview ? 34 : page_ == Page::Running ? 12 : page_ == Page::Result ? 21 : 32) * em_);
        box_ = {(view_.width - w) / 2, compact_ ? 0 : (view_.height - h) / 2, w, h};
        const int top = (page_ == Page::Draft ? (creating() && references_ ? 5 : 4) : preview ? 2 : 1) * (row_ + gap_) + gap_;
        const int bottom = (row_ + gap_) * 2 + gap_;
        field_ = compact_ ? Rect{} : Rect{box_.x + gap_, box_.y + top, w - 2 * gap_, h - top - bottom};
        if ((cli_ || image_mode()) && page_ == Page::Confirm) preview_attachment();
        rows_ = std::max(1, (field_.height - 2 * gap_) / (em_ + gap_));
        if (!compact_) {
            wrap();
            if (page_ == Page::Draft) reveal();
        }
    }
    controls(restore);
}

inline void Panel::controls(Id restore) {
    ++epoch_;
    status_ = session_.status();
    contact_.reset();
    actions_.clear();
    if (!em_) {
        actions_.push_back({Id(C::Close), box_});
    } else {
        const int step = row_ + gap_;
        const int y = box_.y + box_.height - step;
        const auto add = [&](C c, int top, int col, int count, bool enabled = true, int span = 1) {
            const int inner = box_.width-gap_;
            const int x = inner*col/count, end = inner*(col+span)/count;
            actions_.push_back({Id(c), {box_.x+gap_+x, top, end-x-gap_, row_}, enabled});
        };
        auto nav = [&](C back) {
            add(back, y, 3, 4);
            add(C::Earlier, y, 1, 4, first_ > 0);
            add(C::Later, y, 2, 4, first_ + rows_ < int(lines_.size()));
        };
        if (selecting_) add(C::CancelArea,y,3,4);
        else if (page_ == Page::Draft) {
            actions_.push_back({Id(C::Text), field_});
            const int top = box_.y + gap_ + step;
            if (mcp_) {
                add(C::Consult,top,0,5);
                add(C::Paint,top,1,5,creation_available_);
                add(C::Retouch,top,2,5,creation_available_);
                add(C::Background,top,3,5,creation_available_);
                add(C::Canvas,top,4,5,creation_available_);
                if (creating()) {
                    add(C::Document,top+step,0,4,mode_!=C::Retouch);
                    add(C::SelectArea,top+step,1,4,mode_!=C::Canvas);
                    add(C::Composite,top+step,2,4,mode_!=C::Canvas);
                    add(C::Attach,top+step,3,4,!loading_ && references_<3);
                    for (int i=0;i<int(references_);++i)
                        add(C(Id(C::Remove1)+Id(i)),top+3*step,i,3,!loading_);
                }
            } else {
                const bool allow_text = !image_.only;
                const bool allow_ink = allow_text && !text_only_color();
                const bool custom = selection_ && scope_ == Scope::Rectangle;
                if (studio_ && box_.width < 28*em_) {
                    // Keep the four-character mode readable at the smallest DPI.
                    add(C::Consult,top,0,20,allow_text,3);
                    add(C::Edit,top,3,20,allow_ink,3);
                    add(C::Correct,top,6,20,allow_ink && !custom,4);
                    add(C::Points,top,10,20,allow_ink && !custom,4);
                    add(C::Generate,top,14,20,image_.accept!=nullptr,6);
                } else {
                    const int count = studio_ ? 5 : 3;
                    add(C::Consult, top, 0, count,allow_text);
                    if (studio_) add(C::Edit,top,1,count,allow_ink);
                    add(C::Correct, top, studio_ ? 2 : 1, count, allow_ink && !custom);
                    add(C::Points, top, studio_ ? 3 : 2, count, allow_ink && !custom);
                    if (studio_) add(C::Generate,top,4,count,image_.accept!=nullptr);
                }
                if (image_mode()) {
                    add(C::DocumentArea, top+step, 0, 3);
                    add(C::PlacementArea, top+step, 1, 3);
                    add(C::Transparent, top+step, 2, 3);
                } else {
                    const int scopes = studio_ ? 4 : 3;
                    add(C::TextOnly, top + step, 0, scopes, consult());
                    add(C::Layer, top + step, 1, scopes,allow_ink);
                    add(C::Center, top + step, 2, scopes,allow_ink);
                    if (studio_) add(C::SelectArea,top+step,3,scopes,allow_ink && (consult() || mode_ == C::Edit));
                }
            }
            add(C::Model, top + step * 2, 0, 2, choices_.size() > 1);
            add(C::Effort, top + step * 2, 1, 2, !choices_.empty() && model().efforts.size() > 1);
            add(C::Close, y, 0, 2);
            add(C::Check, y, 1, 2, !editor_.composing() && editor_.has_content() &&
                !choices_.empty() && unavailable().empty() &&
                (scope_ == Scope::TextOnly || model().accepts_images));
        } else if (page_ == Page::Confirm) {
            const bool more = first_ + rows_ < int(lines_.size());
            if (box_.width < 28*em_) {
                // Wider consent label, still focus Back first.
                add(C::Back, y, 12, 16, true, 4);
                add(C::Earlier, y, 6, 16, first_ > 0, 3);
                add(C::Later, y, 9, 16, more, 3);
                add(C::Send, y, 0, 16, readable_ && !more, 6);
            } else {
                nav(C::Back);
                add(C::Send, y, 0, 4, readable_ && !more);
            }
        } else if (page_ == Page::Running) {
            add(C::Close, y, 0, 2);
            add(image_mode() ? C::ImageStop : C::Stop, y, 1, 2);
        } else if (image_mode()) {
            // A new result never puts an approval or rejection under Enter.
            add(C::Close,y,0,5);
            add(C::ImageOriginal,box_.y+gap_+step,0,4);
            add(C::ImageComposite,box_.y+gap_+step,1,4);
            add(C::ImageReject,y,1,5);
            add(C::ImageAccept,y,2,5,image_.presented && !image_.original && image_current(),3);
        } else if (split_bar(box_.width)) {
            add(C::Close, y, 1, 2);
            add(C::Comment, y-step, 0, 3);
            add(C::Compare, y-step, 1, 3, session_.status() == Verdict::Ready);
            add(C::Accept, y-step, 2, 3, preview_id() != 0);
            add(C::Reject, y, 0, 2);
        } else if (compact_) {
            const int count = studio_ ? 5 : 4;
            add(C::Close, y, count-1, count);
            add(C::Comment, y, 0, count);
            add(C::Compare, y, 1, count, session_.status() == Verdict::Ready);
            add(C::Accept, y, 2, count, preview_id() != 0);
            if (studio_) add(C::Reject, y, 3, count);
        } else {
            nav(C::Close);
            add(C::Reject, y, 0, 4);
            if (consult()) add(C::Back, y - step, 0, 1);
            else {
                add(C::Comment, y - step, 0, 3);
                add(C::Compare, y - step, 1, 3, session_.status() == Verdict::Ready);
                add(C::Accept, y - step, 2, 3, false);
            }
        }
    }
    (void)overlay_.open(actions_, restore);
}

// Use PromptEditor stops for wrapping, caret placement and selection. Keep
// confirmation metadata separate so even a maximum-size prompt fits.
inline void Panel::wrap() {
    readable_ = true;
    lines_.clear();
    body_.clear();
    advance_.clear();
    const int width = field_.width - 2 * gap_ - 1;
    const auto append = [&](std::string_view s) {
        prompt::PromptEditor scan;
        if (!scan.set_text(s) || !scan.select(0, 0)) { readable_ = false; return; }
        const auto base = body_.size();
        body_ += s;
        advance_.resize(body_.size() + 1, -1);
        std::size_t start = base;
        int x = 0;
        advance_[start] = 0;
        for (std::size_t i = 0; i < s.size();) {
            (void)scan.move(prompt::Move::Right);
            const auto end = scan.selection().caret;
            const auto unit = s.substr(i, end - i);
            const int measured = unit == "\n" ? 0 : measure_ ? measure_(unit,em_) : em_;
            if (unit != "\n" && (measured < 1 || measured > width)) readable_ = false;
            const int w = unit == "\n" ? 0 : std::clamp(measured,1,width);
            if (!w || x + w > width) {
                lines_.push_back({start, base + i, x});
                start = base + (w ? i : end);
                advance_[start] = x = 0;
            }
            x += w;
            advance_[base + end] = x;
            i = end;
        }
        lines_.push_back({start, body_.size(), x});
    };
    if (page_ == Page::Draft) return append(editor_.text());
    if (page_ == Page::Result) {
        if (!image_mode()) append(answer_);
        return;
    }
    if (page_ == Page::Running) {
        if (image_mode()) return append("端末内で画像生成を模擬しています。閉じて作画を続けられます。\n"
            "原稿を変更すると結果は破棄されます。");
        const auto progress = hosted() && studio_->status().percent ?
            std::to_string(studio_->status().percent) + "%　" : std::string{};
        return append(progress + "応答を待っています。閉じて描画を続けられます。");
    }
    if (image_mode()) {
        append(image_.review->details());
        return append(image_.review->request.prompt);
    }
    const auto& r = *review();
    const auto& o = r.options;
    std::string details = "送信先　" + (hosted() ? "Codex CLI (" + r.destination + ")" : r.destination) + "　利用枠を消費します " + r.usage_detail +
        "\n方法　" + (mcp_ ? "Codex MCP 相談" : consult() ? "自由相談・文章のみ回答" :
                      mode_ == C::Edit ? "直接描画・単色で別層に加筆（画像生成なし）" :
                      flow_.line() ? "直接描画・単色の修正線とコメント" : "直接描画・単色の指摘点とコメント") +
        "\nモデル　" + r.model_name + " (" + o.model + ")　推論強度 " + o.effort +
        "\n文書 " + std::to_string(o.target.document) + "　版 " + std::to_string(o.target.revision)
        + "　選択層 " + std::to_string(o.target.layer);
    if (mcp_) {
        auto prefix = mcp_directions(mcp_->proposals);
        prefix.pop_back();
        append(details + "\n" + mcp_confirmation(*mcp_) + "\n" + prefix);
        return append(r.text);
    }
    if (o.context.scope == Scope::TextOnly) details += "\n送信範囲　文章のみ・画像なし";
    else {
        auto b = o.context.region;
        details += "\n送信範囲　選択層のみ・単色の濃度　左 " + std::to_string(b.left) + " 上 "
            + std::to_string(b.top) + "　" + std::to_string(b.right - b.left) + "×" + std::to_string(b.bottom - b.top);
    }
    if (cli_) {
        const bool image = o.context.scope != Scope::TextOnly;
        details += "\nCodex App Server 経由で OpenAI に送る内容　以下の指示と依頼文・回答用JSONの形式";
        if (image) details += "・選択範囲のPNG（白地、層の濃度16ビット）";
        details += "。文書番号・版・層番号・ファイル名は送りません。";
        auto prefix = directions(image ? std::optional{ o.context.region } : std::nullopt,
                                 !consult(),mode_ == C::Edit || flow_.line());
        prefix.pop_back(); // append() starts the artist's text on its own line
        append(details + "\n" + prefix);
    } else append(details + "\n依頼文");
    append(r.text);
}

inline void Panel::reveal() {
    const auto pos = editor_.selection().caret;
    int row = 0;
    while (row + 1 < int(lines_.size()) && lines_[std::size_t(row+1)].from <= pos) ++row;
    first_ = std::clamp(first_, row - rows_ + 1, row);
}

inline std::size_t Panel::position(int x, int y) const {
    if (lines_.empty()) return 0;
    x = std::clamp(x, field_.x, field_.x + field_.width - 1);
    y = std::clamp(y, field_.y, field_.y + field_.height - 1);
    const int index = std::min(first_ + (y - field_.y - gap_) / (em_ + gap_), int(lines_.size()) - 1);
    const auto row = lines_[std::size_t(index)];
    auto pos = row.from;
    const int local = x - field_.x - gap_;
    for (auto i = row.from + 1; i <= row.to; ++i) {
        const int next = i == row.to ? row.width : advance_[i];
        if (next < 0) continue;
        if (local * 2 < advance_[pos] + next) break;
        pos = i;
    }
    return pos;
}

inline std::u8string utf8(std::string_view s) { return {s.begin(), s.end()}; }

inline std::u8string Panel::label(C c) const {
    const auto chosen = [](bool on) { return on ? u8"● " : u8"○ "; };
    switch (c) {
    case C::Consult: return mcp_ ? u8"相談" : chosen(mode_ == c) + std::u8string(u8"自由相談");
    case C::Paint: return u8"ブラシ加筆";
    case C::Retouch: return u8"範囲修正";
    case C::Background: return u8"背景";
    case C::Canvas: return u8"全体作画";
    case C::Document: return u8"原稿全体";
    case C::Composite: return composite_ ? u8"合成を添付 ✓" : u8"合成を添付 □";
    case C::Attach: return u8"参考画像 ＋ " + utf8(std::to_string(references_)) + u8"/3";
    case C::Remove1: case C::Remove2: case C::Remove3:
        return u8"参考 " + utf8(std::to_string(Id(c)-Id(C::Remove1)+1)) + u8" を外す";
    case C::Edit: return chosen(mode_ == c) + std::u8string(u8"編集依頼");
    case C::Generate: return u8"画像生成";
    case C::DocumentArea: return chosen(!image_.area) + std::u8string(u8"原稿全体");
    case C::PlacementArea: return chosen(bool(image_.area)) + std::u8string(u8"配置範囲を指定");
    case C::Transparent: return image_.transparent ? u8"✓ 透過背景を依頼" : u8"□ 透過背景を依頼";
    case C::ImageStop: return u8"画像生成を中止";
    case C::ImageOriginal: return u8"原画";
    case C::ImageComposite: return u8"配置後";
    case C::ImageReject: return u8"却下";
    case C::ImageAccept: return u8"新規レイヤーに追加";
    case C::CancelArea: return u8"戻る";
    case C::SelectArea: return chosen(scope_ == Scope::Rectangle && selection_) + std::u8string(u8"範囲指定");
    case C::Correct: return chosen(mode_ == c) + std::u8string(u8"修正線");
    case C::Points: return chosen(mode_ == c) + std::u8string(u8"指摘点");
    case C::TextOnly: return chosen(scope_ == Scope::TextOnly) + std::u8string(u8"文章のみ");
    case C::Layer: return chosen(scope_ == Scope::SelectedLayer) + std::u8string(u8"選択層全体");
    case C::Center: return chosen(scope_ == Scope::Rectangle && !selection_) + std::u8string(u8"中央のみ");
    case C::Model: return choices_.empty() ? u8"モデルなし" : u8"モデル　" + utf8(model().id);
    case C::Effort: return choices_.empty() ? u8"強度なし" : u8"強度　" + utf8(model().efforts[effort_]);
    case C::Check: return image_mode() ? u8"依頼内容の確認" : u8"送信内容の確認";
    case C::Back: return page_ == Page::Result ? u8"次の相談を書く" : u8"戻る";
    case C::Send: return image_mode() ? u8"同意し実行" : u8"同意し送信";
    case C::Close: return u8"閉じる";
    case C::Stop: return u8"中止";
    case C::Earlier: return u8"前へ";
    case C::Later: return u8"次へ";
    case C::Compare: return preview_id() ? u8"原画へ" : u8"提案へ";
    case C::Reject: return consult() ? u8"回答破棄" : u8"却下";
    case C::Accept: return u8"別層に採用";
    case C::Comment: return compact_ ? u8"講評表示" : u8"講評を隠す";
    case C::Text: return u8"依頼文";
    }
    return {};
}

// Only short UI captions can be elided. The instruction, routing details
// and answer are paginated in full using the same editor stops as the caret.
inline std::u8string Panel::fit(std::u8string value, int width) const {
    prompt::PromptEditor scan;
    if (!scan.set_text({reinterpret_cast<const char*>(value.data()),value.size()}) ||
        !scan.select(0,0)) return {};
    auto advance = [&](std::string_view unit) {
        return measure_ ? std::clamp(measure_(unit,em_),1,width+1)
                        : unit.size() == 1 ? (em_+1)/2 : em_;
    };
    const int ellipsis = advance("…");
    std::size_t cut{};
    int used{};
    while (scan.selection().caret < scan.text().size()) {
        const auto start = scan.selection().caret;
        (void)scan.move(prompt::Move::Right);
        const auto end = scan.selection().caret;
        used += advance(scan.text().substr(start,end-start));
        if (used > width) return ellipsis > width ? std::u8string{} : value.substr(0,cut)+u8"…";
        if (used + ellipsis <= width) cut = end;
    }
    return value;
}

inline surface::List Panel::draw(const Colors& colors, bool interactive) const {
    using Op = surface::Op;
    surface::List list;
    if (!active()) return list;
    list.push_back({Op::Fill, box_, colors.panel});
    list.push_back({Op::Outline, box_, colors.rule});
    if (!em_) {
        list.push_back({Op::Text, box_, colors.ink, u8"閉じる"});
        return list;
    }
    const bool narrow = box_.width < 32 * em_;
    const bool preview = image_mode() && page_ == Page::Result;
    if (selecting_) {
        const int width = box_.width*3/4-gap_;
        list.push_back({Op::Text,{box_.x+gap_,box_.y+gap_,width,row_},colors.ink,
                        fit(image_mode() ? u8"配置先をドラッグ　Esc で戻る" :
                            narrow ? u8"原稿の範囲をドラッグ" : u8"原稿の範囲をドラッグ　Esc で戻る",width)});
    }
    if (!compact_) {
        std::u8string title = page_ == Page::Draft ? u8"AI　依頼文" :
            page_ == Page::Confirm ? u8"送信前の確認" : page_ == Page::Running ? u8"処理中" :
            consult() ? u8"相談の回答" : preview_id() ? u8"採用するには講評を隠す" : u8"原画と講評";
        if (image_mode()) {
            if (page_ == Page::Draft) {
                title = u8"画像生成　端末内の模擬処理";
                if (image_.area) {
                    const auto [l,t,r,b] = *image_.area;
                    title += u8"　配置 "+utf8(std::to_string(r-l))+u8"×"+utf8(std::to_string(b-t));
                }
            } else if (page_ == Page::Confirm) title = u8"画像生成　模擬実行の確認";
            else if (page_ == Page::Running) title = u8"画像生成　処理中";
            else title = u8"画像生成　配置プレビュー　未採用";
        }
        if (page_==Page::Draft && mcp_) title=mcp_->proposals ? u8"Codex MCP　閲覧と提案" : u8"Codex MCP　閲覧のみ";
        if (page_ == Page::Draft && selection_ && scope_ == Scope::Rectangle) {
            auto b = selection_->state().committed.source;
            title += u8"　範囲 " + utf8(std::to_string(b.right-b.left)) + u8"×" + utf8(std::to_string(b.bottom-b.top));
        }
        if (page_ == Page::Draft && (cli_ || mcp_)) title += u8"　F8 モデル再読込";
        if (page_ == Page::Result && !note_.empty()) title += u8"　"+note_;
        if (page_ == Page::Result && !preview && session_.status() != Verdict::Ready) title += u8"・旧版";
        if (page_ != Page::Draft && int(lines_.size()) > rows_)
            title += u8"　" + utf8(std::to_string(first_ / rows_ + 1)) + u8"/" +
                     utf8(std::to_string((int(lines_.size()) + rows_ - 1) / rows_));
        const Rect header{field_.x,box_.y+gap_,box_.width-2*gap_,row_};
        list.push_back({Op::Fill,header,colors.head});
        list.push_back({Op::Fill,{header.x,header.y,std::max(1,gap_/2),row_},colors.accent});
        const Rect text{header.x+2*gap_,header.y,header.width-3*gap_,row_};
        list.push_back({Op::Text,text,colors.ink,fit(std::move(title),text.width)});
        if (mcp_ && page_ == Page::Draft && !creating()) {
            auto row = text;
            row.y += 2*(row_ + gap_);
            list.push_back({Op::Text,row,colors.soft,fit(!mcp_->proposals ?
                u8"閲覧のみで相談できます。作画には提案の許可が必要です" :
                !creation_available_ ? u8"このビルドでは作画機能は未統合です。相談を利用できます" :
                u8"相談では同意後に表示中の合成画像を OpenAI に送信可能",row.width)});
        }
        if (!preview) list.push_back({Op::Fill,field_,colors.field});
        list.push_back({Op::Outline,field_,colors.rule});
        if (preview) {
            const Rect tag{field_.x+field_.width/2+gap_,field_.y-row_-gap_,field_.width/2-gap_,row_};
            const auto value = !image_.has_alpha ? u8"生成層　不透明" :
                               narrow ? u8"市松は透過部分" : u8"生成層　市松は透過部分";
            list.push_back({Op::Text,tag,colors.soft,fit(value,tag.width)});
            const auto& p = *image_.candidate;
            const auto number = [](int n) { return utf8(std::to_string(n)); };
            const auto description = number(p.image.width)+u8"×"+number(p.image.height)+
                u8" px　左 "+number(p.x)+u8"　上 "+number(p.y)+
                (image_.area ? u8"　枠内の中央" : u8"　原稿の中央");
            const Rect row{field_.x+gap_,field_.y+field_.height,field_.width-gap_,row_};
            list.push_back({Op::Text,row,colors.soft,fit(description,row.width)});
        }
        if (!attachment_.empty()) {
            auto caption = attachment_.front();
            caption.rgb = colors.soft;
            list.push_back(std::move(caption));
            list.insert(list.end(),attachment_.begin()+1,attachment_.end());
        }
        const auto [a, b] = editor_.selection();
        const int tx = field_.x + gap_;
        for (int i = first_; i < first_ + rows_ && i < int(lines_.size()); ++i) {
            auto row = lines_[std::size_t(i)];
            const int y = field_.y + gap_ + (i - first_) * (em_ + gap_);
            const auto x = [&](std::size_t p) { return tx + (p == row.to ? row.width : advance_[p]); };
            if (editing() && interactive) {
                const auto left = std::max(row.from, std::min(a, b)), right = std::min(row.to, std::max(a, b));
                if (left < right) list.push_back({Op::Fill, {x(left), y, x(right)-x(left), em_}, colors.chosen});
                if (b >= row.from && b <= row.to && (i + 1 == int(lines_.size()) || lines_[std::size_t(i+1)].from != b))
                    list.push_back({Op::Fill, {x(b), y, 1, em_}, colors.focus});
            }
            list.push_back({Op::Text, {tx, y, field_.width - 2 * gap_, em_}, colors.ink,
                            utf8(std::string_view(body_).substr(row.from, row.to - row.from))});
        }
        if (page_ == Page::Draft || page_ == Page::Confirm) {
            std::u8string msg = note_;
            if (page_ == Page::Confirm) msg = !readable_ ?
                (image_mode() ? u8"全文を表示できません。実行不可" : u8"全文を表示できません。送信不可") :
                first_ + rows_ < int(lines_.size()) ? u8"次へ進み、末尾まで確認してください" :
                image_mode() ? u8"端末内のみ。料金・利用枠の消費なし" : u8"送信すると利用枠を消費します";
            else if (editor_.composing()) msg = u8"変換中　" + utf8(preedit_);
            else if (choices_.empty()) msg = !catalog_note_.empty() ? catalog_note_ :
                image_mode() ? u8"模擬モデルがありません。実行は無効です" : u8"利用できるモデルがありません。送信は無効です";
            else if (const auto reason = unavailable(); !reason.empty()) msg = reason;
            else if (scope_ != Scope::TextOnly && !model().accepts_images) msg = u8"画像に未対応のモデルです";
            else if (msg.empty() && image_mode()) msg = editor_.has_content()
                ? u8"外部送信なし。Ctrl+Enter で依頼内容を確認" : u8"依頼文を入力してください。外部送信はありません";
            else if (msg.empty() && text_only_color())
                msg = u8"カラー原稿の相談には文章のみ使えます";
            else if (msg.empty() && scope_ != Scope::TextOnly && session_.document().layers().has_color())
                msg = u8"選択層の濃度だけを送信します。色と他の層は含みません";
            else if (msg.empty()) msg = !editor_.has_content()
                ? u8"質問や希望を自由に入力してください" : u8"Enter で改行　Tab で移動";
            const Rect hint{field_.x,field_.y+field_.height,box_.width-2*gap_,row_};
            list.push_back({Op::Text,hint,page_ == Page::Confirm ? colors.accent : colors.soft,
                            fit(std::move(msg),hint.width)});
        }
    }
    for (auto a : actions_) {
        const auto rect = a.bounds;
        a.enabled &= interactive && !editor_.composing();
        if (a.id != Id(C::Text)) {
            const auto c = C(a.id);
            const bool on = selected(c);
            const bool primary = a.enabled && (c == C::Send || c == C::Check || c == C::Accept || c == C::ImageAccept);
            auto caption = label(c);
            if (narrow) {
                switch (c) {
                case C::Consult: caption = u8"相談"; break;
                case C::Edit: caption = u8"加筆"; break;
                case C::Correct: caption = u8"修正線"; break;
                case C::Points: caption = u8"指摘点"; break;
                case C::TextOnly: caption = u8"文のみ"; break;
                case C::Layer: caption = u8"選択層"; break;
                case C::Center: caption = u8"中央"; break;
                case C::SelectArea: caption = u8"矩形"; break;
                case C::DocumentArea: caption = u8"原稿全体"; break;
                case C::PlacementArea: caption = u8"配置範囲"; break;
                case C::Transparent: caption = image_.transparent ? u8"✓ 透過" : u8"□ 透過"; break;
                case C::Reject: if (consult()) caption = u8"破棄"; break;
                default: break;
                }
            }
            if (primary || on) list.push_back({Op::Fill,rect,colors.chosen});
            else if (c == C::Model || c == C::Effort) list.push_back({Op::Fill,rect,colors.head});
            if (on) {
                const int h = std::max(1,gap_/2);
                list.push_back({Op::Fill,{rect.x,rect.y+rect.height-h,rect.width,h},colors.accent});
            }
            const int pad = narrow ? gap_/2 : gap_;
            const int thumb = c>=C::Remove1 && c<=C::Remove3 ? row_ : 0;
            const Rect line{rect.x+pad+thumb,rect.y,rect.width-2*pad-thumb,rect.height};
            const bool fixed = interactive && (c == C::Model || c == C::Effort) && !choices_.empty();
            const auto ink = !a.enabled && !fixed ? colors.dim : on || primary ? colors.accent : colors.ink;
            auto shown = fit(std::move(caption),line.width);
            if (fixed && shown.ends_with(u8"…")) {
                const auto index = c == C::Model ? model_ : effort_;
                const auto value = c == C::Model ? std::string_view(model().id) : effort();
                auto tag = std::u8string(c == C::Model ? u8"モデル" : u8"強度");
                shown = fit(tag+utf8(std::to_string(index+1))+u8" "+utf8(value),line.width);
            }
            list.push_back({Op::Text,line,ink,std::move(shown)});
        }
        if (interactive && focus() == a.id) list.push_back({Op::Outline, rect, colors.focus});
    }
    return list;
}
} // namespace slopigment::studio::aiworkspace
