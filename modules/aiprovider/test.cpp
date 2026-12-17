// SPDX-License-Identifier: Apache-2.0
#include "modules/aiprovider/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <set>
#include <type_traits>
#include <utility>

namespace slopigment::studio::aiprovider {
namespace {
using integration::Session;
constexpr Approval approved{true, true, true};

struct Recorder final : Transport {
    std::vector<Packet> sent;
    std::vector<Key> stops;
    Failure result{};
    bool throw_on_submit{}, throw_on_cancel{}, stop_ok{true};

    Failure submit(Packet p) override {
        sent.push_back(std::move(p));
        if (throw_on_submit) throw 1;
        return result;
    }
    bool cancel(Key key) override {
        stops.push_back(key);
        if (throw_on_cancel) throw 2;
        return stop_ok;
    }
};

Endpoint catalog() {
    const auto max_seed = std::numeric_limits<std::uint64_t>::max();
    return {
        "studio-a", Availability::Available,
        {{Provider::CodexCLI, "pen", "線", Usage::Quota, true, true,
          {"light", "deep"}, "light", {}},
         {Provider::GPTImage, "paint", "色", Usage::Quota, true, true, {}, {},
          {{"quality", "fine", true, {}, {}, {"draft", "fine"}, {}},
           {"size", "auto", false, {}, {}, {}, {}}}},
         {Provider::ComfyUI, "tone.ckpt", "明暗", Usage::Unknown, true, true, {}, {}, {}}},
        {{"Palette", {{"checkpoint", "STRING"}}, {"AUX", "STYLE"}, false},
         {"Render", {{"style", "STYLE"}, {"positive", "STRING"}, {"seed", "INT"},
                     {"denoise", "FLOAT"}, {"steps", "INT"}, {"detail", "BOOLEAN"},
                     {"guide", "IMAGE", false}}, {"IMAGE"}, false},
         {"Preview", {{"image", "IMAGE"}}, {}, true}},
        {{"tones", 3, true,
          {{3, "Preview", {}}, {1, "Palette", {}},
           {2, "Render", {{"seed", std::uint64_t{7}, true, std::uint64_t{0}, max_seed, {}, {}},
                          {"denoise", 0.5, true, 0.0, 1.0, {}, "ratio"},
                          {"steps", std::int64_t{9}, false, {}, {}, {}, {}},
                          {"detail", true, true, {}, {}, {}, {}}}}},
          {{1, 1, {2, "style"}}, {2, 0, {3, "image"}}},
          {1, "checkpoint"}, {2, "positive"}, {}, {}}}
    };
}

Draft request(const Session& s, Provider p, Mode mode = Mode::Edit) {
    Draft d;
    d.target = s.document().target();
    d.instruction = "霞を淡く";
    d.provider = p;
    d.mode = mode;
    d.model = p == Provider::CodexCLI ? "pen" : p == Provider::GPTImage ? "paint" : "tone.ckpt";
    if (p == Provider::ComfyUI) d.workflow = "tones";
    return d;
}

Key prepare(Adapter& a, const Draft& d) {
    CHECK(a.prepare(d) == Error::None);
    CHECK(a.review() && a.review()->key.id && a.status().phase == Phase::Prepared);
    CHECK(a.review()->key == a.status().key && a.review()->key.target == d.target);
    return a.review()->key;
}

void dot(Session& s, int x, int y) {
    CHECK(s.mapped_ink({Event::Begin, 6, {x, y, 32768, true}}, {}).verdict == Verdict::Ready);
    CHECK(s.mapped_ink({Event::End, 6, {}}, {}).committed);
}

void selection() {
    Session s(11, 4, 3);
    Recorder t;
    for (auto state : {Availability::Unknown, Availability::Unavailable, Availability::Available}) {
        auto ep = catalog();
        ep.image_tool = state;
        Adapter a(s, ep, t);
        for (auto p : {Provider::CodexCLI, Provider::GPTImage}) {
            auto count = t.sent.size();
            auto draft = request(s, p);
            if (p == Provider::GPTImage && state != Availability::Available) {
                CHECK(a.prepare(draft) == (state == Availability::Unknown ?
                      Error::ImageUnverified : Error::ImageUnavailable));
                CHECK(t.sent.size() == count && !a.review());
                continue;
            }
            auto key = prepare(a, draft);
            const bool direct = p == Provider::CodexCLI;
            CHECK(key.output == (direct ? Output::Tools : Output::Image));
            CHECK(a.dispatch(key.id, {true, false, true}) ==
                  (direct ? Error::None : Error::Consent));
            if (!direct) CHECK(a.dispatch(key.id, approved) == Error::None);
            const auto& packet = t.sent.back();
            CHECK(t.sent.size() == count + 1 && packet.key == key && packet.key.provider == p);
            CHECK(packet.alpha.size() == 12 && packet.mask.empty() && packet.destination == "studio-a");
            CHECK(packet.json == (direct ?
                R"({"instruction":"霞を淡く","model":"pen","operation":"direct","reasoning_effort":"light","tools":["brush","erase","new_layer"]})" :
                R"({"action":"edit","model":"paint","prompt":"霞を淡く","quality":"fine","size":"auto","tool":"image_generation"})"));
            CHECK(a.cancel(key.id));
        }
    }
    CHECK(t.sent.size() == 4 && t.stops.size() == 4);

    auto ep = catalog();
    ep.destination = "studio-b";
    ep.image_tool = Availability::Unavailable;
    ep.models = {{Provider::CodexCLI, "talk", "対話", Usage::Unmetered, false, false,
                  {"short"}, "short", {}}};
    Adapter b(s, ep, t);
    CHECK(b.endpoint().models.size() == 1 && !b.endpoint().models.front().accepts_image);
    auto d = request(s, Provider::CodexCLI, Mode::Advice);
    CHECK(b.prepare(d) == Error::MissingModel);
    d.model = "talk";
    d.effort = "deep";
    CHECK(b.prepare(d) == Error::UnsupportedEffort);
    d.effort = "short";
    d.region = Bounds{0, 0, 1, 1};
    CHECK(b.prepare(d) == Error::InvalidInput);
    d.region.reset();
    auto key = prepare(b, d);
    CHECK(key.output == Output::Text && b.review()->usage == Usage::Unmetered);
    CHECK(b.dispatch(key.id, {true}) == Error::None);
    CHECK(t.sent.size() == 5 && t.sent.back().destination == "studio-b");
    CHECK(t.sent.back().alpha.empty() && !t.sent.back().region);
    CHECK(t.sent.back().json == R"({"instruction":"霞を淡く","model":"talk","operation":"advice","reasoning_effort":"short","tools":[]})");
    CHECK(b.finish(key, Failure::None));
    CHECK(b.status().validated_format == Format::Unverified);
    CHECK(s.receive(key.id, key.target, integration::Advice{"試験"}));
    CHECK(s.document().undo_depth() == 0 && s.document().target() == key.target);
    CHECK(s.reject(key.id));
}

void review_and_pixels() {
    Session s(15, 6, 5);
    Recorder t;
    auto ep = catalog();
    Adapter a(s, ep, t);
    dot(s, 1, 2);
    const auto lower = s.document().target().layer;
    CHECK(s.create_layer(s.document().target()) == Verdict::Ready);
    dot(s, 3, 2);
    dot(s, 5, 2);
    const auto& doc = s.document();
    const auto before = doc.target();
    const auto depth = doc.undo_depth();
    const auto& selected = doc.layers().canvas(before.layer);
    CHECK(doc.layers().canvas(lower).alpha(1, 2) && !selected.alpha(1, 2));
    CHECK(selected.alpha(3, 2) && selected.alpha(5, 2));
    auto d = request(s, Provider::CodexCLI);
    d.instruction = "影\"\\\n\t$() | & ; 🌿";
    d.effort = "deep";
    d.region = Bounds{1, 2, 6, 3};
    d.mask = {255, 255, 128, 0, 0};
    const auto original = d;
    auto key = prepare(a, d);
    CHECK(a.prepare(d) == Error::Busy);
    d.instruction.clear();
    d.mask.clear();
    ep.models.clear();
    ep.destination.clear();
    CHECK(a.endpoint().models.front().label == "線" && a.endpoint().destination == "studio-a");
    const auto& r = *a.review();
    CHECK(r.destination == "studio-a");
    CHECK(r.request.target == before && r.key.provider == Provider::CodexCLI);
    CHECK(r.request.instruction == original.instruction && r.request.region->left == 1);
    CHECK(r.request.mask == original.mask && r.request.model == "pen" && r.request.effort == "deep");
    const std::string_view expected_json =
        R"({"instruction":"影\"\\\u000a\u0009$() | & ; 🌿","model":"pen","operation":"direct","reasoning_effort":"deep","tools":["brush","erase","new_layer"]})";
    CHECK(r.usage == Usage::Quota && r.json == expected_json);
    CHECK(a.dispatch(key.id + 1, approved) == Error::WrongRequest);
    CHECK(a.dispatch(key.id, {}) == Error::Consent);
    CHECK(a.dispatch(key.id, {true, false, false}) == Error::Consent);
    CHECK(s.mapped_ink({Event::Begin, 6, {1, 1, 1, true}}, {}).verdict == Verdict::Ready);
    CHECK(a.dispatch(key.id, approved) == Error::Busy);
    CHECK(s.mapped_ink({Event::Cancel, 6, {}}, {}).verdict == Verdict::Ready);
    CHECK(t.sent.empty() && a.dispatch(key.id, approved) == Error::None);
    CHECK(a.dispatch(key.id, approved) == Error::WrongRequest && t.sent.size() == 1);
    const auto& packet = t.sent.front();
    CHECK(packet.json == r.json && packet.key == key && packet.mask == original.mask);
    CHECK(packet.region->left == 1 && packet.region->top == 2 &&
          packet.region->right == 6 && packet.region->bottom == 3);
    CHECK(packet.alpha == std::vector<std::uint16_t>({0, selected.alpha(2, 2), selected.alpha(3, 2), 0, 0}));
    CHECK(a.cancel(key.id) && !s.receive(key.id, before, integration::Edit{}));
    CHECK(doc.target() == before && doc.undo_depth() == depth && selected.alpha(5, 2));
    CHECK(prepare(a, original).id != key.id && a.review()->json == t.sent[0].json);
    dot(s, 0, 0);
    CHECK(a.dispatch(a.status().key.id, approved) == Error::Stale);
    CHECK(a.cancel(a.status().key.id) && a.prepare(original) == Error::Stale);
    CHECK(s.set_visible(doc.target(), false) == Verdict::Ready);
    d = request(s, Provider::CodexCLI, Mode::Advice);
    d.region = Bounds{0, 0, 1, 1};
    CHECK(a.prepare(d) == Error::InvalidTarget && t.sent.size() == 1);
}

