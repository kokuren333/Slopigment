// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/gui/action_contract.hpp"
#include "product/presets/module.hpp"
#include "product/shared/surface.hpp"
#include "product/projectui/files.hpp"
#include "product/aiworkspace/panel.hpp"
#include "product/theme/theme.hpp"
#include "product/ux/module.hpp"
#include "modules/aiprompt/module.hpp"
#include "modules/integration/module.hpp"
#include <array>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace slopigment::studio::workbench { class Workspace; struct SharingStatus; }
namespace slopigment::studio::dockui { class Host; struct Catalog; }
namespace slopigment::studio::sharedsession { class Server; }
namespace slopigment::studio::appclick { class Connection; }
namespace slopigment::studio::authoring { struct Backend; struct State; }
namespace slopigment::studio::creative { struct Scope; }

namespace slopigment::studio::gui {
using surface::Rect;
using C = desktop::Control;
using Text = std::u8string;
using View = std::u8string_view;
using Path = std::filesystem::path;
namespace api = integration;
namespace aw = aiworkspace;

enum class Page { None, File, Edit, Layers, ViewMenu, AI, Help, Settings, Models,
                  Efforts, Prompt, Consent, Results, Unsaved, Export, Overwrite, Running,
                  Reading, Inspect, Switch, Sharing, ShareReview, Mcp };

// The panel owns the active button set. Preserve its public aliases while
// giving each command its own discoverable source, including local actions.
inline constexpr auto panel_routes = [] {
    using A = aw::Command;
    std::array<Route, Id(A::Remove3)> result{};
    auto add = [&](A c, std::string_view source, Id alias = 0, Access access = Access::Unsupported) {
        Route r = access==Access::Local ? local(source) : unsupported(source);
        if (alias) {
            r = alias<=desktop::control_count ? desktop_controls[alias-1].route : *button_route(alias);
            r.source = source;
        } else r.button = AssistantBase + Id(c);
        result[Id(c)-1] = r;
    };
    add(A::Text, "aiworkspace.Command.Text", Field);
    add(A::Consult, "aiworkspace.Command.Consult");
    add(A::Correct, "aiworkspace.Command.Correct", Line);
    add(A::TextOnly, "aiworkspace.Command.TextOnly");
    add(A::Layer, "aiworkspace.Command.Layer", Full);
    add(A::Center, "aiworkspace.Command.Center", Center);
    add(A::Model, "aiworkspace.Command.Model", Models);
    add(A::Effort, "aiworkspace.Command.Effort", Efforts);
    add(A::Check, "aiworkspace.Command.Check", ApplyText);
    add(A::Back, "aiworkspace.Command.Back", Back);
    add(A::Send, "aiworkspace.Command.Send", SendNow);
    add(A::Close, "aiworkspace.Command.Close", 0, Access::Local);
    add(A::Stop, "aiworkspace.Command.Stop", control(C::Cancel));
    add(A::Earlier, "aiworkspace.Command.Earlier", Previous);
    add(A::Later, "aiworkspace.Command.Later", Next);
    add(A::Compare, "aiworkspace.Command.Compare", control(C::Compare));
    add(A::Reject, "aiworkspace.Command.Reject", control(C::Reject));
    add(A::Accept, "aiworkspace.Command.Accept", control(C::Accept));
    add(A::Comment, "aiworkspace.Command.Comment", 0, Access::Local);
    add(A::Points, "aiworkspace.Command.Points");
    add(A::Edit, "aiworkspace.Command.Edit");
    add(A::SelectArea, "aiworkspace.Command.SelectArea");
    add(A::CancelArea, "aiworkspace.Command.CancelArea", 0, Access::Local);
    add(A::Generate, "aiworkspace.Command.Generate");
    add(A::DocumentArea, "aiworkspace.Command.DocumentArea");
    add(A::PlacementArea, "aiworkspace.Command.PlacementArea");
    add(A::Transparent, "aiworkspace.Command.Transparent");
    add(A::ImageStop, "aiworkspace.Command.ImageStop");
    add(A::ImageOriginal, "aiworkspace.Command.ImageOriginal", 0, Access::Local);
    add(A::ImageComposite, "aiworkspace.Command.ImageComposite", 0, Access::Local);
    add(A::ImageReject, "aiworkspace.Command.ImageReject");
    add(A::ImageAccept, "aiworkspace.Command.ImageAccept");
    add(A::Paint, "aiworkspace.Command.Paint", 0, Access::Local);
    add(A::Retouch, "aiworkspace.Command.Retouch", 0, Access::Local);
    add(A::Background, "aiworkspace.Command.Background", 0, Access::Local);
    add(A::Canvas, "aiworkspace.Command.Canvas", 0, Access::Local);
    add(A::Document, "aiworkspace.Command.Document", 0, Access::Local);
    add(A::Composite, "aiworkspace.Command.Composite", 0, Access::Local);
    add(A::Attach, "aiworkspace.Command.Attach", 0, Access::Local);
    add(A::Remove1, "aiworkspace.Command.Remove1", 0, Access::Local);
    add(A::Remove2, "aiworkspace.Command.Remove2", 0, Access::Local);
    add(A::Remove3, "aiworkspace.Command.Remove3", 0, Access::Local);
    return result;
}();
static_assert(valid_routes(panel_routes));
constexpr Id assistant_id(aw::Command c) {
    return Id(c) && Id(c)<=panel_routes.size() ? panel_routes[Id(c)-1].button : 0;
}

struct ActionInfo {
    surface::Action action;
    const Route* route; // static metadata only, never a pointer into the model
    ux::Id binding{};   // rows retain the complete layer ID, not the visible slot
};
struct Model { std::string name; std::vector<std::string> efforts; };
struct Plan {
    std::string model, effort, instruction;
    int topic{};
    bool full{true}, line{};
};
struct Submission { api::Request request; Plan plan; };
struct Reply { Target target{}; api::Edit edit; Text advice; };
enum class Format { Png, Psd, Open, Slpj, Reference };
struct Opened;
using PngEncoder = std::function<bool(const Path&, std::span<const std::uint32_t>, int, int)>;
struct Services {
    std::function<int(View, int)> measure;
    std::function<bool(View)> copy;
    std::function<Text()> paste;
    std::function<std::vector<Model>()> models;
    PngEncoder png;
    std::function<Reply(const Submission&,std::stop_token)> review;
    // Platform services receive detached data only. The event thread owns the
    // panel, review ID, and decision to launch, cancel or accept a reply.
    std::function<aiprompt::Catalog(std::uint64_t)> offers;
    std::function<bool(aw::Submission)> launch;
    std::function<int(aw::Reply&)> poll;
    std::function<bool(api::RequestId)> cancel;
    std::function<aiprompt::Catalog(std::uint64_t,std::stop_token)> discover;
    std::function<Text()> assistant_error;
    // Optional native composition. The Studio default uses every linked panel.
    std::function<void(dockui::Catalog&)> panels;
    projectui::Files files{};
    // Optional in-process simulation. No implicit provider or document access.
    generation::ui::Generate generate;
    bool images_only{};
    std::shared_ptr<const authoring::Backend> creation;
};

// Opt-in local Studio demo with a synthetic catalog and no transport.
[[nodiscard]] Services simulated_generation();

struct Bitmap {
    Rect bounds;
    std::span<const std::uint32_t> pixels;
    // A side rail can share the desktop's backing store without covering the paper.
    int stride{}, source_x{}; // zero stride means tightly packed
};
struct Frame {
    surface::List background;
    std::vector<Bitmap> images;
    surface::List foreground;
    // The final text run uses measured, left-aligned lines without reflow.
    std::size_t left_from{};
    int left_px{};
    // Workbench runs are centred with an individual pixel em in bounds.height.
    std::size_t measured{};
};
struct Layout {
    Rect client, bar, status, gauge, tools, view, paper, sheets[2];
    int dpi{}, font{};
    int px(int dip) const { return (dip * dpi + 48) / 96; }
};

enum class Presentation { Studio, Standalone };

class App {
public:
    static constexpr int width = 1920, height = 1080;
    static constexpr Bounds whole{0, 0, width, height};
    static constexpr desktop::Viewport minimum{800, 440, 96};
    static constexpr desktop::Viewport initial{1200, 780, 96};
    explicit App(Services services = {}, Presentation = Presentation::Studio);
    ~App();
    void resize(desktop::Viewport);
    void pointer(input::PointerInput, input::TrialDevice = {0, 1});
    void capture_lost(std::optional<std::uint32_t> pointer = {});
    void focus_lost();
    void key(Keys);
    void wheel(int steps);
    void wheel(int steps, int x, int y);
    void close_requested();

