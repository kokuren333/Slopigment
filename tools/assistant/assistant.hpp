// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "schema.hpp"
#include "modules/integration/module.hpp"
#include "product/ux/module.hpp"
#include "product/workbench/stabilizer.hpp"
#include "product/presets/registry.hpp"
#include <memory>
#include <optional>
#include <set>

namespace assistant {
namespace api = slopigment::studio::integration;
namespace input = slopigment::studio::input;
namespace ui = slopigment::studio::desktop;
namespace ux = slopigment::studio::ux;
namespace core = slopigment::studio::core;
namespace pen_presets = slopigment::studio::presets;
using slopigment::Bounds;
using slopigment::Brush;
using slopigment::studio::Target;
using slopigment::studio::Verdict;

inline constexpr string_view version = "1.0.0";
inline constexpr string_view guide_uri = "slopigment://assistant/getting-started";
inline constexpr int max_side = 4096;
inline constexpr int max_pixels = 4194304;
inline constexpr int max_render = 65536;
inline constexpr int max_layers = 32;
inline constexpr int padded_pixels = 16777216;
// At most 4096 padded tiles shared by all layers, plus bounded headers.
inline constexpr int project_bytes = 8*padded_pixels + 2*1024*1024;
inline constexpr std::size_t project_chunk = max_string/4*3;
inline constexpr int max_batch = 1024;
inline constexpr int max_contact = 4096;
inline constexpr std::uint64_t max_ink_work = 64000000;

class Engine;
using Handler = Json (Engine::*)(const Json&);

struct Operation {
    string id, purpose;
    Json input, output;
    Handler run;
    Array example; // complete, self-contained list of {op,args} calls for a fresh process
    string permission, changes, history, requires_state;
    Array devices;
    Array bindings;
    bool read_only() const { return permission == "read"; }
    string group() const { return id.substr(0,id.find('.')); }
    Json summary() const;
    Json describe() const;
};
const std::vector<Operation>& catalog();
const Operation* lookup(string_view id);
string guide();
string help(const Operation* detail = nullptr);
const Json& coverage();
Json limits();

string base64(string_view bytes);
Json serialize(Target target);
Json serialize(Bounds bounds);
Target read_target(const Json& j);
void require_ready(Verdict verdict);
void require_ready(const core::Result& result);
Bounds read_region(const Json& j, int width, int height, int budget);
string_view control_name(ui::Control control);

// All public operations enter here. No file, network, thread or shell interface.
class Engine {
public:
    Json call(string_view id, const Json& args);
    Json line(const Json& request);

private:
    friend const std::vector<Operation>& catalog();
    std::unique_ptr<api::Session> session;
    const core::Document& doc() const { return session->document(); }
    const slopigment::LayerModel& layers() const { return doc().layers(); }
    const ui::Workspace& workspace() const { return session->workspace(); }

    Brush brush{6,0,false};
    int stabilization{};
    pen_presets::PenRegistry brush_registry;
    string brush_profile_id{pen_presets::stock_ids.front()};
    int brush_pickup{}, brush_deposit{65535};
    bool brush_wet{};
    bool pressure_width{}, pressure_opacity{true};
    slopigment::studio::workbench::Stabilizer stabilizer;
    int density = 100;
    int pan_x = 0, pan_y = 0, zoom = 100;
    input::InputFilter filter;
    input::TrialDevice device{1,1};
    input::TrialSession trial{device};
    std::set<input::TrialDevice> devices{device};
    bool calibrating = false;
    enum class Route { Idle, Raw, Ink };
    Route route = Route::Idle;
    int points = 0;
    std::uint64_t work = 0;
    std::optional<slopigment::Sample> last_point;
    Json last_batch;
    api::RequestId request = 0;

    std::uint64_t project_id{};
    Target saved_target{}, upload_target{};
    std::vector<std::uint8_t> saved, upload;

    void check_layer_budget() const;
    Json changed(Target before, Bounds damage = {}) const;
    Json edit_layer(ux::Edit edit, const Json& args, int value = 0);
    Json batch(const Json& args, Route kind);
    void reset_contact();
    Json calibration_state() const;
    Json settings() const;
    Json profile_settings() const;
    Json preview_pixels(Bounds area, api::RequestId id = 0) const;
    Json proposal_state() const;
    void check_request(const Json& args) const;
    Json apply_action(ui::Action action);

    Json capabilities(const Json&);
    Json search(const Json&);
    Json describe(const Json&);
    Json example(const Json&);
    Json getting_started(const Json&);
    Json inventory(const Json&);

    Json create(const Json&);
    Json state(const Json&);
    Json render(const Json&);
    Json export_png(const Json&);
    Json project_save(const Json&);
    Json project_open(const Json&);
    Json layer_create(const Json&);
    Json layer_select(const Json&);
    Json layer_visible(const Json&);
    Json layer_lock(const Json&);
    Json layer_opacity(const Json&);
    Json undo(const Json&);
    Json redo(const Json&);
    Json brush_set(const Json&);
    Json brush_profile(const Json&);
    Json brush_presets(const Json&);
    Json brush_register(const Json&);
    Json brush_stabilization(const Json&);
    Json color_pick(const Json&);
    Json color_density(const Json&);

    Json samples(const Json&);
    Json ink(const Json&);
    Json cancel(const Json&);
    Json last(const Json&);
    Json pressure_control(const Json&);
    Json pressure_line(const Json&);
    Json pressure_preview(const Json&);

    Json workspace_state(const Json&);
    Json workspace_render(const Json&);
    Json control(const Json&);
    Json key(const Json&);
    Json resize(const Json&);
    Json pan(const Json&);
    Json wheel(const Json&);
    Json view_render(const Json&);

    Json prepare(const Json&);
    Json dispatch(const Json&);
    Json receive(const Json&);
    Json compare(const Json&);
    Json accept(const Json&);
    Json reject(const Json&);
    Json stop(const Json&);
};

class Protocol {
    Engine engine;
    string session;
    bool initialized = false;
    bool structured = false;
    Json handle(string_view method, const Json& params);
public:
    Protocol() = default;
    explicit Protocol(string_view selected) : session(selected) {}
    // nullopt indicates a notification. JSON-RPC errors still have an envelope.
    std::optional<Json> rpc(const Json& envelope);
    Json cli(const Json& envelope);
};
Json rpc_error(const Json& id, int code, string_view message, const Json& data = nullptr);
Json cli_error(const Failure& e);
} // namespace assistant