void image_and_input_checks() {
    Session s(17, 4, 3);
    Recorder t;
    Adapter a(s, catalog(), t);
    auto d = request(s, Provider::GPTImage, Mode::Generate);
    d.settings[{0, "quality"}] = "draft";
    auto key = prepare(a, d);
    CHECK(a.review()->request.settings.at({0, "size"}) == Value("auto"));
    CHECK(a.dispatch(key.id, {true, true, false}) == Error::Consent);
    CHECK(a.dispatch(key.id, approved) == Error::None);
    CHECK(t.sent.front().alpha.empty() && t.sent.front().mask.empty());
    CHECK(t.sent.front().json ==
          R"({"action":"generate","model":"paint","prompt":"霞を淡く","quality":"draft","size":"auto","tool":"image_generation"})");
    CHECK(a.finish(key, Failure::Rejected));
    CHECK(a.status().phase == Phase::Failed && a.status().failure == Failure::Rejected);
    CHECK(a.status().recovery() == Recovery::CheckRequest);
    auto invalid = [&](Draft v, Error why) {
        CHECK(a.prepare(std::move(v)) == why && !a.review() && t.sent.size() == 1);
    };
    auto v = d;
    v.effort = "light";
    invalid(v, Error::UnsupportedEffort);
    v = d;
    v.settings[{0, "quality"}] = "other";
    invalid(v, Error::InvalidParameter);
    v.settings[{0, "quality"}] = true;
    invalid(v, Error::InvalidParameter);
    v = d;
    v.settings[{0, "size"}] = "auto";
    invalid(v, Error::InvalidParameter);
    v = d;
    v.settings[{0, "extra"}] = true;
    invalid(v, Error::InvalidParameter);
    v = d;
    v.mode = Mode::Advice;
    invalid(v, Error::UnsupportedMode);
    invalid(request(s, Provider::CodexCLI, Mode::Generate), Error::UnsupportedMode);
    invalid(request(s, Provider::None), Error::UnsupportedMode);
    v = request(s, Provider::CodexCLI);
    for (const std::string& bad : std::vector<std::string>{" ", "\xc1\x81", "\xe0\xa0",
             "\xed\xa0\x80", "\xf4\x90\x80\x80", std::string(16385, 'x')}) {
        v.instruction = bad;
        invalid(v, Error::InvalidInput);
    }
    v = request(s, Provider::GPTImage);
    v.region = Bounds{-1, 0, 1, 1};
    invalid(v, Error::InvalidInput);
    v.region = Bounds{0, 0, 5, 1};
    invalid(v, Error::InvalidInput);
    v.region = Bounds{0, 0, 1, 1};
    v.mask = {0};
    invalid(v, Error::InvalidInput);
    v.mask = {255, 255};
    invalid(v, Error::InvalidInput);
    Session big(18, 1921, 1080);
    Adapter other(big, catalog(), t);
    CHECK(other.prepare(request(big, Provider::CodexCLI)) == Error::InvalidInput);
    CHECK(t.sent.size() == 1);
    auto at_limit = request(big, Provider::CodexCLI);
    at_limit.instruction.assign(16384, 'x');
    at_limit.region = Bounds{1, 0, 1921, 1080};
    key = prepare(other, at_limit);
    CHECK(other.dispatch(key.id, approved) == Error::None);
    CHECK(t.sent.back().alpha.size() == 1920 * 1080 && other.cancel(key.id));
}

void workflow() {
    Session s(19, 4, 3);
    Recorder t;
    Adapter a(s, catalog(), t);
    auto d = request(s, Provider::ComfyUI, Mode::Generate);
    d.settings[{2, "seed"}] = std::uint64_t{0};
    d.settings[{2, "denoise"}] = 0.25;
    auto key = prepare(a, d);
    const auto& w = a.endpoint().workflows.front();
    CHECK(w.nodes.size() == 3 && w.edges.size() == 2 && w.edges[0].slot == 1);
    CHECK(w.edges[0].from == 1 && w.edges[0].to == Port{2, "style"});
    const auto& p = w.nodes[2].parameters[1];
    CHECK(p.editable && p.name == "denoise" && p.initial == Value(0.5) && p.unit == "ratio");
    CHECK(p.minimum == Value(0.0) && p.maximum == Value(1.0));
    CHECK(a.review()->workflow_version == 3 && a.review()->request.settings.size() == 4);
    CHECK(a.review()->request.settings.at({2, "denoise"}) == Value(0.25));
    CHECK(a.dispatch(key.id, {true, true, false}) == Error::Consent);
    CHECK(a.dispatch(key.id, approved) == Error::None);
    CHECK(t.sent.size() == 1 && t.sent.front().alpha.empty() && t.sent.front().key == key);
    CHECK(t.sent.front().workflow == "tones" && t.sent.front().workflow_version == 3);
    CHECK(t.sent.front().json ==
        R"({"prompt":{"1":{"class_type":"Palette","inputs":{"checkpoint":"tone.ckpt"}},)"
        R"("2":{"class_type":"Render","inputs":{"denoise":0.25,"detail":true,"positive":"霞を淡く","seed":0,"steps":9,"style":["1",1]}},)"
        R"("3":{"class_type":"Preview","inputs":{"image":["2",0]}}}})");
    CHECK(a.status().phase == Phase::Queued && !a.progress(key, 20, 99));
    CHECK(a.progress(key, 15, 1) && a.progress(key, 90, 2));
    CHECK(a.status().node == 2 && a.status().phase == Phase::Running);
    CHECK(!a.progress(key, 89, 2) && !a.progress(key, 101, 3) && a.status().percent == 90);
    CHECK(a.finish(key, Failure::Resource) && !a.finish(key, Failure::None));
    CHECK(a.status().failure == Failure::Resource && !a.review());
    CHECK(a.status().recovery() == Recovery::ReduceWork);

    auto ep = catalog();
    ep.types.push_back({"Guide", {{"source", "STRING"}, {"mask", "STRING"}}, {"IMAGE"}, false});
    auto& edit = ep.workflows.front();
    edit.nodes.push_back({4, "Guide", {}});
    edit.edges.push_back({4, 0, {2, "guide"}});
    edit.image = Port{4, "source"};
    edit.mask = Port{4, "mask"};
    Adapter b(s, ep, t);
    d.mode = Mode::Edit;
    d.settings[{2, "seed"}] = std::numeric_limits<std::uint64_t>::max();
    d.region = Bounds{0, 0, 1, 2};
    d.mask = {0, 255};
    key = prepare(b, d);
    CHECK(b.dispatch(key.id, approved) == Error::None);
    const auto& packet = t.sent.back();
    CHECK(packet.alpha.size() == 2 && packet.mask == d.mask);
    CHECK(packet.json.find(R"("seed":18446744073709551615)") != std::string::npos);
    CHECK(packet.json.find(R"("guide":["4",0])") != std::string::npos);
    const auto suffix = "-" + std::to_string(key.id) + ".png\"";
    CHECK(packet.json.find("\"mask\":\"mask" + suffix) != std::string::npos);
    CHECK(packet.json.find("\"source\":\"source" + suffix) != std::string::npos);
    CHECK(b.cancel(key.id));
}

