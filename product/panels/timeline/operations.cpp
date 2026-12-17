// SPDX-License-Identifier: Apache-2.0
#include "product/panels/timeline/timeline.hpp"
#include "tools/assistant/json.hpp"

#include <array>
#include <limits>

namespace slopigment::studio::dockui::timeline {
namespace {
using assistant::Json;
constexpr std::array<std::string_view, std::variant_size_v<Command>> names{
    "timeline.setup", "timeline.opening", "timeline.create", "timeline.select",
    "timeline.key", "timeline.inbetween", "timeline.protect", "timeline.reuse",
    "timeline.blank", "timeline.pending", "timeline.hold", "timeline.retime",
    "timeline.review", "timeline.undo", "timeline.redo"
};
static_assert(!names.back().empty());

struct Invalid {};
std::uint64_t integer(const Json& j) {
    if (!j.integer() || j.token().front() == '-') throw Invalid{};
    return j.u64();
}
Frame frame(const Json& j) {
    const auto v = integer(j);
    if (!v || v > std::numeric_limits<Frame>::max()) throw Invalid{};
    return static_cast<Frame>(v);
}

Command command(std::string_view name, const Json& args) {
    // Each branch reads exactly the named fields. No ignored, optional or
    // ambient authority parameters are accepted in the JSON payload.
    if (!args.object()) throw Invalid{};
    const auto is = [&](const Command& cmd, std::size_t fields) {
        return name == operation_id(cmd) && args.obj().size() == fields;
    };
    const auto field = [&](std::string_view key) { return frame(args.at(key)); };
    const auto setup = [&] {
        return Setup{field("frames"), {field("numerator"), field("denominator")}};
    };
    if (is(Setup{}, 3)) return setup();
    if (is(Opening{}, 2) && args.at("remember").boolean())
        return Opening{args.at("remember").flag(), integer(args.at("opening"))};
    if (is(Create{}, 4)) return Create{setup(), integer(args.at("opening"))};
    if (is(Select{}, 1)) return Select{field("frame")};
    if (is(Key{}, 1)) return Key{field("frame")};
    if (is(Inbetween{}, 1)) return Inbetween{field("frame")};
    if (is(Protect{}, 1)) return Protect{field("frame")};
    if (is(Reuse{}, 2)) return Reuse{field("frame"), field("from")};
    if (is(Blank{}, 1)) return Blank{field("frame")};
    if (is(Pending{}, 1)) return Pending{field("frame")};
    if (is(exposure::Hold{}, 3)) return exposure::Hold{field("anchor"), field("first"), field("count")};
    if (is(exposure::Retime{}, 4)) {
        const auto& notation = args.at("notation");
        const auto& values = args.at("values");
        if (!notation.text() || (notation.str() != "counts" && notation.str() != "starts") ||
            !values.array() || values.list().empty() || values.list().size() > exposure::Sheet::max_rows)
            throw Invalid{};
        exposure::Retime timing{field("first"), field("last"),
            notation.str() == "counts" ? exposure::Notation::Counts : exposure::Notation::Starts, {}};
        for (const auto& v : values.list()) timing.values.push_back(frame(v));
        return timing;
    }
    if (is(Review{}, 1)) return Review{field("radius")};
    if (is(exposure::Undo{}, 0)) return exposure::Undo{};
    if (is(exposure::Redo{}, 0)) return exposure::Redo{};
    throw Invalid{};
}
} // namespace

std::string_view operation_id(const Command& cmd) noexcept {
    return cmd.valueless_by_exception() ? std::string_view{} : names[cmd.index()];
}

std::optional<Request> decode(std::string_view json) {
    if (json.size() > assistant::max_line) return {};
    try {
        const auto j = assistant::parse(json);
        if (!j.object() || j.obj().size() != 5 || integer(j.at("version")) != 1) return {};
        const auto& target = j.at("expected");
        const auto& op = j.at("operation");
        if (!op.text() || !target.object() || target.obj().size() != 3) return {};
        const Target expected{integer(target.at("document")), integer(target.at("revision")),
                              integer(target.at("layer"))};
        if (!expected.document || !expected.layer) return {};
        return Request{expected, integer(j.at("revision")), command(op.str(), j.at("args"))};
    } catch (const assistant::Failure&) {
        return {};
    } catch (const Invalid&) {
        return {};
    }
}

} // namespace slopigment::studio::dockui::timeline