    // UTF-8. Uncommitted text never enters the instruction.
    bool text(View);
    bool preedit(View);
    bool commit(View);
    void end_composition();
    bool editing() const { return ai_->editing(); }
    bool composing() const { return ai_->editor().composing(); }
    Rect caret() const { return caret_; }
    std::string_view input_text() const { return ai_->editor().text(); }
    aiprompt::Selection selection() const { return ai_->editor().selection(); }
    const aw::Panel& assistant() const { return *ai_; }
    // Standalone inspector. Studio exposes the active items through workbench().
    const ux::Workspace& controls() const { return ui_; }
    const workbench::Workspace* workbench() const { return workbench_.get(); }
    const dockui::Host* dock() const { return dock_.get(); }
    [[nodiscard]] std::string dock_json(std::string_view, Origin = Origin::Assistant);
    bool set_catalog(const aiprompt::Catalog&);

    // Pull effects after the event. A reply is always bound to its original ID.
    std::optional<Submission> take_submission();
    std::optional<aiprovider::Packet> take_packet(std::stop_token* cancellation = nullptr);
    bool progress(api::RequestId, int percent);
    api::RequestId running() const;
    void reply(api::RequestId, Target, const api::Edit&, View advice);
    void failed(api::RequestId);
    std::optional<Format> picker() const { return picker_; }
    void picked(Path); // empty means cancel
    bool saving() const { return write_.valid(); }
    bool reading() const { return read_.valid() || load_.valid() || read_preset_.valid(); }
    const Opened* opened() const { return opened_.get(); }
    // True while another nonblocking service turn is needed. A hidden or
    // minimized window must not serve its last visible canvas over IPC.
    bool poll(bool window_visible = true);
    bool exiting() const { return exit_; }