void bad_graphs() {
    Session s(23, 2, 2);
    Recorder t;
    auto check = [&](Error error, NodeId node, auto modify) {
        auto ep = catalog();
        auto d = request(s, Provider::ComfyUI, Mode::Generate);
        modify(ep.workflows.front(), d);
        Adapter a(s, ep, t);
        CHECK(a.prepare(d) == error && !a.review() && t.sent.empty());
        CHECK(a.problem_node() == node);
    };
    check(Error::UnapprovedWorkflow, 0, [](Workflow& w, Draft&) { w.approved = false; });
    check(Error::MissingModel, 0, [](Workflow&, Draft& d) { d.model = "absent"; });
    check(Error::UnknownNode, 3, [](Workflow& w, Draft&) { w.nodes[0].type = "Unlisted"; });
    check(Error::UnknownNode, 2, [](Workflow& w, Draft&) { w.nodes[0].id = 2; });
    check(Error::MissingInput, 3, [](Workflow& w, Draft&) { w.edges.pop_back(); });
    check(Error::MissingInput, 2, [](Workflow& w, Draft&) { w.nodes[2].parameters.pop_back(); });
    check(Error::TypeMismatch, 2, [](Workflow& w, Draft&) { w.edges[0].slot = 0; });
    check(Error::InvalidEdge, 1, [](Workflow& w, Draft&) { w.edges[0].slot = 2; });
    check(Error::InvalidEdge, 7, [](Workflow& w, Draft&) { w.edges[0].from = 7; });
    check(Error::InvalidEdge, 3, [](Workflow& w, Draft&) { w.edges[1].to.name = "missing"; });
    check(Error::InvalidEdge, 2, [](Workflow& w, Draft&) { w.edges.push_back(w.edges[0]); });
    check(Error::InvalidEdge, 2, [](Workflow& w, Draft&) { w.model = w.prompt; });
    check(Error::Cycle, 2, [](Workflow& w, Draft&) { w.edges.push_back({2, 0, {2, "guide"}}); });
    check(Error::InvalidInput, 0, [](Workflow&, Draft& d) { d.mode = Mode::Edit; });
    check(Error::InvalidParameter, 2, [](Workflow&, Draft& d) { d.settings[{2, "steps"}] = 5; });
    check(Error::InvalidParameter, 2, [](Workflow&, Draft& d) { d.settings[{2, "other"}] = true; });
    check(Error::InvalidParameter, 2, [](Workflow&, Draft& d) { d.settings[{2, "style"}] = "1"; });
    check(Error::InvalidParameter, 2, [](Workflow&, Draft& d) { d.settings[{2, "denoise"}] = 1; });
    check(Error::InvalidParameter, 2, [](Workflow&, Draft& d) { d.settings[{2, "denoise"}] = 1.1; });
    check(Error::InvalidParameter, 2, [](Workflow&, Draft& d) {
        d.settings[{2, "denoise"}] = std::numeric_limits<double>::quiet_NaN();
    });
    auto ep = catalog();
    auto alternate = ep.workflows.front();
    alternate.id = "swapped";
    alternate.approved = false;
    std::swap(alternate.model, alternate.prompt); // same socket type
    ep.workflows.push_back(alternate);
    Adapter a(s, ep, t);
    auto d = request(s, Provider::ComfyUI, Mode::Generate);
    d.workflow = alternate.id;
    CHECK(a.prepare(d) == Error::UnapprovedWorkflow && t.sent.empty());
}

void host_cancellation() {
    Session s(39, 3, 3);
    Recorder t;
    Adapter a(s, catalog(), t), b(s, catalog(), t);
    auto d = request(s, Provider::CodexCLI);
    auto x = prepare(a, d);
    CHECK(a.dispatch(x.id, approved) == Error::None);
    CHECK(s.cancel(x.id));
    auto y = prepare(b, d);
    CHECK(!a.finish(x, Failure::None) && !a.progress(x, 90));
    CHECK(a.status().phase == Phase::Cancelled && t.stops == std::vector<Key>{x});
    CHECK(b.dispatch(y.id, approved) == Error::None && b.cancel(y.id));
    CHECK(t.sent.size() == 2 && t.stops.size() == 2 && t.stops.back() == y);
    x = prepare(a, d);
    CHECK(s.cancel(x.id) && a.dispatch(x.id, approved) == Error::WrongRequest);
    CHECK(!a.review() && a.status().phase == Phase::Cancelled && t.stops.size() == 2);
}

void lifecycle() {
    Session s(41, 3, 3), other(42, 3, 3);
    Recorder t;
    Adapter a(s, catalog(), t), b(other, catalog(), t);
    auto d = request(s, Provider::ComfyUI, Mode::Generate);
    auto old = prepare(a, d);
    CHECK(a.cancel(old.id) && !a.cancel(old.id));
    CHECK(a.dispatch(old.id, approved) == Error::WrongRequest);
    CHECK(t.stops.empty() && t.sent.empty());

    auto x = prepare(a, d);
    auto y = prepare(b, request(other, Provider::ComfyUI, Mode::Generate));
    CHECK(x.id != y.id && !b.cancel(x.id));
    CHECK(a.dispatch(x.id, approved) == Error::None && b.dispatch(y.id, approved) == Error::None);
    CHECK(!a.progress(y, 1) && !a.finish(y, Failure::None));
    auto wrong = x;
    ++wrong.target.revision;
    CHECK(!a.finish(wrong, Failure::None));
    wrong = x;
    wrong.provider = Provider::GPTImage;
    CHECK(!a.progress(wrong, 1) && !a.finish(wrong, Failure::Rejected));
    CHECK(a.progress(x, 40) && b.progress(y, 55));
    CHECK(a.cancel(x.id) && !a.cancel(x.id) && t.stops == std::vector<Key>{x});
    CHECK(!a.progress(x, 66) && !a.finish(x, Failure::None));
    CHECK(a.status().phase == Phase::Cancelled && a.status().percent == 40);
    CHECK(b.finish(y, Failure::None) && b.status().phase == Phase::Completed);
    CHECK(!b.finish(y, Failure::None) && !b.cancel(y.id));
    CHECK(other.cancel(y.id));
    CHECK(t.sent.size() == 2 && t.stops.size() == 1);
    CHECK(s.document().target() == x.target && other.document().target() == y.target);

    d = request(s, Provider::CodexCLI, Mode::Annotation);
    t.result = Failure::Offline;
    auto k = prepare(a, d);
    CHECK(k.output == Output::Annotations && a.dispatch(k.id, approved) == Error::Transport);
    CHECK(a.status().failure == Failure::Offline && a.status().phase == Phase::Failed);
    CHECK(a.status().recovery() == Recovery::CheckEndpoint);
    CHECK(!a.finish(k, Failure::None) && a.dispatch(k.id, approved) == Error::WrongRequest);
    t.throw_on_submit = true;
    k = prepare(a, d);
    CHECK(a.dispatch(k.id, approved) == Error::Transport && a.status().failure == Failure::Unknown);
    CHECK(!a.finish(k, Failure::None) && t.sent.size() == 4);
    CHECK(a.prepare(d) == Error::NeedsReconciliation && !a.reconcile(k, Receipt::Unknown));
    CHECK(a.reconcile(k, Receipt::NotAccepted) && !a.status().needs_reconciliation());
    t.throw_on_submit = false;
    t.result = Failure::None;
    t.stop_ok = false;
    for (bool throwing : {false, true}) {
        t.throw_on_cancel = throwing;
        k = prepare(a, d);
        CHECK(a.dispatch(k.id, approved) == Error::None && !a.progress(k, 10, 1));
        CHECK(a.cancel(k.id) && a.status().failure == Failure::StopUnconfirmed);
        CHECK(!a.finish(k, Failure::None) && !a.cancel(k.id));
        CHECK(a.prepare(d) == Error::NeedsReconciliation && !a.reconcile(x, Receipt::Stopped));
        CHECK(a.reconcile(k, throwing ? Receipt::Finished : Receipt::Stopped));
        CHECK(!a.finish(k, Failure::None) && a.status().phase == Phase::Cancelled);
    }
    CHECK(t.sent.size() == 6 && t.stops.size() == 3);
    CHECK(s.document().target() == x.target && s.document().undo_depth() == 0);
}

