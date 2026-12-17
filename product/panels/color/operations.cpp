// SPDX-License-Identifier: Apache-2.0
#include "product/panels/color/detail.hpp"
#include "tools/assistant/json.hpp"
#include "color_guide.hpp"
#include <algorithm>

namespace slopigment::studio::dockui::picker {

std::string_view operation_guide() noexcept { return guide; }

std::string_view detail::operation(surface::Id id) {
    for (const auto& binding : bindings)
        if (id && binding.control == id) return binding.name;
    return {};
}

namespace {
using ::assistant::Array;
using ::assistant::Json;
using ::assistant::Object;

const char* name(Verdict v) {
    switch (v) {
    case Verdict::Ready: return "ready";
    case Verdict::Invalid: return "invalid";
    case Verdict::Stale: return "stale";
    case Verdict::Busy: return "busy";
    }
    return "invalid";
}

Array linear(color::Rgba16 p) { return {p.r, p.g, p.b, p.a}; }

Object describe(const Swatch& s) {
    return {{"hsv", Array{s.hsv.h, s.hsv.s, s.hsv.v}},
            {"srgb", Array{s.srgb.r, s.srgb.g, s.srgb.b, s.srgb.a}},
            {"rgba16", linear(s.ink)}, {"source16", s.source ? Json(linear(*s.source)) : Json()}};
}

std::string encode(const Reply& reply, Target t) {
    const auto& r = reply.result;
    Object out{{"verdict", name(r.verdict)}, {"changed", r.changed}, {"message", gui::bytes(r.message)}};
    if (r.verdict == Verdict::Ready) {
        out["target"] = Object{{"document", t.document}, {"revision", t.revision}, {"layer", t.layer}};
        out["current"] = describe(reply.state.current);
        out["previous"] = describe(reply.state.previous);
        Array proof;
        for (auto [base, top] : detail::papers(reply.state))
            proof.emplace_back(linear(color::source_over(top, base)));
        out["proof"] = std::move(proof);
    }
    return ::assistant::dump(std::move(out));
}

struct Request { Target expected; Command command; };

std::optional<Request> decode(std::string_view text) {
    try {
        const auto json = ::assistant::parse(text);
        if (!json.object() || json.obj().size() != 4 || !json.at("op").text() ||
            json.at("version") != Json(1)) return {};
        const auto& t = json.at("ifTarget");
        if (!t.object() || t.obj().size() != 3 || !t.at("document").integer() ||
            !t.at("revision").integer() || !t.at("layer").integer()) return {};
        const Target target{t.at("document").u64(), t.at("revision").u64(), t.at("layer").u64()};
        const auto& args = json.at("args");
        const auto binding = std::ranges::find(bindings, json.at("op").str(), &Binding::name);
        if (binding == std::end(bindings) || !args.object() || args.obj().size() != binding->count)
            return {};
        Args values{};
        for (std::size_t i = 0; i < binding->count; ++i) {
            const auto& n = args.at(binding->fields[i]);
            if (!n.integer()) return {};
            values[i] = n.as_int();
        }
        return Request{target, binding->make(values)};
    } catch (const ::assistant::Failure&) {
        return {};
    }
}
} // namespace

std::string ColorPanel::execute_json(const Context& c, Tools& tools, Origin origin,
                                     std::string_view text) {
    if (const auto request = decode(text))
        return encode(execute(c, tools, origin, request->expected, request->command), c.target);
    return encode({{true, false, Verdict::Invalid, u8"色の操作名、版、対象、引数を確認してください"}, {}}, {});
}
} // namespace slopigment::studio::dockui::picker
