// SPDX-License-Identifier: Apache-2.0
#include "product/panels/host/host.hpp"
#include "tools/assistant/json.hpp"
#include "dock_guide.hpp"
#include <algorithm>
#include <limits>

namespace slopigment::studio::dockui {
namespace {
using assistant::Json;
using assistant::Array;
using assistant::Object;
using gui::bytes;

std::string_view verdict(Verdict v) {
    switch (v) {
    case Verdict::Ready: return "ready";
    case Verdict::Stale: return "stale";
    case Verdict::Busy: return "busy";
    default: return "invalid";
    }
}
Json target_json(Target t) {
    return Object{{"document",t.document},{"revision",t.revision},{"layer",t.layer}};
}
Json panel_name(Kind k) {
    if (k==Kind::None) return nullptr;
    return names[static_cast<std::size_t>(k)];
}
Json state_json(State state) {
    return Object{{"open",state.open},{"width_dip",state.width_dip},{"panel",panel_name(state.active)}};
}
Kind panel_kind(const Json& value) {
    if (value.null()) return Kind::None;
    if (value.text()) {
        const auto it=std::ranges::find(names,value.str());
        if (it!=names.end()) return static_cast<Kind>(it-names.begin());
    }
    assistant::fail("invalid_panel","パネル名を確認してください");
}
bool fields(const Json& obj,std::initializer_list<std::string_view> keys) {
    return obj.object() && obj.obj().size()==keys.size() &&
           std::ranges::all_of(keys,[&](auto k){return obj.has(k);});
}
std::uint64_t integer(const Json& obj,std::string_view key) {
    const auto& value=obj.at(key);
    if (!value.integer()) assistant::fail("invalid_number","非負の整数が必要です");
    return value.u64();
}
int width(const Json& obj) {
    const auto& value=obj.at("width_dip");
    if (!value.integer()) assistant::fail("invalid_width","幅は DIP の整数で指定してください");
    return value.as_int();
}
} // namespace

std::string Host::request(std::string_view line,Origin origin,bool blocked) {
    const auto invalid=Result{true,false,Verdict::Invalid,u8"操作または引数を確認してください"};
    const auto stale=Result{true,false,Verdict::Stale,u8"対象が変わりました。dock.inspect で再確認してください"};
    const bool locked=blocked || busy();
    const auto reply=[&](const Result& r) {
        return Object{{"version",1},{"verdict",verdict(r.verdict)},{"changed",r.changed},
                      {"message",bytes(r.message)},{"busy",locked},{"state",state_json(state_)},
                      {"ink_format",generation::has_color(session_.document()) ? "rgba16" : "gray16"},
                      {"ink_radius_px",workspace_.diameter()/2},
                      {"radius_applied",tools_.radius_px==workspace_.diameter()/2},
                      {"target",target_json(session_.document().target())},{"epoch",epoch_}};
    };
    const auto inspect=[&]() {
        auto out=reply({true,false,Verdict::Ready,{}});
        Array panels,controls;
        for (auto k:tabs_) panels.push_back(panel_name(k));
        for (const auto& item:items_) {
            const auto& a=item.action;
            const auto b=a.bounds;
            Object description{{"app_id",a.id},{"label",bytes(item.label)},{"operation",item.operation},
                               {"enabled",a.enabled && !locked},{"selected",item.selected},
                               {"bounds",Array{b.x,b.y,b.width,b.height}}};
            if (item.local) {
                description["id"]=item.local;
                if (a.enabled && !locked)
                    description["invoke"]=Object{{"version",1},{"op","dock.activate"},
                        {"expected",target_json(rendered_)},{"epoch",epoch_},{"panel",panel_name(state_.active)},
                        {"id",item.local},{"operation",item.operation}};
            }
            controls.emplace_back(std::move(description));
        }
        out["panels"]=std::move(panels);
        out["controls"]=std::move(controls);
        out["dpi"]=layout_.viewport.dpi;
        out["exclusive"]=layout_.exclusive;
        const auto c=tools_.foreground;
        out["pressure_enabled"]=workspace_.pressure_enabled();
        out["density_percent"]=workspace_.density();
        const auto pen_id = tools_.pens.active_id();
        Array catalog;
        std::size_t i{};
        for (const auto& pen : tools_.pens.registry.list()) {
            catalog.emplace_back(Object{{"id",pen.id},{"label",pen.label},
                                        {"stock",i<presets::stock.size()},{"selected",pen.id==pen_id}});
            ++i;
        }
        out["brush_catalog"]=std::move(catalog);
        out["brush_capacity"]=presets::custom_limit;
        const auto* candidate = tools_.pens.candidate();
        out["brush_candidate"]=candidate ? Json(candidate->id) : Json(nullptr);
        out["tools"]=Object{{"radius_px",tools_.radius_px},{"foreground",Array{c.r,c.g,c.b,c.a}},
                           {"stabilization",tools_.stabilization},
                           {"pressure_width",tools_.pressure_width},{"pressure_opacity",tools_.pressure_opacity},
                           {"grain",tools_.grain},{"pen_slot",tools_.pens.active},{"pen_id",pen_id},
                           {"deposition",presets::deposition_id(tools_.deposition)},
                           {"shape",presets::shape_id(tools_.shape)},{"spacing_px",tools_.spacing_px},
                           {"wet",tools_.wet},{"lasso",tools_.lasso},
                           {"pickup",tools_.pickup},{"deposit",tools_.deposit}};
        return assistant::dump(out);
    };
    const auto execute=[&](const Json& req,std::string_view op) -> Result {
        if (locked) return {true,false,Verdict::Busy,u8"操作が終わってから再度選択してください"};
        const auto& token=req.at("expected");
        if (!fields(token,{"document","revision","layer"})) return invalid;
        const Target expected{integer(token,"document"),integer(token,"revision"),integer(token,"layer")};
        const auto check=check_proposal(session_.document().target(),expected,false);
        if (check!=Verdict::Ready) return check==Verdict::Stale ? stale : invalid;
        if (op=="dock.activate") {
            if (!fields(req,{"version","op","expected","epoch","panel","id","operation"}) ||
                !state_.open || !req.at("operation").text()) return invalid;
            const auto id=integer(req,"id");
            if (!id || id>std::numeric_limits<Id>::max()) return invalid;
            if (integer(req,"epoch")!=epoch_ || rendered_!=expected ||
                panel_kind(req.at("panel"))!=state_.active) return stale;
            for (const auto& i:items_) if (i.local==id) {
                if (i.operation!=req.at("operation").str() || !i.action.enabled) return invalid;
                return activate(i.action.id,origin);
            }
            return invalid;
        }
        auto next=state_;
        if (op=="dock.restore") {
            if (!fields(req,{"version","op","expected","state"})) return invalid;
            const auto& s=req.at("state");
            if (!fields(s,{"open","width_dip","panel"}) || !s.at("open").boolean()) return invalid;
            next={s.at("open").flag(),width(s),panel_kind(s.at("panel"))};
        } else if (op=="dock.width") {
            if (!fields(req,{"version","op","expected","width_dip"})) return invalid;
            next.width_dip=width(req);
        } else if (op=="dock.select") {
            if (!fields(req,{"version","op","expected","panel"}) || !state_.open) return invalid;
            next.active=panel_kind(req.at("panel"));
            if (next.active==Kind::None) return invalid;
        } else {
            if (!fields(req,{"version","op","expected"})) return invalid;
            if (op=="dock.open") next.open=true;
            else if (op=="dock.close") next.open=false;
            else if (op=="dock.reset") next=defaults();
            else return invalid;
        }
        return arrange(next);
    };
    try {
        const auto req=assistant::parse(line);
        if (integer(req,"version")!=1 || !req.at("op").text()) return assistant::dump(reply(invalid));
        const auto& op=req.at("op").str();
        if (op=="dock.describe" && fields(req,{"version","op"})) return std::string(guide);
        if (!locked) {
            workspace_.idle();
            refresh();
        }
        if (op=="dock.inspect" && fields(req,{"version","op"})) return inspect();
        return assistant::dump(reply(execute(req,op)));
    } catch (const assistant::Failure&) {
        return assistant::dump(reply(invalid));
    }
}
} // namespace slopigment::studio::dockui