    // Session, assistant, workspace and bitmap views expire on successful
    // document replacement. Bitmap views also expire on the next paint.
    std::uint64_t project_id() const { return project_.id; }
    const Path& project_path() const { return project_.path; }
    Bounds canvas_bounds() const { return {0,0,layers().width(),layers().height()}; }
    std::array<Rect, 6> damage() const;
    Frame paint(bool force = false);
    const Layout& layout() const { return layout_; }
    const api::Session& session() const { return *session_; }
    std::span<const std::uint32_t> pixels() const;
    const input::TrialSession& trial() const { return trial_; }
    const Plan& plan() const { return plan_; }
    View status() const;
    Page page() const;
    Id focus() const;
    Id hover() const;
    // Current input plane only. A snapshot for inspection, never an activation token.
    [[nodiscard]] std::vector<ActionInfo> actions() const;
    Rect bounds(Id) const;
    Rect bounds(ux::Id) const;
    bool mouse_captured() const;
    bool unsaved() const;
    int zoom() const;
    int diameter() const;
    bool practicing() const { return practice_; }
private:
    struct Button { surface::Action action; Text label; bool checked{}; };
    struct LineInfo { Text text; int width{}; };
    enum class Gesture { Button, Overlay, Panel, Assistant, Pan, Ink, Trial, Area };
    struct Press { Gesture gesture; std::uint32_t pointer; input::Source source; Id id{}; int x{}, y{}; };