void lost_reply() {
    Session s(47, 3, 2);
    Recorder t;
    Adapter a(s, catalog(), t);
    const auto d = request(s, Provider::GPTImage, Mode::Generate);
    const auto first = prepare(a, d);
    CHECK(a.dispatch(first.id, approved) == Error::None);
    CHECK(a.finish(first, Failure::Unknown) && a.status().failure == Failure::Unknown);
    CHECK(a.status().recovery() == Recovery::Reconcile);
    for (int i = 0; i < 10; ++i) {
        CHECK(!a.reconcile(first, Receipt::Unknown));
        CHECK(a.dispatch(first.id, approved) == Error::WrongRequest && !a.cancel(first.id));
        CHECK(a.prepare(d) == Error::NeedsReconciliation && !a.review());
    }
    CHECK(a.reconcile(first, Receipt::Finished) && !a.reconcile(first, Receipt::NotAccepted));
    CHECK(a.status().phase == Phase::Failed && a.status().receipt == Receipt::Finished);
    CHECK(a.status().recovery() == Recovery::None);
    const auto fresh = prepare(a, d);
    CHECK(fresh.id != first.id && fresh.target == first.target);
    CHECK(!a.finish(first, Failure::None) && a.dispatch(first.id, approved) == Error::WrongRequest);
    CHECK(a.dispatch(fresh.id, {}) == Error::Consent && a.cancel(fresh.id));
    CHECK(t.sent.size() == 1 && t.stops.empty());
}

Decoded decode(const Decoder& decoder, std::string_view json,
               std::span<const std::uint8_t> rgba = {}) {
    const auto t = decoder.tag();
    const auto* entry = operation(t.key.provider, t.mode);
    CHECK(entry);
    return decoder.decode({t, entry->format, json, rgba});
}

Reply take_reply(Adapter& adapter, Decoded&& result) {
    CHECK(result.error() == DecodeError::None);
    auto value = adapter.receive(std::move(result));
    CHECK(std::holds_alternative<Reply>(value));
    CHECK(adapter.status().phase == Phase::Completed && adapter.status().percent == 100);
    CHECK(adapter.status().validated_format == std::get<Reply>(value).format);
    return std::get<Reply>(std::move(value));
}

Endpoint with_reference() {
    auto ep = catalog();
    ep.types.push_back({"Guide", {{"source", "STRING"}}, {"IMAGE"}, false});
    auto& w = ep.workflows.front();
    w.nodes.push_back({4, "Guide", {}});
    w.edges.push_back({4, 0, {2, "guide"}});
    w.image = Port{4, "source"};
    return ep;
}

template<class C, class R, class... A>
constexpr auto arity(R(C::*)(A...)) { return sizeof...(A); }
template<class C, class R, class... A>
constexpr auto arity(R(C::*)(A...) const) { return sizeof...(A); }

void control_parity() {
    Session s(50, 4, 3);
    Recorder sink;
    Adapter a(s, catalog(), sink);
    std::set<std::string_view> ids;
    std::size_t private_controls = 0;
    decltype(&Adapter::prepare) make{};
    decltype(&Adapter::dispatch) send{};
    decltype(&Adapter::cancel) stop{};
    visit_controls([&](Control c, auto method) {
        CHECK(c.version == 1 && ids.insert(c.id).second && !c.purpose_ja.empty());
        CHECK(!operation(c.id, c.version));
        for (std::size_t i = 0; i < c.arguments.size(); ++i)
            CHECK(c.arguments[i].empty() == (i >= arity(method)));
        if (c.access == Access::HostOnly) ++private_controls;
        if constexpr (std::is_same_v<decltype(method), decltype(make)>) {
            CHECK(c.access == Access::Propose && c.id == "aiprovider.prepare");
            make = method;
        }
        if constexpr (std::is_same_v<decltype(method), decltype(send)>) {
            CHECK(c.access == Access::Send && c.id == "aiprovider.dispatch");
            send = method;
        }
        if constexpr (std::is_same_v<decltype(method), decltype(stop)>) {
            CHECK(c.access == Access::Cancel && c.id == "aiprovider.cancel");
            stop = method;
        }
    });
    CHECK(ids.size() == 17 && private_controls == 8 && make && send && stop);
    const auto* entry = operation("aiprovider.draw.create", 1);
    CHECK(entry && (a.*make)(request(s, entry->provider, entry->mode)) == Error::None);
    const auto id = a.status().key.id;
    CHECK((a.*send)(id, {}) == Error::Consent && sink.sent.empty());
    CHECK((a.*send)(id, {true, false, true}) == Error::None);
    CHECK((a.*stop)(id) && sink.sent.size() == 1 && sink.stops.size() == 1);
}

void operation_examples() {
    Session s(51, 4, 3);
    dot(s, 2, 1);
    const auto before = s.document().target();
    Recorder t;
    std::set<std::string_view> names;
    CHECK(operations().size() == 8 && !operation(Provider::None, Mode::Create));
    for (const auto& op : operations()) {
        CHECK(operation(op.provider, op.mode) == &op && names.insert(op.id).second);
        CHECK(op.version == 1 && !op.purpose_ja.empty() && !op.returns().empty() && !op.result.empty());
        CHECK(operation(op.id, op.version) == &op && !operation(op.id, op.version + 1));
        const auto fields = op.arguments();
        auto input = [&](std::string_view name) {
            auto it = std::ranges::find(fields, name, &Field::name);
            CHECK(it != fields.end());
            return *it;
        };
        for (auto list : {std::span<const Field>(fields), op.returns()}) {
            std::set<std::string_view> unique;
            for (const auto& field : list) {
                CHECK(unique.insert(field.name).second && !field.type.empty() && !field.unit.empty());
                CHECK(field.minimum <= field.maximum);
            }
        }
        CHECK(input("target.revision").minimum == 0 && input("target.document").minimum == 1);
        CHECK(input("region").missing == (op.mode == Mode::Advice ? Missing::Empty : Missing::WholeLayer));
        CHECK(input("mask").missing == (op.mode == Mode::Edit ? Missing::Empty : Missing::Forbidden));
        CHECK(input("workflow").missing == (op.provider == Provider::ComfyUI ? Missing::Reject : Missing::Forbidden));
        CHECK(input("approval.generate").minimum == (op.output == Output::Image ? 1u : 0u));
        auto ep = op.provider == Provider::ComfyUI && op.mode == Mode::Edit ? with_reference() : catalog();
        Adapter a(s, ep, t);
        auto d = request(s, op.provider, op.mode);
        auto k = prepare(a, d);
        CHECK(k.output == op.output && a.dispatch(k.id, approved) == Error::None);
        const auto& packet = t.sent.back();
        CHECK(packet.key == k && packet.mask.empty());
        if (op.mode == Mode::Edit || op.mode == Mode::Annotation) {
            CHECK(op.source == Source::SelectedLayer && packet.alpha.size() == 12);
            CHECK(packet.alpha[6] == s.document().layers().canvas(k.target.layer).alpha(2, 1));
            CHECK(packet.alpha[6] != 0);
        } else CHECK(packet.alpha.empty());
        if (op.provider == Provider::ComfyUI)
            CHECK((packet.json.find("source-") != std::string::npos) == (op.mode == Mode::Edit));
        const auto decoder = packet.decoder;
        std::vector<std::uint8_t> plane(op.output == Output::Image ? 48 : 0, 29);
        ResponseView frame{decoder.tag(), op.format, op.example_json, plane};
        CHECK(frame.tag.key == k && frame.tag.mode == op.mode && frame.tag.model == d.model);
        CHECK(frame.tag.workflow == d.workflow && frame.tag.destination == ep.destination);
        for (std::size_t i = 0; i < op.example_json.size(); ++i)
            CHECK(decode(decoder, op.example_json.substr(0, i), plane).error() != DecodeError::None);
        for (const auto& other : operations()) {
            if (other.provider == op.provider && other.mode == op.mode) continue;
            auto mixed = frame;
            mixed.tag.key.provider = other.provider;
            mixed.tag.key.output = other.output;
            mixed.tag.mode = other.mode;
            mixed.format = other.format;
            mixed.json = other.example_json;
            CHECK(decoder.decode(mixed).error() == DecodeError::WrongRequest);
            if (other.format != op.format || other.output != op.output) {
                mixed.tag = frame.tag;
                CHECK(decoder.decode(mixed).error() != DecodeError::None);
            }
        }
        auto result = decoder.decode(frame);
        std::fill(plane.begin(), plane.end(), 0);
        auto reply = take_reply(a, std::move(result));
        CHECK(reply.tag.key == k && reply.tag.mode == d.mode);
        switch (op.output) {
        case Output::Text:
            CHECK(std::get<integration::Advice>(reply.payload).text == "余白を確認"); break;
        case Output::Annotations: {
            const auto& pen = std::get<RedPen>(reply.payload);
            CHECK(pen.line == std::vector<Point>{{1, 1}, {2, 1}} && pen.comment == "輪郭");
            break;
        }
        case Output::Tools: {
            const auto& drawing = std::get<Drawing>(reply.payload);
            CHECK(drawing.commands.size() == 2 && drawing.overlay.dabs.size() == 1);
            CHECK(drawing.commands.front().tool == Tool::NewLayer &&
                  drawing.commands.back().tool == Tool::Brush && drawing.overlay.dabs[0].alpha == 32768);
            break;
        }
        case Output::Image: {
            const auto& image = std::get<Image>(reply.payload);
            CHECK(image.width == 4 && image.height == 3 && image.rgba == std::vector<std::uint8_t>(48, 29));
            CHECK(image.terminal == (op.provider == Provider::ComfyUI ? 3u : 0u));
            break;
        }
        }
        CHECK(s.proposals().phase() == integration::Phase::Pending && s.cancel(k.id));
        CHECK(s.document().undo_depth() == 1 && s.document().target() == before);
    }
    CHECK(t.sent.size() == names.size() && t.stops.empty());
}

