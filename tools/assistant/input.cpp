// SPDX-License-Identifier: Apache-2.0
#include "assistant.hpp"
#include "product/generation/api.hpp"
#include <algorithm>
#include <cstdlib>

namespace assistant {
using slopigment::Sample;
using slopigment::studio::Event;
using slopigment::studio::InkEvent;
using input::Action;
using input::Source;

namespace {
string_view event_name(Event event) {
    switch (event) {
    case Event::Begin: return "begin";
    case Event::Move: return "move";
    case Event::End: return "end";
    case Event::Cancel: return "cancel";
    }
    throw std::logic_error("unknown event");
}

struct Plan {
    InkEvent ink;
    string_view status;
    std::uint16_t calibrated;
    std::optional<Sample> tail{};
};

[[noreturn]] void incompatible(const string& path, string_view key) {
    fail("unsupported_field","この入力元または操作ではこの項目を使えません。",path+"."+string(key));
}
input::PointerInput packet(const Json& s, const string& path) {
    input::PointerInput p;
    p.source = s.at("source").str() == "mouse" ? Source::Mouse : Source::Pen;
    p.pointer = static_cast<std::uint32_t>(s.has("pointer") ? s.at("pointer").u64() : 1);
    const auto& action = s.at("action").str();
    if (action == "down") p.action = Action::Down;
    else if (action == "update") p.action = Action::Update;
    else if (action == "up") p.action = Action::Up;
    else if (action == "cancel") p.action = Action::Cancel;
    else if (action == "disconnect") p.action = Action::Disconnect;
    else fail("unsupported_value","未対応の入力です。",path+".action");
    if (p.action == Action::Disconnect) {
        for (auto& [key,v] : s.obj())
            if (key != "source" && key != "action" && key != "stamp") incompatible(path,key);
        if (!s.has("stamp")) fail("missing_field","切断元の接続番号が必要です。",path+".stamp");
        const auto& stamp = s.at("stamp");
        if (stamp.obj().size() != 1) fail("invalid_stamp","切断時は connection だけを指定します。",path+".stamp");
        p.stamp.connection = stamp.at("connection").u64();
        return p;
    }

    if (auto stamp = s.find("stamp")) {
        if (!stamp->has("contact") || !stamp->has("sequence"))
            fail("invalid_stamp","接続、接地、連番をまとめて指定してください。",path+".stamp");
        p.stamp = {stamp->at("connection").u64(),stamp->at("contact").u64(),stamp->at("sequence").u64()};
        const auto [c,k,n] = p.stamp;
        if ((c || k || n) && !(c && k && n))
            fail("invalid_stamp","三つとも正の数か、三つとも 0 にしてください。",path+".stamp");
    }
    if (p.source == Source::Mouse) {
        for (auto key : {"pressure","pressure_expected","in_range"})
            if (s.has(key)) incompatible(path,key);
    }
    const bool tip = p.action == Action::Down || p.action == Action::Update;
    p.in_range = s.get_bool("in_range",true);
    p.contact = s.get_bool("contact",tip);
    if (!tip && p.contact) fail("invalid_packet","終了時の contact は false です。",path+".contact");
    if ((!tip || !p.in_range || !p.contact) && s.has("pressure_expected"))
        incompatible(path,"pressure_expected");
    p.pressure_expected = p.source == Source::Pen && s.get_bool("pressure_expected",true);
    if (auto raw = s.find("pressure"); raw && !raw->null())
        p.pressure = static_cast<unsigned>(raw->as_int());
    if (s.has("x") != s.has("y") || (tip && p.contact && p.in_range && !s.has("x")))
        fail("missing_field","着筆と接触中の更新には x と y が必要です。",path);
    if ((!tip || !p.in_range || !p.contact) && p.pressure.value_or(0))
        fail("invalid_packet","正の筆圧は検出範囲内で接触中に限ります。",path+".pressure");
    p.x = s.get_int("x",0);
    p.y = s.get_int("y",0);
    return p;
}

// A dry Down must still reserve the document. The first later positive
// reading is a Move for Session, even when the filter calls it a Begin.
Plan filter_packet(input::InputFilter& candidate, input::PointerInput p,
                   slopigment::PressureCurve curve, const string& path) {
    if (p.pressure) p.pressure = curve.apply(*p.pressure);
    const auto r = candidate.process_detailed(p);
    if (r.status == input::InputStatus::Ignored)
        fail("packet_rejected","所有者、順序、接触、接続または連番が不正です。",path,
             "この呼出しの入力は未反映です。document.state で所有者と経路を確認してください。");
    if (r.status == input::InputStatus::Busy) require_ready(Verdict::Busy);
    if (r.completion) {
        auto event = r.ink.value_or(InkEvent{Event::End,p.pointer,{}});
        if (p.action == Action::Cancel || p.action == Action::Disconnect ||
            (p.action == Action::Update && !p.in_range)) event.event = Event::Cancel;
        if (!candidate.complete(r.completion)) throw std::logic_error("filter completion");
        return {event,p.action == Action::Disconnect ? "disconnected" :
                      event.event == Event::Cancel ? "cancelled" : "released",0};
    }
    const auto sample = r.ink ? r.ink->sample : Sample{p.x,p.y,0,true};
    const auto status = r.status == input::InputStatus::ZeroPressure ? "zero" :
                        r.status == input::InputStatus::MissingPressure ? "missing" :
                        p.source == Source::Mouse || !p.pressure ? "fixed" : "accepted";
    return {{p.action == Action::Down ? Event::Begin : Event::Move,p.pointer,sample},
            status,sample.pressure};
}

Plan normalized(const Json& s, const string& path) {
    const auto& kind = s.at("event").str();
    const auto event = kind == "begin" ? Event::Begin : kind == "move" ? Event::Move :
                       kind == "end" ? Event::End : Event::Cancel;
    const auto pointer = static_cast<std::uint32_t>(s.at("pointer").u64());
    Sample sample{};
    if (auto v = s.find("sample")) {
        if (event == Event::Cancel) incompatible(path,"sample");
        sample = {v->at("x").as_int(),v->at("y").as_int(),
                  static_cast<std::uint16_t>(v->at("pressure").as_int()),v->at("contact").flag()};
    }
    if ((event == Event::Begin || event == Event::Move) && !sample.contact)
        fail("invalid_packet","begin と move には接触中の sample が必要です。",path+".sample");
    if (!sample.contact && sample.pressure)
        fail("invalid_packet","非接触の終了点には筆圧を加えられません。",path+".sample.pressure");
    return {{event,pointer,sample},"mapped",sample.pressure};
}
Json report(const Plan& plan) {
    const auto point = [](Sample p) {
        return Object{{"x",p.x},{"y",p.y},{"pressure",p.pressure},{"contact",p.contact}};
    };
    Json result = Object{{"event",event_name(plan.ink.event)},{"pointer",plan.ink.pointer},
                         {"status",plan.status},{"calibrated",plan.calibrated},
                         {"sample",point(plan.ink.sample)}};
    if (plan.tail) result["tail"] = point(*plan.tail);
    return result;
}
} // namespace

Json Engine::samples(const Json& args) { return batch(args,Route::Raw); }
Json Engine::ink(const Json& args) { return batch(args,Route::Ink); }

Json Engine::batch(const Json& args, Route kind) {
    const auto before = doc().target();
    if (route != Route::Idle && route != kind) require_ready(Verdict::Busy);
    if (route == Route::Idle) require_ready(doc().check(before));
    const auto tool = workspace().tool();
    if (tool != ui::Control::Brush && tool != ui::Control::Eraser)
        fail("wrong_tool","描画できる道具を選んでください。","tool",
             "workspace.control で brush または eraser を選びます。");
    auto live = brush;
    live.eraser = tool == ui::Control::Eraser;
    if (live.eraser) {
        live.shape = slopigment::TipShape::Round;
        live.grain = 0;
    }
    const slopigment::WidthDynamics width{
        pressure_width, pressure_opacity, static_cast<std::uint8_t>(live.eraser ? 100 : density)};
    const int step = width.spacing(live);
    const auto& items = args.at("samples").list();
    if (points + items.size() > max_contact)
        fail("work_limit","一筆の点数上限を超えます。","args.samples",
             "未確定の筆跡を pen.cancel で取り消し、短く分けてください。");

    // Validate the complete batch against a COPY of the capture/stream state.
    // No writes, completion acknowledgments or stamp consumption on a bad suffix.
    auto next = filter;
    auto motion = stabilizer;
    auto owner = workspace().owner();
    auto prior = last_point;
    auto cost = work;
    std::vector<Plan> plans;
    Array events;
    plans.reserve(items.size());
    events.reserve(items.size());
    const auto curve = trial.current();
    const auto inside = [&](Sample p) {
        return p.x >= 0 && p.x < layers().width() && p.y >= 0 && p.y < layers().height();
    };
    const auto charge = [&](Sample p, const string& path) {
        if (!p.contact || !p.pressure || !inside(p)) {
            prior.reset();
            return;
        }
        const auto travel = prior ? std::abs(p.x-prior->x) + std::abs(p.y-prior->y) : 0;
        const std::uint64_t side = 2*live.radius + 1;
        cost += side*side*(travel/step+2);
        if (cost > max_ink_work)
            fail("work_limit","一筆の描画量の上限を超えます。",path,
                 "半径や移動距離を小さくするか、現在の一筆を取り消してください。");
        prior = p;
    };
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto path = "args.samples[" + std::to_string(i) + "]";
        const auto& item = items[i];
        Plan plan = kind == Route::Raw ? filter_packet(next,packet(item,path),curve,path)
                                       : normalized(item,path);
        auto& [event,pointer,sample] = plan.ink;
        if (kind == Route::Raw && item.get_str("action") == "disconnect" && owner)
            pointer = *owner; // A dry contact had no previous positive tip in the filter.
        if (event == Event::Begin) {
            if (owner) require_ready(Verdict::Busy);
            if (!inside(sample))
                fail("out_of_range","着筆点は用紙内にしてください。",path);
            owner = pointer;
        } else if (!owner || pointer != *owner) {
            fail("packet_rejected","着筆またはポインターの照合に失敗しました。",path);
        }
        if (event == Event::Cancel || event == Event::End) {
            if (i+1 != items.size())
                fail("invalid_packet","終了の後は次の呼出しで新しく着筆してください。",path);
            owner.reset();
        } else if (points + i + 1 == max_contact) {
            fail("work_limit","一筆の最終枠は離筆または取消に使ってください。",path);
        }
        // As in Workbench, variable width needs the calibrated pressure.
        // Fixed-width ink keeps its opacity conversion before interpolation.
        if (!width.enabled) sample.pressure = width.opacity(sample.pressure, live.shape);
        // Raw contacts use the same document-space filter as Workbench.
        // Pre-mapped pen.ink already describes the desired path.
        if (kind == Route::Raw && stabilization) {
            if (!inside(sample)) sample.pressure = 0;
            plan.tail = motion.process(plan.ink,stabilization);
            if (plan.tail) charge(*plan.tail,path);
        }
        charge(sample,path);
        plans.push_back(plan);
        events.push_back(report(plan));
    }