    Services services_;
    // Keep the session alive until both adapters have been destroyed.
    std::unique_ptr<api::Session> session_;
    const desktop::Workspace& workspace() const { return session_->workspace(); }
    const core::Document& doc() const { return session_->document(); }
    const LayerModel& layers() const { return doc().layers(); }
    ux::Workspace ui_{*session_};
    theme::CyberSprite skin_{theme::Contrast::Standard, services_.measure};
    std::unique_ptr<aw::Panel> ai_;
    std::unique_ptr<workbench::Workspace> workbench_;
    std::shared_ptr<dockui::Host> dock_;
    std::shared_ptr<sharedsession::Server> sharing_;
    std::shared_ptr<appclick::Connection> mcp_;
    std::shared_ptr<authoring::State> creation_;
    bool window_visible_{true};
    bool mcp_ready_{};
    Text mcp_error_;
    std::uint64_t review_id_{};
    bool share_card_seen_{};
    std::array<std::vector<std::uint32_t>,2> share_pixels_;
    std::array<Rect,2> share_images_{};
    Text share_note_;
    Layout layout_{};
    std::vector<Button> bar_, items_;
    std::optional<Press> press_;
    Id focus_{control(C::Canvas)}, hover_{};
    Page page_{};
    surface::Overlay overlay_;
    Rect card_{}, body_{}, caret_{};
    Text title_, message_, status_{u8"ブラシ B　消しゴム E　手のひら Space　メニュー F10"};
    int page_index_{}, page_count_{1}, rows_{};
    bool menu_focus_{}, exit_{}, dirty_{}, practice_{}, pixel_ui_{};
    int zoom_{100}, pan_x_{}, pan_y_{}, radius_{6}, density_{100}, pressure_{};
    bool full_{true}, chrome_{}, status_changed_{}, overlay_changed_{}, pressure_changed_{};
    bool refresh_after_ink_{}, trial_changed_{};
    Rect ink_damage_{};
    std::vector<std::uint16_t> gray_;
    mutable std::vector<std::uint32_t> pixels_;
    std::vector<std::uint32_t> scaled_, panel_pixels_, trials_[2];
    input::TrialDevice device_{0, 1}, press_device_{};
    std::set<input::TrialDevice> axes_;
    input::TrialSession trial_{device_};
    input::InputFilter filter_;
    PressureCurve filter_curve_;
    std::optional<desktop::Viewport> pending_size_;
    std::uint64_t catalog_revision_{};
    std::future<aiprompt::Catalog> offers_;
    std::stop_source catalog_stop_;
    bool have_models_{}, line_choice_{};
    Plan plan_;
    std::optional<aw::Submission> submission_;
    std::optional<aw::Reply> deferred_reply_;
    api::RequestId in_flight_{}, cancelling_{};
    std::future<Reply> worker_;
    std::stop_source stop_;
    std::stop_source pull_stop_{std::nostopstate};
    std::future<generation::ui::Result> image_worker_;
    std::stop_source image_stop_{std::nostopstate};
    generation::ui::Preview image_preview_;
    bool image_modal_{};
    surface::List ai_commands_;
    Rect ai_box_{}, area_box_{};
    std::vector<LineInfo> lines_;
    std::optional<Format> picker_;
    struct Project {
        std::uint64_t id{};
        Path path;
        std::shared_ptr<const projectui::Buffer> baseline;
    };
    struct Candidate {
        std::unique_ptr<api::Session> session;
        Project project;
        View issue{}; // static diagnostic, never a view of the input bytes
    };
    Project project_, writing_;
    std::future<Candidate> load_;
    Candidate next_;
    Target opening_{};
    projectui::Version expected_;
    std::future<bool> write_;
    std::future<std::shared_ptr<const Opened>> read_;
    std::future<std::optional<presets::Preset>> read_preset_;
    std::shared_ptr<const Opened> opened_;
    std::stop_source read_stop_;
    Bitmap inspection_;
    Text inspection_note_;
    std::vector<std::uint32_t> inspection_pixels_;
    Format format_{};
    Path pending_path_;
    Target saved_target_{};
    bool save_close_{}, copying_{};