void new_work_and_reference() {
    Session s(52, 4, 3);
    dot(s, 2, 1);
    Recorder t;
    for (auto state : {Availability::Unknown, Availability::Unavailable, Availability::Available}) {
        auto ep = catalog();
        ep.image_tool = state;
        for (auto& m : ep.models) m.accepts_image = false;
        Adapter a(s, ep, t);
        for (auto p : {Provider::CodexCLI, Provider::GPTImage}) {
            const bool direct = p == Provider::CodexCLI;
            const auto before = t.sent.size();
            auto d = request(s, p, direct ? Mode::Create : Mode::Generate);
            d.region = Bounds{1, 0, 4, 3};
            if (!direct && state != Availability::Available) {
                CHECK(a.prepare(d) == (state == Availability::Unknown ?
                      Error::ImageUnverified : Error::ImageUnavailable));
                CHECK(t.sent.size() == before);
                continue;
            }
            d.mask.assign(9, 255);
            CHECK(a.prepare(d) == Error::InvalidInput);
            d.mask.clear();
            CHECK(a.prepare(request(s, p)) == Error::InvalidInput);
            const auto k = prepare(a, d);
            CHECK(a.dispatch(k.id, {true, !direct, true}) == Error::None);
            const auto& out = t.sent.back();
            CHECK(out.alpha.empty() && out.mask.empty() && out.region->left == 1);
            CHECK(out.key.output == (direct ? Output::Tools : Output::Image));
            CHECK(out.json == (direct ?
                R"({"instruction":"霞を淡く","model":"pen","operation":"create","reasoning_effort":"light","tools":["brush","erase","new_layer"]})" :
                R"({"action":"generate","model":"paint","prompt":"霞を淡く","quality":"fine","size":"auto","tool":"image_generation"})"));
            CHECK(t.sent.size() == before + 1 && a.cancel(k.id));
        }
    }
    Adapter b(s, with_reference(), t);
    CHECK(b.prepare(request(s, Provider::ComfyUI, Mode::Generate)) == Error::InvalidInput);
    CHECK(t.sent.size() == 4 && t.stops.size() == 4 && s.document().undo_depth() == 1);
}

void strict_text_and_lines() {
    Session s(53, 257, 4);
    Recorder t;
    Adapter a(s, catalog(), t);
    auto k = prepare(a, request(s, Provider::CodexCLI, Mode::Advice));
    CHECK(a.dispatch(k.id, approved) == Error::None);
    auto decoder = t.sent.back().decoder;
    auto bad = [&](std::string_view json) { CHECK(decode(decoder, json).error() != DecodeError::None); };
    for (const auto* json : {R"({})", R"({"advice":" "})", R"({"advice":null})",
             R"({"advice":"\u0000"})", R"({"advice":"a\u202e"})", R"({"advice":"\u3000"})",
             R"({"advice":"\ud810"})", R"({"advice":"\udfff"})", R"({"advice":"\ud800\u1234"})",
             R"({"advice":"\u+001"})", R"({"advice":"\x20"})", R"({"advice":"a","advice":"b"})",
             R"({"advice":"a","file":"out"})", R"({"advice":"a"}{})", R"({"advice":"a",})",
             "{\"advice\":\"\xc0\x80\"}", "{\"advice\":\"\xed\xa0\x80\"}", "{\"advice\":\"a\nb\"}"})
        bad(json);
    bad(std::string(Limits::json_bytes, '['));
    auto full = "{\"advice\":\"" + std::string(Limits::text_bytes, 'A') + "\"}";
    CHECK(decode(decoder, full).error() == DecodeError::None);
    full.insert(11, "a");
    CHECK(decode(decoder, full).error() == DecodeError::Limit);
    std::string text = R"( { "advice" : "\u7dda\n\ud83c\udf11\\\"\/\t" } )";
    text.resize(Limits::json_bytes, ' ');
    auto decoded = decode(decoder, text);
    text.push_back('\t');
    CHECK(decode(decoder, text).error() == DecodeError::Limit);
    text.clear();
    auto reply = take_reply(a, std::move(decoded));
    CHECK(std::get<integration::Advice>(reply.payload).text == "線\n🌑\\\"/\t" && s.cancel(k.id));

    k = prepare(a, request(s, Provider::CodexCLI, Mode::Annotation));
    CHECK(a.dispatch(k.id, approved) == Error::None);
    decoder = t.sent.back().decoder;
    bad(R"({"annotation":[[[1,1]],"a"]})");
    bad(R"({"annotation":[[[0,1],[0,1]],"a"]})");
    bad(R"({"annotation":[[[0,1],[1,1]],""]})");
    bad(R"({"annotation":[[[0,1],[256,1]],"a"]})");
    bad(R"({"annotation":[[[1,1],[2147483647,2]],"a"]})");
    auto line = decode(decoder, R"({"annotation":[[[0,1],[255,1]],"a"]})");
    CHECK(std::get<RedPen>(take_reply(a, std::move(line)).payload).line.size() == 2);
    CHECK(s.cancel(k.id) && t.sent.size() == 2);
}