    Bounds damage;
    try {
        if (route == Route::Idle) {
            // Set only the detached session's paint. Core applies the same
            // wet/pickup/flow rules as Studio and captures them on Begin.
            slopigment::studio::generation::set_paint(*session, {
                {0,0,0,65535}, brush_pickup, brush_deposit, brush_wet});
        }
        const auto draw = [&](InkEvent event) {
            const auto result = session->mapped_ink(event,live,width);
            require_ready(result);
            damage.include(result.damage);
        };
        for (const auto& plan : plans) {
            if (plan.tail) draw({Event::Move,plan.ink.pointer,*plan.tail});
            draw(plan.ink);
        }
    } catch (...) {
        (void)session->capture_lost();
        (void)filter.cancel();
        reset_contact();
        throw;
    }
    filter = next;
    if (!owner) reset_contact();
    else {
        stabilizer = motion;
        route = kind;
        points += static_cast<int>(plans.size());
        work = cost;
        last_point = prior;
    }
    auto result = changed(before,damage);
    result["events"] = std::move(events);
    return result;
}

void Engine::reset_contact() {
    stabilizer.reset();
    route = Route::Idle;
    points = 0;
    work = 0;
    last_point.reset();
}
Json Engine::cancel(const Json&) {
    if (!doc().drawing()) fail("not_drawing","取り消す一筆がありません。");
    const auto before = doc().target();
    auto result = session->capture_lost();
    (void)filter.cancel();
    reset_contact();
    if (!result) throw std::logic_error("missing capture");
    require_ready(*result);
    return changed(before,result->damage);
}
Json Engine::last(const Json&) {
    if (last_batch.null()) fail("no_record","受理したペン入力がありません。");
    return Object{{"batch",last_batch}};
}