    bool on_workbench() const {
        return workbench_ && !practice_ && !overlay_.active() && !ai_->active();
    }
    std::unique_ptr<aw::Panel> make_panel(api::Session&, bool studio);
    std::unique_ptr<workbench::Workspace> make_workbench(api::Session&, aw::Panel&, bool imported = false);
    void studio_layout();
    void position_paper();
    std::shared_ptr<dockui::Host> make_dock(api::Session&, workbench::Workspace&);
    void resize_standalone(desktop::Viewport);
    void place_sheets();
    void studio_pointer(input::PointerInput, input::TrialDevice);
    void dispatch_request();
    void complete_request();
    void readback(std::vector<std::uint32_t>&) const;
    void arrange();
    void redraw() { full_ = true; }
    void notify(Text);
    void build_bar();
    bool can_undo() const { return undo_available(doc()); }
    bool panel_enabled(const ux::Item& item) const {
        return item.action.enabled && (item.id!=C::Undo || can_undo());
    }
    bool bar_enabled(const Button&) const;
    void show(Page, int index = 0);
    void dismiss();
    void back();
    void rebuild();
    void turn(int);
    void activate(Id);
    void choose(C);
    void finish_panel(ux::Result, Target before);
    void sync_panels(bool repaint = true);
    void route_panel(surface::Input);
    Id panel_id(ux::Id) const;
    void history(bool redo);
    std::optional<LayerId> layer_row(Id) const;
    void layer(Id);
    LayerInfo selected() const;
    void start_prompt(bool reload = false);
    bool guide(C c) const {
        return c == (ai_->page() == aw::Page::Result ? C::Prompt : C::Results);
    }
    void load_catalog();
    void update_ai(aw::Update);
    void refresh_ai();
    void launch_image();
    void poll_image();
    Frame paint_image();
    bool reviewing_image() const {
        return ai_->active() && ai_->image_mode() && ai_->page()==aw::Page::Result && ai_->text_px() &&
               ai_->field_.visible();
    }
    void select_area(input::PointerInput);
    bool submission_current();
    void ai_notice(Text);
    void close_ai();
    void ai_key(Keys);
    void edit_key(Keys);
    std::vector<LineInfo> wrap(View, int width);
    int measure(View) const;
    int line_height() const { return layout_.px(23); }
    void request_file(Format, bool close = false, bool save_as = false);
    void read_project(Path);
    void import_image();
    void poll_project();
    bool needs_switch_confirmation() const;
    void switch_document();
    void retire_assistant() noexcept;
    void save_to(Path);
    void save_failed(View);
    void poll_save();
    void poll_open();
    void poll_preset();
    bool can_apply_ink() const;
    void apply_ink();
    void rebuild_inspection();
    void draw_inspection(Frame&) const;
    bool sharing_action_ready(Id id) const {
        if (creation_card()) return creation_ready(id);
        return ((id!=ShareStart && id!=ShareCopy && id!=McpView && id!=McpPropose) || share_card_seen_) &&
               (id!=ShareAccept || review_id_);
    }
    bool creation_card() const {
        return page_==Page::Consent || page_==Page::Running || page_==Page::Results;
    }
    bool creation_ready(Id) const;
    bool creation_busy() const;
    bool creation_result() const;
    api::RequestId creation_running() const;
    creative::Scope creation_scope() const;
    bool open_creation();
    void init_creation();
    void reset_creation();
    void creation_draft(aw::Command);
    void reference_chosen(Path);
    void draw_references();
    void poll_creation();
    void creation_action(Id);
    void rebuild_creation();
    void draw_creation(Frame&);
    void resume_draft(Text note = {});
    void mcp_action(Id);
    void rebuild_mcp();
    void stop_mcp(Text error = {});
    void poll_mcp();
    View mcp_status() const;
    Bounds mcp_visible(Bounds) const;
    bool open_mcp_prompt();
    void load_mcp_models();
    void submit_mcp(aw::Submission);
    void sharing_action(Id);
    void rebuild_sharing();
    void draw_share_review(Frame&);
    void stop_sharing();
    void poll_sharing(bool window_visible);
    workbench::SharingStatus sharing_status() const;
    bool sharing_busy() const;
    Bounds visible_document() const;
    bool blocked() const { return picker_.has_value() || (saving() && (save_close_ || copying_)) || exit_; }

    Id hit(int, int) const;
    surface::Input local_input(surface::Input) const;
    void release();
    void stroke(input::PointerInput);
    void measure_trial(input::PointerInput, input::TrialDevice);
    void practice(Id);
    void raster(Bounds);
    void drain_preview();
    void paper(Frame&, Rect);
    void panels(Frame&);
    void draw_bar(surface::List&);
    void draw_status(surface::List&) const;
    void draw_gauge(surface::List&) const;
    void draw_trial(Frame&, bool labels);
    void draw_overlay(surface::List&);
    void button(surface::List&, const Button&, bool modal) const;
};

inline Text utf8(std::string_view s) { return {s.begin(), s.end()}; }
inline std::string bytes(View s) { return {s.begin(), s.end()}; }
inline Text number(std::uint64_t n) { return utf8(std::to_string(n)); }


// File and layer names are untrusted. Keep their original bytes in storage.
inline Text checked_label(std::string_view value) {
    if (value.empty() || value.size()>1024 || value.find('\n')!=value.npos) return {};
    const auto safe = aw::checked_text(value,1024);
    return safe && *safe==value ? utf8(value) : Text{};
}


int self_test();
} // namespace slopigment::studio::gui
