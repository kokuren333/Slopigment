// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/core/module.hpp"
#include "product/shared/surface.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
namespace slopigment::studio::gui {
using surface::Id;
constexpr Id control(desktop::Control c) { return static_cast<Id>(c) + 1; }

enum Command : std::uint32_t {
    FileMenu = 100, EditMenu, LayerMenu, ViewMenu, AiMenu, HelpMenu,
    Size2, Size4, Size8, Size12, Size20, Size36, Practice, FreeText, Undo, Redo,
    Save, Export, Quit, PixelUI, NewLayer, Visibility, Lock, Opacity25, Opacity50,
    Opacity75, Opacity100, Previous, Next, Back, Settings, Models, Efforts,
    Full, Center, Composition, Lines, Values, ApplySettings, Field, Line, ApplyText,
    SendNow, Discard, SaveClose, WritePsd, Replace, ResetTrial, DefaultTrial, ApplyTrial,
    ReloadModels, OpenFile, SaveCopy, ApplyInk, SaveAs, WritePng, ImportFile, SwitchDocument,
    ShareMenu, ShareStart, ShareCopy, ShareStop, ShareReview, ShareReject, ShareAccept,
    McpMenu, McpView, McpPropose,
    CommandEnd, AssistantBase = 200, PanelBase = 65536, Row = 1000
};

enum class Key { Other, Tab, Enter, Escape, Space, Back, Delete, Left, Right, Up, Down,
                 Home, End, PageUp, PageDown, F6, F8, F10, A, B, C, D, E, N, P, R, S, V, X, Y, Z, O };
struct Keys {
    Key key;
    bool ctrl{}, shift{}, repeat{}, down{true};
};

// A stable source ID describes a user action, never a document layer or a
// permission to execute it. Only Bound and Partial have an offline operation.
enum class Access { Bound, Partial, Local, Unsupported, Reserved };
constexpr std::string_view access_name(Access access) {
    switch (access) {
    case Access::Bound: return "bound";
    case Access::Partial: return "partial";
    case Access::Local: return "gui_only";
    case Access::Unsupported: return "unsupported";
    case Access::Reserved: return "reserved";
    }
    return {};
}
// Zero denotes a gesture, key or platform event without a static button ID.
struct Route {
    std::string_view source, operation, path;
    std::uint32_t button;
    std::optional<int> number{}; // a negative wheel step is a real value
    std::string_view text = {};
    Access access = Access::Bound;
};
constexpr Route partial(Route r) { r.access = Access::Partial; return r; }
constexpr Route local(std::string_view source, Id id = 0) {
    return {source, {}, {}, id, {}, {}, Access::Local};
}
constexpr Route unsupported(std::string_view source, Id id = 0) {
    return {source, {}, {}, id, {}, {}, Access::Unsupported};
}
constexpr Route reserved(std::string_view source, Id id) {
    return {source, {}, {}, id, {}, {}, Access::Reserved};
}

inline constexpr Route routes[]{
    local("preview.fileMenu", FileMenu),
    local("preview.editMenu", EditMenu),
    local("preview.layerMenu", LayerMenu),
    local("preview.viewMenu", ViewMenu),
    local("preview.aiMenu", AiMenu),
    local("preview.helpMenu", HelpMenu),
    local("preview.previous", Previous),
    local("preview.next", Next),
    local("preview.back", Back),
    unsupported("preview.settings", Settings),
    unsupported("preview.effort", Efforts),
    reserved("preview.applySettings", ApplySettings),
    unsupported("preview.field", Field),
    unsupported("preview.line", Line),
    unsupported("preview.applyText", ApplyText),
    local("preview.discard", Discard),
    local("preview.saveClose", SaveClose),
    local("preview.replace", Replace),
    {"preview.size2", "brush.set", "radius", Size2, 1},
    {"preview.size4", "brush.set", "radius", Size4, 2},
    {"preview.size8", "brush.set", "radius", Size8, 4},
    {"preview.size12", "brush.set", "radius", Size12, 6},
    {"preview.size20", "brush.set", "radius", Size20, 10},
    {"preview.size36", "brush.set", "radius", Size36, 18},
    {"preview.undo", "history.undo", "", Undo},
    {"preview.redo", "history.redo", "", Redo},
    partial({"preview.save", "project.save", "", Save}),
    partial({"preview.saveAs", "project.save", "", SaveAs}),
    partial({"preview.png", "document.export", "", WritePng}),
    {"preview.layerNew", "layer.create", "", NewLayer},
    {"preview.layerSelect", "layer.select", "layer", Row},
    {"preview.visibility", "layer.visible", "visible", Visibility},
    {"preview.lock", "layer.lock", "locked", Lock},
    {"preview.opacity25", "layer.opacity", "opacity", Opacity25, 16384},
    {"preview.opacity50", "layer.opacity", "opacity", Opacity50, 32768},
    {"preview.opacity75", "layer.opacity", "opacity", Opacity75, 49151},
    {"preview.opacity100", "layer.opacity", "opacity", Opacity100, 65535},
    {"preview.trialStart", "pressure.control", "command", Practice, {}, "start"},
    {"preview.trialMeasure", "pressure.line", "samples[]", 0},
    partial({"preview.trialSheets", "pressure.preview", "", 0}),
    {"preview.trialReset", "pressure.control", "command", ResetTrial, {}, "reset"},
    {"preview.trialDefault", "pressure.control", "command", DefaultTrial, {}, "default"},
    {"preview.trialAccept", "pressure.control", "command", ApplyTrial, {}, "accept"},
    {"preview.trialCancel", "pressure.control", "command", 0, {}, "cancel"},
    {"preview.toolBrush", "workspace.key", "key", 0, {}, "brush"},
    {"preview.toolEraser", "workspace.key", "key", 0, {}, "eraser"},
    {"preview.temporaryHand", "workspace.key", "key", 0, {}, "hand"},
    {"preview.panels", "workspace.key", "key", 0, {}, "panels"},
    local("preview.pixelPanels", PixelUI),
    partial({"preview.pan", "view.pan", "dx", 0}),
    partial({"preview.wheel", "view.wheel", "ticks", 0}),
    {"preview.picker", "color.pick", "x", 0},
    partial({"preview.pen", "pen.samples", "samples[].source", 0, {}, "pen"}),
    partial({"preview.history", "pen.samples", "samples[]", 0}),
    partial({"preview.mouse", "pen.samples", "samples[].source", 0, {}, "mouse"}),
    {"preview.cancel", "pen.cancel", "", 0},
    partial({"preview.capture", "pen.cancel", "", 0}),
    partial({"preview.focusLost", "pen.cancel", "", 0}),
    partial({"preview.resize", "workspace.resize", "dpi", 0}),
    local("preview.text"),
    local("preview.preedit"),
    local("preview.commit"),
    local("preview.endComposition"),
    local("preview.areaDrag"),
    unsupported("preview.fullLayer", Full),
    unsupported("preview.center", Center),
    reserved("preview.topic1", Composition),
    reserved("preview.topic2", Lines),
    reserved("preview.topic3", Values),
    unsupported("preview.model", Models),
    unsupported("preview.draft", FreeText),
    unsupported("preview.confirm", SendNow),
    unsupported("preview.poll", 0),
    partial({"preview.openFile", "project.open", "", OpenFile}),
    unsupported("preview.importFile", ImportFile),
    local("preview.switchDocument", SwitchDocument),
    unsupported("preview.saveCopy", SaveCopy),
    unsupported("preview.export", Export),
    unsupported("preview.writePsd", WritePsd),
    unsupported("preview.reloadModels", ReloadModels),
    unsupported("preview.applyInk", ApplyInk),
    local("preview.shareMenu",ShareMenu),
    local("preview.shareStart",ShareStart),
    local("preview.shareCopy",ShareCopy),
    local("preview.shareStop",ShareStop),
    local("preview.shareReview",ShareReview),
    local("preview.shareReject",ShareReject),
    local("preview.shareAccept",ShareAccept),
    local("preview.mcpMenu",McpMenu),
    local("preview.mcpView",McpView),
    local("preview.mcpPropose",McpPropose),
    local("preview.close", Quit),
    partial({"preview.pen.pointerId", "pen.samples", "samples[].pointer", 0}),
    partial({"preview.pen.ptPixelLocation", "pen.samples", "samples[].x", 0}),
    unsupported("preview.pen.sourceDevice", 0),
    partial({"preview.pen.pointerFlags", "pen.samples", "samples[].contact", 0}),
    unsupported("preview.pen.historyCount", 0),
    partial({"preview.pen.penMask", "pen.samples", "samples[].pressure", 0}),
    partial({"preview.pen.pressure", "pen.samples", "samples[].pressure", 0}),
};
// Validate each input plane independently. An alias on a different plane
// (e.g. Back on a confirmation card and on the assistant) is intentional.
constexpr bool valid_routes(const auto& list) {
    for (std::size_t i=0; i<std::size(list); ++i) {
        const auto& r=list[i];
        const bool bound=r.access==Access::Bound || r.access==Access::Partial;
        if (r.source.empty() || access_name(r.access).empty() || bound==r.operation.empty() ||
            (r.number && !r.text.empty()) || (!bound && !r.path.empty()) ||
            (r.path.empty() && (r.number || !r.text.empty()))) return false;
        if (r.button>=Size2 && r.button<=Size36 &&
            (r.operation!="brush.set" || r.path!="radius" || !r.number || *r.number<1 || *r.number>1024)) return false;
        if (r.button>=Opacity25 && r.button<=Opacity100 &&
            (r.operation!="layer.opacity" || r.path!="opacity" || !r.number || *r.number<0 || *r.number>65535)) return false;
        for (std::size_t j=0; j<i; ++j)
            if (list[j].source==r.source || (r.button && list[j].button==r.button)) return false;
    }
    return true;
}
constexpr bool complete_commands(const auto& list) {
    std::array<bool,CommandEnd-FileMenu> seen{};
    bool row=false;
    for (const auto& r:list) {
        if (!r.button) continue;
        if (r.button==Row) {
            if (row || r.operation!="layer.select" || r.path!="layer") return false;
            row=true;
        } else {
            if (r.button<FileMenu || r.button>=CommandEnd || seen[r.button-FileMenu]) return false;
            seen[r.button-FileMenu]=true;
        }
    }
    for (bool found:seen) if (!found) return false;
    return row;
}
static_assert(valid_routes(routes) && complete_commands(routes));

constexpr const Route* button_route(Id id) {
    if (id) for (const auto& r:routes) if (r.button==id) return &r;
    return nullptr;
}
constexpr const Route* source_route(std::string_view source) {
    for (const auto& r:routes) if (r.source==source) return &r;
    return nullptr;
}
constexpr int preset_diameter(Id id) {
    return id>=Size2 && id<=Size36 ? 2 * button_route(id)->number.value() : 0;
}
// Preserve the public C array used by both presentations.
inline constexpr int sizes[]{preset_diameter(Size2),preset_diameter(Size4),preset_diameter(Size8),
                             preset_diameter(Size12),preset_diameter(Size20),preset_diameter(Size36)};
static_assert(std::size(sizes)==Size36-Size2+1);
constexpr int opacity_value(Id id) {
    return id>=Opacity25 && id<=Opacity100 ? *button_route(id)->number : -1;
}
constexpr int next_radius(int radius) { return radius>=18 ? 1 : std::min(18,radius*2); }
constexpr int next_density(int density) {
    return density==100 ? 75 : density==75 ? 50 : density==50 ? 25 : 100;
}

// The desktop tracks locks. The document also refuses undo on a hidden
// or transparent history layer, which need not be the selected layer.
inline bool undo_available(const core::Document& doc) {
    const auto layer=doc.undo_layer();
    if (!layer || doc.drawing() || doc.locked(*layer)) return false;
    const auto& stack=doc.layers();
    for (auto i=stack.layer_count(); i>1; --i) {
        const auto row=stack.layer_at(i-1);
        if (row.id==*layer) return row.visible && row.opacity!=0;
    }
    return false;
}
inline desktop::Workspace desktop_snapshot(desktop::Workspace view, const core::Document& doc) {
    view.set_history(undo_available(doc),doc.redo_depth()!=0);
    return view;
}

// These are logical keys and controls in the shared desktop. Display names
// are available even for controls the offline dispatcher must never invoke.
struct DesktopControl { std::string_view name; Route route; };
constexpr DesktopControl direct(desktop::Control c, std::string_view source, std::string_view name,
                                Access access=Access::Bound) {
    return {name,{source,"workspace.control","control",control(c),{},name,access}};
}
inline constexpr DesktopControl desktop_controls[]{
    direct(desktop::Control::Canvas, "desktop.Control.Canvas", "canvas"),
    direct(desktop::Control::Brush, "desktop.Control.Brush", "brush"),
    direct(desktop::Control::Eraser, "desktop.Control.Eraser", "eraser"),
    direct(desktop::Control::Hand, "desktop.Control.Hand", "hand"),
    direct(desktop::Control::Picker, "desktop.Control.Picker", "picker"),
    direct(desktop::Control::Size, "desktop.Control.Size", "size"),
    direct(desktop::Control::Undo, "desktop.Control.Undo", "undo"),
    direct(desktop::Control::Redo, "desktop.Control.Redo", "redo"),
    direct(desktop::Control::Panels, "desktop.Control.Panels", "panels"),
    direct(desktop::Control::Color, "desktop.Control.Color", "color"),
    direct(desktop::Control::Navigator, "desktop.Control.Navigator", "navigator"),
    {"layers",partial({"desktop.Control.Layers","layer.select","layer",control(desktop::Control::Layers)})},
    direct(desktop::Control::LeftHand, "desktop.Control.LeftHand", "left_hand"),
    direct(desktop::Control::Assistant, "desktop.Control.Assistant", "assistant", Access::Partial),
    {"prompt",unsupported("desktop.Control.Prompt",control(desktop::Control::Prompt))},
    {"scope",unsupported("desktop.Control.Scope",control(desktop::Control::Scope))},
    {"send",unsupported("desktop.Control.Send",control(desktop::Control::Send))},
    {"progress",unsupported("desktop.Control.Progress",control(desktop::Control::Progress))},
    {"cancel",partial({"desktop.Control.Cancel","proposal.cancel","request",control(desktop::Control::Cancel)})},
    {"recover",unsupported("desktop.Control.Recover",control(desktop::Control::Recover))},
    {"results",unsupported("desktop.Control.Results",control(desktop::Control::Results))},
    {"compare",partial({"desktop.Control.Compare","proposal.compare","request",control(desktop::Control::Compare)})},
    {"reject",partial({"desktop.Control.Reject","proposal.reject","request",control(desktop::Control::Reject)})},
    {"accept",partial({"desktop.Control.Accept","proposal.accept","request",control(desktop::Control::Accept)})}
};
static_assert(std::size(desktop_controls)==desktop::control_count);
constexpr bool directly_callable(const DesktopControl& item) {
    return item.route.operation=="workspace.control";
}
constexpr std::optional<desktop::Control> direct_control(std::string_view name) {
    for (const auto& item:desktop_controls)
        if (directly_callable(item) && item.name==name) return desktop::Control(item.route.button-1);
    return {};
}
static_assert([]{
    std::array<Route,desktop::control_count> controls{};
    for (std::size_t i=0; i<desktop::control_count; ++i) {
        const auto& item=desktop_controls[i];
        controls[i]=item.route;
        if (item.route.button!=i+1 || item.name.empty()) return false;
        if (directly_callable(item) && (item.route.path!="control" || item.name!=item.route.text ||
            i>=std::size_t(desktop::Control::Prompt))) return false;
        for (std::size_t j=0; j<i; ++j)
            if (desktop_controls[j].name==item.name) return false;
    }
    return valid_routes(controls);
}());

struct LogicalKey { desktop::Key key; Route route; bool release{}; };
inline constexpr LogicalKey logical_keys[]{
    {desktop::Key::Next, {"desktop.Key.Next","workspace.key","key",0,{},"next"}},
    {desktop::Key::Previous, {"desktop.Key.Previous","workspace.key","key",0,{},"previous"}},
    {desktop::Key::Activate, partial({"desktop.Key.Activate","workspace.key","key",0,{},"activate"})},
    {desktop::Key::Escape, {"desktop.Key.Escape","workspace.key","key",0,{},"escape"}},
    {desktop::Key::Panels, {"desktop.Key.Panels","workspace.key","key",0,{},"panels"}},
    {desktop::Key::Brush, {"desktop.Key.Brush","workspace.key","key",0,{},"brush"}},
    {desktop::Key::Eraser, {"desktop.Key.Eraser","workspace.key","key",0,{},"eraser"}},
    {desktop::Key::Hand, {"desktop.Key.Hand","workspace.key","key",0,{},"hand"},true},
    {desktop::Key::Picker, {"desktop.Key.Picker","workspace.key","key",0,{},"picker"},true},
    {desktop::Key::TemporaryEraser, {"desktop.Key.TemporaryEraser","workspace.key","key",0,{},"temporary_eraser"},true},
    {desktop::Key::Undo, {"desktop.Key.Undo","workspace.key","key",0,{},"undo"}},
    {desktop::Key::Redo, {"desktop.Key.Redo","workspace.key","key",0,{},"redo"}},
    {desktop::Key::Compare, unsupported("desktop.Key.Compare")},
    {desktop::Key::Reject, unsupported("desktop.Key.Reject")},
    {desktop::Key::Recover, unsupported("desktop.Key.Recover")}
};
constexpr const LogicalKey* logical_key(std::string_view name) {
    if (!name.empty()) for (const auto& k:logical_keys) if (k.route.text==name) return &k;
    return nullptr;
}
static_assert([] {
    std::array<Route,std::size_t(desktop::Key::Recover)+1> keys{};
    if (keys.size()!=std::size(logical_keys)) return false;
    for (std::size_t i=0; i<keys.size(); ++i) {
        const auto& k=logical_keys[i];
        keys[i]=k.route;
        if (std::size_t(k.key)!=i) return false;
        if (!k.route.operation.empty() && (k.route.operation!="workspace.key" || k.route.path!="key" ||
            logical_key(k.route.text)!=&k || k.key>=desktop::Key::Compare)) return false;
        if (k.release != (k.key==desktop::Key::Hand || k.key==desktop::Key::Picker ||
                          k.key==desktop::Key::TemporaryEraser)) return false;
    }
    return valid_routes(keys);
}());

// Physical keys have context-dependent meanings. Record the paint shortcut
// separately from the logical desktop event. No raw key injection is offered.
constexpr Route key_alias(std::string_view source, Route r) {
    r.source=source;
    r.button=0;
    return r;
}
constexpr Id history_shortcut(Keys k) {
    if (!k.down || !k.ctrl || (k.key!=Key::Z && k.key!=Key::Y)) return 0;
    return k.key==Key::Y || k.shift ? Redo : Undo;
}
inline constexpr Route key_routes[]{
    unsupported("gui.Key.Other"),
    partial(key_alias("gui.Key.Tab",*source_route("preview.panels"))),
    partial(key_alias("gui.Key.Enter",logical_keys[std::size_t(desktop::Key::Activate)].route)),
    partial(key_alias("gui.Key.Escape",*source_route("preview.cancel"))),
    partial(key_alias("gui.Key.Space",*source_route("preview.temporaryHand"))),
    local("gui.Key.Back"), local("gui.Key.Delete"),
    local("gui.Key.Left"), local("gui.Key.Right"), local("gui.Key.Up"), local("gui.Key.Down"),
    local("gui.Key.Home"), local("gui.Key.End"), local("gui.Key.PageUp"), local("gui.Key.PageDown"),
    local("gui.Key.F6"), unsupported("gui.Key.F8"), local("gui.Key.F10"),
    local("gui.Key.A"), key_alias("gui.Key.B",*source_route("preview.toolBrush")),
    local("gui.Key.C"), key_alias("gui.Key.D",*button_route(DefaultTrial)),
    key_alias("gui.Key.E",*source_route("preview.toolEraser")),
    key_alias("gui.Key.N",*button_route(NewLayer)), key_alias("gui.Key.P",*button_route(Practice)),
    key_alias("gui.Key.R",*button_route(ResetTrial)), key_alias("gui.Key.S",*button_route(Save)),
    local("gui.Key.V"), unsupported("gui.Key.X"),
    key_alias("gui.Key.Y",*button_route(history_shortcut({Key::Y,true}))),
    key_alias("gui.Key.Z",*button_route(history_shortcut({Key::Z,true}))),
    key_alias("gui.Key.O",*button_route(OpenFile))
};
static_assert(valid_routes(key_routes) && std::size(key_routes)==std::size_t(Key::O)+1);
} // namespace slopigment::studio::gui