void bounded_drawing() {
    Session s(54, 5, 5);
    Recorder t;
    Adapter a(s, catalog(), t);
    auto d = request(s, Provider::CodexCLI);
    d.region = Bounds{1, 1, 4, 4};
    d.mask = {0, 255, 0, 255, 255, 255, 0, 255, 0};
    auto issue = [&] {
        auto key = prepare(a, d);
        CHECK(a.dispatch(key.id, approved) == Error::None);
        return t.sent.back().decoder;
    };
    auto decoder = issue();
    constexpr auto stamp = R"({"tools":[["brush",2,2,1,65535]]})";
    CHECK(decode(decoder, stamp).error() == DecodeError::None);
    for (const auto* json : {R"({"tools":[]})", R"({"tools":[["new_layer"]]})",
        R"({"tools":[["new_layer",1]]})", R"({"tools":[["brush",2,2,1,1],["new_layer"]]})",
        R"({"tools":[["save","out"]]})", R"({"tools":[["image_generation"]]})",
        R"({"tools":[["brush",2,2,0,1]]})", R"({"tools":[["brush",2,2,1,0]]})",
        R"({"tools":[["brush",2,2,1,65536]]})", R"({"tools":[["brush",2,2,1,1.0]]})",
        R"({"tools":[["brush",2,2,1,1e2]]})", R"({"tools":[["brush",02,2,1,1]]})",
        R"({"tools":[["brush",-1,2,1,1]]})", R"({"tools":[["brush",2,2,1,true]]})",
        R"({"tools":[["brush",2,2,2147483648,1]]})", R"({"tools":[["brush",2,2,1,1,1]]})",
        R"({"tools":[["erase",2,2,1,65535]]})", R"({"tools":[["brush",2,2,1,1],["erase",2,2,1,65535]]})"})
        CHECK(decode(decoder, json).error() != DecodeError::None);
    CHECK(decode(decoder, R"({"tools":[["brush",1,2,1,1]]})").error() == DecodeError::OutOfScope);
    CHECK(a.cancel(a.status().key.id));
    for (auto coverage : {0, 128}) {
        d.mask[1] = static_cast<std::uint8_t>(coverage);
        decoder = issue();
        CHECK(decode(decoder, stamp).error() == DecodeError::OutOfScope);
        CHECK(a.cancel(a.status().key.id));
    }
    d.mask.clear();
    d.region.reset();
    decoder = issue();
    CHECK(decode(decoder, R"({"tools":[["brush",2,2,1,1],["erase",1,2,1,65535]]})").error()
          == DecodeError::InvalidCommand);
    auto repeat = [&](std::string commands, unsigned n) {
        for (unsigned i = 0; i < n; ++i) commands += R"(,["brush",2,2,1,1])";
        return decode(decoder, R"({"tools":[)" + commands + "]}").error();
    };
    CHECK(repeat(R"(["brush",1,1,1,1])", 255) == DecodeError::None);
    CHECK(repeat(R"(["brush",1,1,1,1])", 256) == DecodeError::Limit);
    // 1023² + 7² + 222 * 3² = 1,048,576.
    const auto work = R"(["brush",1,1,511,1],["brush",2,2,3,1])";
    CHECK(repeat(work, 222) == DecodeError::None && repeat(work, 223) == DecodeError::Limit);
    CHECK(a.cancel(a.status().key.id));
}

void mask_footprints() {
    Session s(65, 3, 3);
    Recorder t;
    Adapter a(s, catalog(), t);
    auto d = request(s, Provider::CodexCLI);
    // Obtain the footprint from the drawing core, independently of the decoder.
    std::vector<std::pair<unsigned, std::string>> cases;
    for (int r : {1, 2}) for (int i = 0; i < 9; ++i) {
        Canvas canvas(3, 3);
        canvas.dab({i % 3, i / 3, 1, true}, r);
        unsigned footprint = 0;
        for (int j = 0; j < 9; ++j)
            if (canvas.alpha(j % 3, j / 3)) footprint |= 1u << j;
        cases.emplace_back(footprint, R"({"tools":[["brush",)" + std::to_string(i % 3) +
            "," + std::to_string(i / 3) + "," + std::to_string(r) + ",1]]}");
    }
    d.mask.resize(9);
    for (unsigned mask = 1; mask < 512; ++mask) {
        for (unsigned i = 0; i < 9; ++i) d.mask[i] = (mask & (1u << i)) ? 255 : 0;
        auto key = prepare(a, d);
        CHECK(a.dispatch(key.id, approved) == Error::None);
        for (const auto& [footprint, json] : cases) {
            auto error = decode(t.sent.back().decoder, json).error();
            CHECK(error == ((footprint & ~mask) ? DecodeError::OutOfScope : DecodeError::None));
        }
        CHECK(a.cancel(key.id));
        t.sent.clear();
    }
    CHECK(s.document().undo_depth() == 0 && t.stops.size() == 511);
}

void bounded_images() {
    Session s(55, 3, 2);
    Recorder t;
    Adapter a(s, catalog(), t);
    auto d = request(s, Provider::GPTImage);
    d.region = Bounds{1, 1, 3, 2};
    d.mask = {0, 127};
    const auto k = prepare(a, d);
    CHECK(a.dispatch(k.id, approved) == Error::None);
    const auto decoder = t.sent.back().decoder;
    constexpr auto header = R"({"gpt_image":["rgba8",2,1]})";
    std::array<std::uint8_t, 8> bytes{0, 0, 0, 0, 1, 2, 3, 4};
    for (const auto* json : {R"({"gpt_image":["rgb8",2,1]})", R"({"gpt_image":["rgba8",1,2]})",
             R"({"gpt_image":["rgba8",0,1]})", R"({"gpt_image":["rgba8",2147483647,2147483647]})",
             R"({"gpt_image":["rgba8",2,1],"tools":[]})", R"({"gpt_image":["rgba8",2,1,"extra"]})",
             R"({"gpt_image":["rgba8",2,1],"url":"https://fixture.invalid/result"})",
             R"({"gpt_image":["rgba8",2,1],"path":"../result"})", R"({"path":"result"})"})
        CHECK(decode(decoder, json, bytes).error() != DecodeError::None);
    for (std::size_t i = 0; i < bytes.size(); ++i)
        CHECK(decode(decoder, header, std::span(bytes).first(i)).error() == DecodeError::InvalidImage);
    CHECK(decode(decoder, header, std::array<std::uint8_t, 9>{}).error() == DecodeError::InvalidImage);
    for (std::size_t channel = 0; channel < 4; ++channel) {
        bytes[channel] = 1;
        CHECK(decode(decoder, header, bytes).error() == DecodeError::OutOfScope);
        bytes[channel] = 0;
    }
    auto answer = take_reply(a, decode(decoder, header, bytes));
    const auto& image = std::get<Image>(answer.payload);
    CHECK(image.mask == d.mask && image.width == 2 && image.height == 1);
    CHECK(std::ranges::equal(image.rgba, bytes) && image.seeds.empty() && !image.terminal);
    CHECK(s.cancel(k.id));

    Session full(56, 1920, 1080);
    Adapter b(full, catalog(), t);
    auto key = prepare(b, request(full, Provider::GPTImage, Mode::Generate));
    CHECK(b.dispatch(key.id, approved) == Error::None);
    constexpr auto big = R"({"gpt_image":["rgba8",1920,1080]})";
    std::vector<std::uint8_t> buffer(Limits::rgba_bytes + 1, 0);
    CHECK(decode(t.sent.back().decoder, big, buffer).error() == DecodeError::Limit);
    buffer.pop_back();
    buffer.back() = 231;
    auto received = take_reply(b, decode(t.sent.back().decoder, big, buffer));
    CHECK(std::get<Image>(received.payload).rgba == buffer);
    CHECK(full.cancel(key.id) && t.sent.size() == 2 && t.stops.empty());
}