namespace {
string_view trial_name(input::TrialStatus s) {
    using T = input::TrialStatus;
    switch (s) {
    case T::Measuring: return "measuring";
    case T::ShortLine: return "short_line";
    case T::ZeroOnly: return "zero_only";
    case T::EndpointsOnly: return "endpoints_only";
    case T::Unreported: return "unreported";
    case T::Missing: return "missing";
    case T::LowRange: return "low_range";
    case T::TooLong: return "too_long";
    case T::Ready: return "ready";
    case T::Fixed: return "fixed";
    case T::Default: return "default";
    case T::Closed: return "closed";
    }
    throw std::logic_error("unknown trial status");
}
Json mapping(slopigment::PressureCurve c) {
    return Object{{"points",Array{c.points[0],c.points[1],c.points[2]}},{"fixed",c.fixed}};
}
} // namespace
Json Engine::calibration_state() const {
    const auto candidate = trial.candidate();
    return Object{{"active",calibrating},{"status",calibrating ? trial_name(trial.status()) : "closed"},
        {"device",Object{{"token",device.token},{"method",device.method}}},
        {"current",mapping(trial.current())},{"candidate",candidate ? mapping(*candidate) : Json{}},
        {"lines",trial.lines()},{"samples",trial.diagnostics().samples}};
}