void seed_identity() {
    Session s(57, 1, 1);
    Recorder t;
    auto ep = catalog();
    // Preserve a model-specific setting without inferring an effective seed.
    ep.types[0].inputs.push_back({"seed", "STRING"});
    ep.workflows[0].nodes[1].parameters.push_back({"seed", "auto", false, {}, {}, {}, {}});
    Adapter a(s, ep, t);
    auto d = request(s, Provider::ComfyUI, Mode::Generate);
    d.settings[{2, "seed"}] = std::uint64_t{0};
    auto run = [&](std::string_view reports, std::uint8_t blue) {
        const auto k = prepare(a, d);
        CHECK(a.dispatch(k.id, approved) == Error::None);
        const auto& decoder = t.sent.back().decoder;
        std::array<std::uint8_t, 4> rgba{0, 0, blue, 255};
        for (const auto* invalid : {R"({"comfy_image":[2,"rgba8",1,1,[]]})",
                R"({"comfy_image":[3,"rgba8",1,1,[[3,4]]]})",
                R"({"comfy_image":[3,"rgba8",1,1,[[2,0],[2,33]]]})",
                R"({"comfy_image":[3,"rgba8",1,1,[[2,18446744073709551616]]]})",
                R"({"comfy_image":[3,"rgba8",1,1,[]],"filename":"result"})",
                R"({"comfy_image":[3,"rgba8",1,1,[]],"subfolder":"..\\out"})",
                R"({"comfy_image":[3,"rgba8",1,1,[]],"prompt_id":"other"})"})
            CHECK(decode(decoder, invalid, rgba).error() != DecodeError::None);
        std::string json = R"({"comfy_image":[3,"rgba8",1,1,)" + std::string(reports) + "]}";
        auto reply = take_reply(a, decode(decoder, json, rgba));
        CHECK(reply.format == Format::ComfyFixtureV1 && reply.tag.workflow_version == 3);
        CHECK(s.cancel(k.id));
        return reply;
    };
    const auto first = run("[[2,0],[1,8]]", 9);
    const auto second = run("[[1,8],[2,0]]", 10);
    const auto third = run("[]", 9);
    const auto fourth = run("[[2,18446744073709551615]]", 9);
    const auto& x = std::get<Image>(first.payload);
    const auto& y = std::get<Image>(second.payload);
    const auto& z = std::get<Image>(third.payload);
    const auto& w = std::get<Image>(fourth.payload);
    const Value zero = std::uint64_t{0};
    CHECK(x.seeds == std::vector<Seed>{{1,"auto",8}, {2,zero,0}} && x.seeds == y.seeds);
    CHECK(z.seeds == std::vector<Seed>{{1,"auto",{}}, {2,zero,{}}});
    CHECK(w.seeds[1].requested == zero && w.seeds[1].reported == std::numeric_limits<std::uint64_t>::max());
    CHECK(!x.same_pixels(y) && x.same_pixels(z) && x.same_pixels(w));
    CHECK(first.tag.key.id != third.tag.key.id && t.sent.size() == 4 && t.stops.empty());
}

void reply_isolation() {
    Session s(58, 4, 3);
    Recorder sink;
    Adapter a(s, catalog(), sink);
    const auto d = request(s, Provider::CodexCLI);
    const auto k = prepare(a, d);
    CHECK(a.dispatch(k.id, approved) == Error::None);
    const auto decoder = sink.sent.back().decoder;
    const auto& op = *operation(k.provider, d.mode);
    ResponseView good{decoder.tag(), op.format, op.example_json};
    CHECK(Decoder{}.decode(good).error() == DecodeError::WrongRequest);
    auto mismatch = [&](auto change) {
        auto frame = good;
        change(frame.tag);
        CHECK(std::get<DecodeError>(a.receive(decoder.decode(frame))) == DecodeError::WrongRequest);
        CHECK(a.status().phase == Phase::Queued && s.proposals().scope(k.id));
    };
    mismatch([](ReplyTag& t) { ++t.key.id; });
    mismatch([](ReplyTag& t) { ++t.key.target.document; });
    mismatch([](ReplyTag& t) { ++t.key.target.revision; });
    mismatch([](ReplyTag& t) { ++t.key.target.layer; });
    mismatch([](ReplyTag& t) { t.key.provider = Provider::GPTImage; });
    mismatch([](ReplyTag& t) { t.key.output = Output::Image; });
    mismatch([](ReplyTag& t) { t.mode = Mode::Create; });
    mismatch([](ReplyTag& t) { t.destination = "studio-b"; });
    mismatch([](ReplyTag& t) { t.model = "other"; });
    mismatch([](ReplyTag& t) { t.workflow = "other"; });
    mismatch([](ReplyTag& t) { ++t.workflow_version; });
    mismatch([](ReplyTag& t) { t.region.reset(); });
    mismatch([](ReplyTag& t) { ++t.region->left; });
    CHECK(a.cancel(k.id));
    auto late = decoder.decode(good);
    for (auto error : {DecodeError::Unverified, DecodeError::WrongFormat,
                       DecodeError::Malformed, DecodeError::OutOfScope}) {
        const auto q = prepare(a, d);
        CHECK(a.dispatch(q.id, approved) == Error::None);
        CHECK(std::get<DecodeError>(a.receive(std::move(late))) == DecodeError::WrongRequest);
        const auto& current = sink.sent.back().decoder;
        ResponseView frame{current.tag(), op.format, op.example_json};
        if (error == DecodeError::Unverified) frame.format = Format::Unverified;
        if (error == DecodeError::WrongFormat) frame.format = Format::GPTImageFixtureV1;
        if (error == DecodeError::Malformed) frame.json = R"({"tools":[["brush",0,0,1,1]],"extra":1})";
        if (error == DecodeError::OutOfScope) frame.json = R"({"tools":[["brush",4,0,1,1]]})";
        CHECK(std::get<DecodeError>(a.receive(current.decode(frame))) == error);
        CHECK(a.status().decode_error == error && a.status().failure == Failure::InvalidResponse);
        CHECK(a.status().recovery() == Recovery::CheckResponse);
        CHECK(a.status().phase == Phase::Failed && !a.status().needs_reconciliation());
        CHECK(!s.proposals().scope(q.id) && a.dispatch(q.id, approved) == Error::WrongRequest);
        CHECK(std::get<DecodeError>(a.receive(decode(current, op.example_json))) == DecodeError::WrongRequest);
    }
    CHECK(sink.sent.size() == 5 && sink.stops.size() == 1 && s.document().undo_depth() == 0);
}

void single_reservation() {
    Session s(59, 3, 2);
    dot(s, 1, 1);
    Recorder t;
    auto ep = catalog();
    ep.models[1].parameters.push_back(
        {"n", std::int64_t{1}, true, std::int64_t{1}, std::int64_t{4}, {}, {}});
    Adapter a(s, ep, t), b(s, ep, t);
    auto d = request(s, Provider::GPTImage, Mode::Generate);
    d.settings[{0, "n"}] = std::int64_t{2};
    CHECK(a.prepare(d) == Error::InvalidParameter && t.sent.empty());
    d.settings.clear();
    auto id = prepare(a, d).id;
    CHECK(b.bind(id, d) == Error::Busy && !b.review() && a.cancel(id));
    id = s.prepare({d.target, integration::Kind::Edit, ep.destination, d.model, Bounds{0,0,3,2}});
    CHECK(id != 0);
    {
        Adapter temporary(s, ep, t);
        CHECK(temporary.bind(id, d) == Error::None && a.bind(id, d) == Error::Busy);
    }
    CHECK(a.bind(id, d) == Error::None && b.bind(id, d) == Error::Busy);
    const auto input = s.dispatch(id, integration::Consent::Granted);
    CHECK(input && !input->alpha.empty());
    const auto key = a.status().key;
    CHECK(a.submit(key, approved, input->alpha) == Error::InvalidInput);
    CHECK(a.submit(key, {true, false, true}, {}) == Error::Consent);
    CHECK(b.submit(key, approved, {}) == Error::WrongRequest && t.sent.empty());
    CHECK(a.submit(key, approved, {}) == Error::None && t.sent[0].alpha.empty());
    CHECK(b.bind(id, d) == Error::WrongRequest && b.submit(key, approved, {}) == Error::WrongRequest);
    CHECK(a.submit(key, approved, {}) == Error::WrongRequest);
    CHECK(t.sent.size() == 1 && a.cancel(id) && t.stops.size() == 1);
}