Json Engine::pressure_control(const Json& a) {
    const auto& command = a.at("command").str();
    if (command == "start") {
        if (calibrating) fail("calibrating","既に測定中です。","args.command");
        if (const auto* d = a.find("device")) {
            input::TrialDevice chosen{d->at("token").u64(),static_cast<std::uint32_t>(d->at("method").u64())};
            if (devices.size() >= 16 && !devices.contains(chosen))
                fail("work_limit","合成機器は方式を含めて 16 組までです。","args.device");
            devices.insert(chosen);
            device = chosen;
            trial.change_device(device);
        }
        trial.reset();
        calibrating = true;
    } else {
        if (a.has("device")) incompatible("args","device");
        if (!calibrating) fail("not_calibrating","先に start で試し書きを始めてください。");
        if (command == "accept") {
            if (!trial.accept()) fail("no_candidate","弱・中・強の試し書きか既定値の選択が必要です。");
            calibrating = false;
        } else if (command == "cancel") {
            trial.cancel();
            calibrating = false;
        } else if (command == "reset") trial.reset();
        else if (command == "default") {
            if (!trial.choose_default()) fail("invalid_state","既定値を選べません。");
        } else if (command == "fixed") {
            if (!trial.choose_fixed()) fail("invalid_state","固定値を選べません。");
        } else fail("unsupported_value","未対応の試し書き操作です。","args.command");
    }
    return calibration_state();
}

Json Engine::pressure_line(const Json& a) {
    if (!calibrating || trial.candidate())
        fail("invalid_state","測定中で、候補がまだないときに一筆ずつ入力してください。");
    // TrialSession accounts for travel while appending. Publish its diagnostics
    // and retained marks together, only after the complete line passes.
    auto measurement = trial;
    bool first = true;
    const auto& list = a.at("samples").list();
    for (const auto& p : list) {
        std::optional<unsigned> raw;
        if (!p.at("pressure").null()) raw = static_cast<unsigned>(p.at("pressure").as_int());
        measurement.process(device,{Source::Pen,1,first ? Action::Down : Action::Update,
            p.at("x").as_int(),p.at("y").as_int(),true,true,raw,raw.has_value()});
        first = false;
        if (!measurement.busy()) {
            if (measurement.status() == input::TrialStatus::TooLong)
                fail("work_limit","試し書きの移動距離が長すぎるため、この線を破棄しました。");
            fail("invalid_state","試し書きを続行できません。");
        }
    }
    measurement.process(device,{Source::Pen,1,Action::Up});
    trial = std::move(measurement);
    return calibration_state();
}

Json Engine::pressure_preview(const Json&) {
    if (!calibrating) fail("not_calibrating","試し書き中だけ補正前後の画素を確認できます。");
    const auto view = trial.preview();
    Array raw,adjusted;
    raw.reserve(view.width*view.height);
    adjusted.reserve(view.width*view.height);
    for (int y = 0; y < view.height; ++y)
        for (int x = 0; x < view.width; ++x) {
            raw.emplace_back(view.raw.alpha(x,y));
            adjusted.emplace_back(view.adjusted.alpha(x,y));
        }
    return Object{{"width",view.width},{"height",view.height},{"raw",std::move(raw)},
                  {"adjusted",std::move(adjusted)}};
}
} // namespace assistant