void reversed_replies() {
    for (bool direct : {false, true}) for (bool edit : {false, true}) {
        Session left(60, 4, 3), right(61, 4, 3);
        if (edit) { dot(left, 1, 1); dot(right, 2, 1); }
        const auto provider = direct ? Provider::CodexCLI : Provider::GPTImage;
        const auto mode = edit ? Mode::Edit : direct ? Mode::Create : Mode::Generate;
        Recorder t;
        Adapter a(left, catalog(), t), b(right, catalog(), t);
        const auto x = prepare(a, request(left, provider, mode));
        const auto y = prepare(b, request(right, provider, mode));
        CHECK(a.dispatch(x.id, approved) == Error::None && b.dispatch(y.id, approved) == Error::None);
        CHECK(t.sent[0].alpha.empty() == !edit && t.sent[1].alpha.empty() == !edit);
        if (edit) CHECK(t.sent[0].alpha != t.sent[1].alpha);
        const auto& first = t.sent[0].decoder;
        const auto& second = t.sent[1].decoder;
        std::vector<std::uint8_t> red(48), blue(48);
        red[0] = blue[2] = red[3] = blue[3] = 255;
        const auto header = operation(provider, mode)->example_json;
        auto two = direct ? decode(second, R"({"tools":[["brush",2,1,1,2]]})") : decode(second, header, blue);
        auto one = direct ? decode(first, R"({"tools":[["brush",1,1,1,1]]})") : decode(first, header, red);
        CHECK(std::get<DecodeError>(a.receive(std::move(two))) == DecodeError::WrongRequest);
        auto r = take_reply(b, std::move(two));
        CHECK(r.tag.key == y && a.status().phase == Phase::Queued);
        auto l = take_reply(a, std::move(one));
        CHECK(l.tag.key == x && x.id != y.id);
        if (direct) {
            auto& u = std::get<Drawing>(l.payload).overlay.dabs[0];
            const auto& v = std::get<Drawing>(r.payload).overlay.dabs[0];
            CHECK(u.x == 1 && u.alpha == 1);
            u.alpha = 5;
            CHECK(v.x == 2 && v.alpha == 2);
        } else {
            auto& u = std::get<Image>(l.payload);
            const auto& v = std::get<Image>(r.payload);
            CHECK(u.rgba == red);
            u.rgba[2] = 1;
            CHECK(v.rgba == blue);
        }
        CHECK(left.document().target() == x.target && right.document().target() == y.target);
        CHECK(left.document().undo_depth() == (edit ? 1u : 0u) &&
              right.document().undo_depth() == left.document().undo_depth());
        CHECK(left.cancel(x.id) && right.cancel(y.id) && t.sent.size() == 2 && t.stops.empty());
    }
}

void contact_and_revision() {
    Session s(62, 4, 3);
    Recorder t;
    Adapter a(s, catalog(), t);
    const auto d = request(s, Provider::CodexCLI);
    for (auto end : {Event::Cancel, Event::End}) {
        const auto key = prepare(a, d);
        CHECK(a.dispatch(key.id, approved) == Error::None);
        const auto& decoder = t.sent.back().decoder;
        auto reply = decode(decoder, operation(d.provider, d.mode)->example_json);
        CHECK(s.mapped_ink({Event::Begin, 4, {1, 1, 32768, true}}, {}).verdict == Verdict::Ready);
        CHECK(std::get<DecodeError>(a.receive(std::move(reply))) == DecodeError::Busy);
        CHECK(s.document().drawing() && s.document().undo_depth() == 0 && a.status().phase == Phase::Queued);
        CHECK(s.mapped_ink({end, 4, {}}, {}).verdict == Verdict::Ready);
        if (end == Event::Cancel) {
            CHECK(take_reply(a, std::move(reply)).tag.key == key && s.cancel(key.id));
            CHECK(s.document().target() == key.target && s.document().undo_depth() == 0);
        } else {
            CHECK(std::get<DecodeError>(a.receive(std::move(reply))) == DecodeError::Stale);
            CHECK(a.status().recovery() == Recovery::RefreshTarget);
            CHECK(!s.proposals().scope(key.id) && s.document().undo_depth() == 1);
            CHECK(s.document().layers().canvas(key.target.layer).alpha(1, 1) == 32768);
        }
        CHECK(std::get<DecodeError>(a.receive(std::move(reply))) == DecodeError::WrongRequest);
    }
    CHECK(t.sent.size() == 2 && t.stops.empty());
}

void host_replay() {
    // Execute the same recorded tool sequence through an independent adapter
    // and a host-owned S3 reservation. Accept only after a separate comparison.
    constexpr Approval only_tools{true, false, true};
    std::vector<std::uint16_t> expected;
    for (bool fresh : {false, true}) for (bool bound : {false, true}) {
        Session s(70u + (fresh ? 2u : 0u) + (bound ? 1u : 0u), 9, 5);
        if (!fresh) dot(s, 7, 1);
        const auto depth = s.document().undo_depth();
        auto d = request(s, Provider::CodexCLI, fresh ? Mode::Create : Mode::Edit);
        d.region = Bounds{0, 0, 9, 5};
        Recorder t;
        Adapter a(s, catalog(), t);
        if (bound) {
            const auto id = s.prepare({d.target, integration::Kind::Edit, "studio-a", d.model, d.region});
            CHECK(id && a.bind(0, d) == Error::WrongRequest && a.bind(id + 1, d) == Error::WrongRequest);
            auto changed = d;
            changed.region->top = 1;
            CHECK(a.bind(id, changed) == Error::WrongRequest && s.proposals().scope(id));
            changed = d;
            changed.effort = "other";
            CHECK(a.bind(id, changed) == Error::UnsupportedEffort && s.proposals().scope(id));
            CHECK(a.bind(id, d) == Error::None);
            const auto key = a.review()->key;
            CHECK(key.id == id && a.dispatch(id, approved) == Error::WrongRequest);
            CHECK(a.submit(key, approved, {}) == Error::WrongRequest);
            const auto out = s.dispatch(id, integration::Consent::Granted);
            CHECK(out && a.submit(key, {}, out->alpha) == Error::Consent);
            auto wrong = out->alpha;
            wrong[0] ^= 1;
            CHECK(a.submit(key, approved, wrong) == Error::InvalidInput);
            if (!fresh) CHECK(a.submit(key, only_tools, {}) == Error::InvalidInput);
            const std::span<const std::uint16_t> source = out->alpha;
            CHECK(t.sent.empty() && a.submit(key, only_tools, fresh ? source.first(0) : source) == Error::None);
            CHECK(a.submit(key, approved, out->alpha) == Error::WrongRequest);
        } else {
            const auto key = prepare(a, d);
            CHECK(a.submit(key, approved, {}) == Error::WrongRequest);
            CHECK(a.dispatch(key.id, only_tools) == Error::None);
        }
        CHECK(t.sent.front().alpha.empty() == fresh);
        const auto& decoder = t.sent.front().decoder;
        constexpr auto program = R"({"tools":[["new_layer"],["brush",7,1,1,65535],["erase",7,1,1,65535],["brush",2,2,2,5000],["brush",3,2,1,32768]]})";
        auto reply = take_reply(a, decode(decoder, program));
        const auto id = reply.tag.key.id;
        const auto& drawing = std::get<Drawing>(reply.payload);
        CHECK(drawing.commands.size() == 5 && drawing.commands[2].tool == Tool::Erase);
        CHECK(drawing.overlay.dabs.size() == 2);
        CHECK(std::get<DecodeError>(a.receive(decode(decoder, program))) == DecodeError::WrongRequest);
        CHECK(s.receive(id, d.target, drawing.overlay) && !s.receive(id, d.target, drawing.overlay));
        CHECK(!s.accept(id).committed && s.preview(id));
        CHECK(s.document().target() == d.target && s.document().undo_depth() == depth);
        CHECK(s.accept(id).committed && !s.accept(id).committed && s.document().undo_depth() == depth + 1);
        const auto& layers = s.document().layers();
        CHECK(layers.canvas(d.target.layer).alpha(7, 1) == (fresh ? 0 : 32768));
        CHECK(layers.selected_id() == d.target.layer);
        const auto snapshot = [&] {
            std::vector<std::uint16_t> result;
            const auto& overlay = layers.canvas(layers.layer_at(layers.layer_count() - 1).id);
            for (int y = 0; y < 5; ++y)
                for (int x = 0; x < 9; ++x) result.push_back(overlay.alpha(x, y));
            return result;
        };
        if (expected.empty()) {
            Canvas reference(9, 5);
            reference.dab({2, 2, 5000, true}, 2);
            reference.dab({3, 2, 32768, true}, 1);
            for (int y = 0; y < 5; ++y)
                for (int x = 0; x < 9; ++x) expected.push_back(reference.alpha(x, y));
        }
        CHECK(snapshot() == expected && s.undo().committed && s.document().undo_depth() == depth);
        CHECK(s.redo().committed && snapshot() == expected);
        CHECK(t.sent.size() == 1 && t.stops.empty());
    }
}
} // namespace
} // namespace slopigment::studio::aiprovider

int main() {
    using namespace slopigment::studio::aiprovider;
    selection();
    review_and_pixels();
    image_and_input_checks();
    workflow();
    bad_graphs();
    host_cancellation();
    lifecycle();
    lost_reply();
    control_parity();
    operation_examples();
    new_work_and_reference();
    strict_text_and_lines();
    bounded_drawing();
    mask_footprints();
    bounded_images();
    seed_identity();
    reply_isolation();
    single_reservation();
    reversed_replies();
    contact_and_revision();
    host_replay();
    return 0;
}
