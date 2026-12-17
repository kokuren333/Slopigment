// SPDX-License-Identifier: Apache-2.0
#include "modules/aiprovider/module.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <mutex>
#include <new>
#include <set>
#include <string_view>
#include <type_traits>
#include <utility>

namespace slopigment::studio::aiprovider {
namespace {
// S3 issues process-unique IDs. Until S3 advances beyond Prepared, multiple
// adapters could otherwise bind the same host reservation and each submit it.
// Store only live IDs and never hold the lock while calling the host.
std::mutex reservation_mutex;
std::set<RequestId> reservations;

bool claim(RequestId id) {
    std::scoped_lock lock(reservation_mutex);
    return reservations.insert(id).second;
}

void release(RequestId id) {
    std::scoped_lock lock(reservation_mutex);
    reservations.erase(id);
}

// The same rows drive route selection, input isolation and the decoder.
// Examples use a 4 x 3 canvas, one inline RGBA plane for image outputs and
// terminal 3 for the synthetic workflow. No example starts a provider.
constexpr auto tools = R"({"tools":[["new_layer"],["brush",1,1,1,32768]]})";
constexpr auto gpt = R"({"gpt_image":["rgba8",4,3]})";
constexpr auto comfy_image = R"({"comfy_image":[3,"rgba8",4,3,[]]})";
constexpr Operation routes[]{
    {"aiprovider.advice", "文章で相談する", 1, Provider::CodexCLI, Mode::Advice,
     Source::OptionalRegion, Output::Text, Format::CodexFixtureV1,
     "advice", "Advice", R"({"advice":"余白を確認"})"},
    {"aiprovider.annotate", "参照に修正線と説明を付ける", 1, Provider::CodexCLI, Mode::Annotation,
     Source::SelectedLayer, Output::Annotations, Format::CodexFixtureV1,
     "annotation", "RedPen", R"({"annotation":[[[1,1],[2,1]],"輪郭"]})"},
    {"aiprovider.draw.create", "原画を送らず直接描画する", 1, Provider::CodexCLI, Mode::Create,
     Source::None, Output::Tools, Format::CodexFixtureV1, "tools", "Drawing", tools},
    {"aiprovider.draw.edit", "参照に沿って直接描画する", 1, Provider::CodexCLI, Mode::Edit,
     Source::SelectedLayer, Output::Tools, Format::CodexFixtureV1, "tools", "Drawing", tools},
    {"aiprovider.gpt.create", "原画を送らず画像を依頼する", 1, Provider::GPTImage, Mode::Generate,
     Source::None, Output::Image, Format::GPTImageFixtureV1, "gpt_image", "Image", gpt},
    {"aiprovider.gpt.edit", "参照から修正画像を依頼する", 1, Provider::GPTImage, Mode::Edit,
     Source::SelectedLayer, Output::Image, Format::GPTImageFixtureV1, "gpt_image", "Image", gpt},
    {"aiprovider.comfy.create", "原画なしで承認済みの配線を使う", 1, Provider::ComfyUI, Mode::Generate,
     Source::None, Output::Image, Format::ComfyFixtureV1, "comfy_image", "Image", comfy_image},
    {"aiprovider.comfy.edit", "参照付きの配線で修正を依頼する", 1, Provider::ComfyUI, Mode::Edit,
     Source::SelectedLayer, Output::Image, Format::ComfyFixtureV1, "comfy_image", "Image", comfy_image}
};

bool same_region(const std::optional<Bounds>& a, const std::optional<Bounds>& b) {
    return a && b ? a->left == b->left && a->right == b->right &&
                    a->top == b->top && a->bottom == b->bottom : !a && !b;
}

std::size_t area(Bounds b) {
    return static_cast<std::size_t>(b.right - b.left) * static_cast<std::size_t>(b.bottom - b.top);
}

using Settings = std::map<Port, Value>;
using Fields = std::map<std::string, std::string>; // values already encoded as JSON

template<class T, class Predicate>
const T* unique_match(const std::vector<T>& items, Predicate matches) {
    const T* found = nullptr;
    for (const auto& item : items) {
        if (!matches(item)) continue;
        if (found) return nullptr;
        found = &item;
    }
    return found;
}

bool text(std::string_view s, std::size_t limit, bool display = false) {
    if (s.size() > limit || s.find_first_not_of(" \t\r\n") == s.npos) return false;
    bool visible = false;
    for (std::size_t i = 0; i < s.size();) {
        const auto first = static_cast<unsigned char>(s[i++]);
        std::uint32_t cp = first;
        if (first >= 0x80) {
            if (first < 0xc2 || first > 0xf4) return false;
            const int extra = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
            cp &= (0x3fu >> extra);
            for (int n = 0; n < extra; ++n) {
                if (i == s.size()) return false;
                const auto next = static_cast<unsigned char>(s[i++]);
                if ((next & 0xc0) != 0x80) return false;
                cp = (cp << 6) | (next & 0x3f);
            }
            if ((extra == 2 && cp < 0x800) || (extra == 3 && cp < 0x10000) ||
                (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff) return false;
        }
        if (!display || cp == '\t' || cp == '\r' || cp == '\n') continue;
        if (cp < 32 || (cp >= 127 && cp <= 159) || (cp >= 0x2028 && cp <= 0x202e)
            || (cp >= 0x2066 && cp <= 0x2069) || cp == 0xfeff) return false;
        if (cp != 32 && cp != 0xa0 && cp != 0x3000 && !(cp >= 0x2000 && cp <= 0x200f))
            visible = true;
    }
    return !display || visible;
}

bool identifier(std::string_view s) {
    if (!text(s, Limits::id_bytes, true) || s.front() == '.' || s.find("..") != s.npos) return false;
    for (char byte : s) {
        const auto c = static_cast<unsigned char>(byte);
        if (c < 128 && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
            !(c >= '0' && c <= '9') && c != '-' && c != '_' && c != '.') return false;
    }
    return true;
}

std::string quote(std::string_view s) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out = "\"";
    for (char byte : s) {
        const auto c = static_cast<unsigned char>(byte);
        if (c < 32) {
            out += "\\u00";
            out += digits[c >> 4];
            out += digits[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

std::string encode(const Value& value) {
    return std::visit([](const auto& v) -> std::string {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, std::string>) return quote(v);
        else if constexpr (std::is_same_v<T, bool>) return v ? "true" : "false";
        else {
            char buf[64]; // bounded integers and finite binary64 in shortest format
            const auto end = std::to_chars(buf, buf + sizeof(buf), v).ptr;
            std::string s(buf, end);
            if constexpr (std::is_same_v<T, double>)
                if (s.find_first_of(".eE") == s.npos) s += ".0";
            return s;
        }
    }, value);
}

std::string object(const Fields& fields) {
    std::string out = "{";
    for (const auto& [name, value] : fields) {
        if (out.size() > 1) out += ',';
        out += quote(name) + ':' + value;
    }
    return out + '}';
}

std::string_view socket_type(const Value& v) {
    if (std::holds_alternative<std::string>(v)) return "STRING";
    if (std::holds_alternative<bool>(v)) return "BOOLEAN";
    if (std::holds_alternative<double>(v)) return "FLOAT";
    return "INT";
}

bool permitted(const Parameter& p, const Value& v) {
    const auto compatible = [&](const Value& x) {
        const auto* real = std::get_if<double>(&x);
        return x.index() == p.initial.index() && (!real || std::isfinite(*real));
    };
    if (!compatible(v)) return false;
    if (const auto* name = std::get_if<std::string>(&v)) {
        return !p.minimum && !p.maximum && identifier(*name) &&
            ((!p.editable && p.choices.empty()) ||
             std::ranges::find(p.choices, *name) != p.choices.end());
    }
    if (!p.choices.empty()) return false;
    if (std::holds_alternative<bool>(v)) return !p.minimum && !p.maximum;
    if (p.editable && (!p.minimum || !p.maximum)) return false;
    return (!p.minimum || (compatible(*p.minimum) && *p.minimum <= v)) &&
           (!p.maximum || (compatible(*p.maximum) && v <= *p.maximum));
}

bool resolve(NodeId id, const std::vector<Parameter>& params, Settings& overrides,
             Settings& resolved) {
    if (params.size() > 64) return false;
    for (const auto& p : params) {
        Port port{id, p.name};
        const auto it = overrides.find(port);
        const auto& value = it == overrides.end() ? p.initial : it->second;
        if (!identifier(p.name) || (!p.editable && it != overrides.end()) ||
            !permitted(p, p.initial) || !permitted(p, value) ||
            !resolved.emplace(port, value).second) return false;
        if (it != overrides.end()) overrides.erase(it);
    }
    return true;
}

Error codex(Review& r, const Model& m) {
    auto& d = r.request;
    if (!d.settings.empty() || !d.workflow.empty() || !m.parameters.empty())
        return Error::InvalidParameter;
    Fields body{{"model", quote(m.id)}, {"instruction", quote(d.instruction)}};
    if (d.effort.empty()) d.effort = m.default_effort;
    if (!d.effort.empty()) {
        if (!identifier(d.effort) || std::ranges::find(m.efforts, d.effort) == m.efforts.end())
            return Error::UnsupportedEffort;
        body["reasoning_effort"] = quote(d.effort);
    } else if (!m.efforts.empty()) return Error::UnsupportedEffort;
    switch (d.mode) {
    case Mode::Advice:
        body["operation"] = quote("advice");
        body["tools"] = "[]";
        break;
    case Mode::Annotation:
        body["operation"] = quote("annotation");
        body["tools"] = R"(["annotate"])";
        break;
    case Mode::Create:
    case Mode::Edit:
        body["operation"] = quote(d.mode == Mode::Create ? "create" : "direct");
        body["tools"] = R"(["brush","erase","new_layer"])";
        break;
    default: return Error::UnsupportedMode;
    }
    r.json = object(body);
    return Error::None;
}

Error gpt_image(Review& r, const Model& m) {
    auto& d = r.request;
    if (!d.workflow.empty()) return Error::InvalidParameter;
    Settings overrides = std::exchange(d.settings, {});
    if (!resolve(0, m.parameters, overrides, d.settings) || !overrides.empty())
        return Error::InvalidParameter;
    Fields body{{"tool", quote("image_generation")}, {"model", quote(m.id)},
                {"action", quote(d.mode == Mode::Generate ? "generate" : "edit")},
                {"prompt", quote(d.instruction)}};
    for (const auto& [port, value] : d.settings) {
        const auto& name = port.name;
        if (name != "quality" && name != "size" && name != "background" &&
            name != "output_format" && name != "output_compression" &&
            name != "input_fidelity" && name != "n") return Error::InvalidParameter;
        // This host contract can account for exactly one image per request.
        if (name == "n" && value != Value(std::int64_t{1}) && value != Value(std::uint64_t{1}))
            return Error::InvalidParameter;
        body.emplace(name, encode(value));
    }
    r.json = object(body);
    return Error::None;
}

struct Instance {
    const NodeType* type{};
    Fields inputs;
    std::vector<NodeId> consumers;
    std::size_t dependencies{};
};
using Graph = std::map<NodeId, Instance>;

struct Issue {
    Error reason{};
    NodeId node{};
    explicit operator bool() const { return reason != Error::None; }
};

Issue bind_input(Graph& graph, const Port& port, std::string_view type, std::string json) {
    const auto it = graph.find(port.node);
    if (it == graph.end()) return {Error::InvalidEdge, port.node};
    auto& node = it->second;
    const auto* socket = unique_match(node.type->inputs, [&](const Socket& s) {
        return s.name == port.name;
    });
    if (!socket || node.inputs.contains(port.name)) return {Error::InvalidEdge, port.node};
    if (socket->type != type) return {Error::TypeMismatch, port.node};
    node.inputs.emplace(port.name, std::move(json));
    return {};
}

Issue check_graph(Graph& graph) {
    std::vector<NodeId> ready;
    for (const auto& [id, node] : graph) {
        for (const auto& s : node.type->inputs)
            if (s.required && !node.inputs.contains(s.name)) return {Error::MissingInput, id};
        if (!node.dependencies) ready.push_back(id);
    }
    // Every node must contribute to a declared output. Use an iterative walk
    // so the input graph cannot determine the call stack depth.
    for (std::size_t i = 0; i < ready.size(); ++i)
        for (NodeId id : graph.at(ready[i]).consumers)
            if (--graph.at(id).dependencies == 0) ready.push_back(id);
    for (const auto& [id, node] : graph)
        if (node.dependencies) return {Error::Cycle, id};
    for (const auto& [id, node] : graph)
        if (node.consumers.empty() && !node.type->terminal) return {Error::InvalidEdge, id};
    return {};
}

Issue comfy(Review& r, const Endpoint& endpoint, const Model& m) {
    auto& d = r.request;
    const auto* w = unique_match(endpoint.workflows, [&](const Workflow& item) {
        return item.id == d.workflow;
    });
    if (!w || !w->approved || !identifier(w->id) || !w->version)
        return {Error::UnapprovedWorkflow};
    if (w->nodes.empty() || w->nodes.size() > 128 || w->edges.size() > 1024 ||
        w->image.has_value() != (d.mode == Mode::Edit) ||
        w->mask.has_value() != !d.mask.empty() || !m.parameters.empty())
        return {Error::InvalidInput};
    r.workflow_version = w->version;

    Settings overrides = std::exchange(d.settings, {});
    Graph graph;
    for (const auto& n : w->nodes) {
        const auto* type = unique_match(endpoint.types, [&](const NodeType& t) {
            return t.name == n.type;
        });
        if (!n.id || !type || !identifier(n.type) || type->inputs.size() > 64 ||
            type->outputs.size() > 64 || graph.contains(n.id) ||
            !std::ranges::all_of(type->outputs, identifier)) return {Error::UnknownNode, n.id};
        std::set<std::string> names;
        for (const auto& s : type->inputs)
            if (!identifier(s.name) || !identifier(s.type) || !names.insert(s.name).second)
                return {Error::UnknownNode, n.id};
        graph[n.id].type = type;
        if (!resolve(n.id, n.parameters, overrides, d.settings)) return {Error::InvalidParameter, n.id};
    }
    if (!overrides.empty()) return {Error::InvalidParameter, overrides.begin()->first.node};

    auto bind = [&](const Port& port, const std::string& value) {
        return bind_input(graph, port, "STRING", quote(value));
    };
    if (auto e = bind(w->model, m.id)) return e;
    if (auto e = bind(w->prompt, d.instruction)) return e;
    const auto suffix = "-" + std::to_string(r.key.id) + ".png";
    if (w->image)
        if (auto e = bind(*w->image, "source" + suffix)) return e;
    if (w->mask)
        if (auto e = bind(*w->mask, "mask" + suffix)) return e;
    for (const auto& [port, value] : d.settings) {
        if (auto e = bind_input(graph, port, socket_type(value), encode(value))) return e;
    }
    for (const auto& edge : w->edges) {
        auto source = graph.find(edge.from);
        if (source == graph.end() || edge.slot >= source->second.type->outputs.size())
            return {Error::InvalidEdge, edge.from};
        auto link = "[" + quote(std::to_string(edge.from)) + "," + std::to_string(edge.slot) + "]";
        auto e = bind_input(graph, edge.to, source->second.type->outputs[edge.slot], std::move(link));
        if (e) return e;
        source->second.consumers.push_back(edge.to.node);
        ++graph.at(edge.to.node).dependencies;
    }
    if (auto e = check_graph(graph)) return e;

    Fields prompt;
    for (const auto& [id, node] : graph) {
        if (node.type->terminal) r.terminals.push_back(id);
        prompt[std::to_string(id)] = object({{"class_type", quote(node.type->name)},
                                             {"inputs", object(node.inputs)}});
    }
    r.json = object({{"prompt", object(prompt)}});
    return {};
}

bool uses_pixels(const Draft& d) {
    return d.region && operation(d.provider, d.mode)->source != Source::None;
}

Error check_target(const core::Document& doc, const Draft& d) {
    const auto verdict = d.mode == Mode::Advice && !d.region
        ? check_proposal(doc.target(), d.target, doc.drawing()) : doc.check(d.target);
    switch (verdict) {
    case Verdict::Ready: return Error::None;
    case Verdict::Busy: return Error::Busy;
    case Verdict::Stale: return Error::Stale;
    default: return Error::InvalidTarget;
    }
}

Error configure(const core::Document& doc, const Endpoint& endpoint, Review& r,
                integration::Kind& kind, const Model*& model) {
    auto& d = r.request;
    if (auto e = check_target(doc, d); e != Error::None) return e;
    if (!identifier(endpoint.destination) || !identifier(d.model) ||
        !text(d.instruction, Limits::instruction_bytes) || d.settings.size() > Limits::overrides)
        return Error::InvalidInput;

    const auto* route = operation(d.provider, d.mode);
    if (!route) return Error::UnsupportedMode;
    if (d.provider != Provider::CodexCLI && !d.effort.empty()) return Error::UnsupportedEffort;
    if (d.provider == Provider::GPTImage && endpoint.image_tool != Availability::Available)
        return endpoint.image_tool == Availability::Unknown
            ? Error::ImageUnverified : Error::ImageUnavailable;

    r.key.output = route->output;
    kind = route->output == Output::Text ? integration::Kind::Advice :
           route->output == Output::Annotations ? integration::Kind::Annotation :
           integration::Kind::Edit;

    model = unique_match(endpoint.models, [&](const Model& m) {
        return m.provider == d.provider && m.id == d.model;
    });
    if (!model) return Error::MissingModel;
    r.usage = model->usage;
    const auto& layers = doc.layers();
    r.canvas_width = layers.width();
    r.canvas_height = layers.height();
    if (!d.region && route->source != Source::OptionalRegion)
        d.region = Bounds{0, 0, layers.width(), layers.height()};
    if (uses_pixels(d) && !model->accepts_image) return Error::InvalidInput;
    if (!d.mask.empty() && (d.mode != Mode::Edit || !model->accepts_mask))
        return Error::InvalidInput;
    if (d.region) {
        const auto b = *d.region;
        if (b.empty() || b.left < 0 || b.top < 0 ||
            b.right > layers.width() || b.bottom > layers.height()) return Error::InvalidInput;
        const auto pixels = std::uint64_t(b.right - b.left) * std::uint64_t(b.bottom - b.top);
        if (pixels > core::Proposal::max_region_pixels ||
            (!d.mask.empty() && (d.mask.size() != pixels ||
             std::ranges::all_of(d.mask, [](auto m) { return m == 0; })))) return Error::InvalidInput;
    }
    return Error::None;
}

Issue serialize(Review& r, const Endpoint& endpoint, const Model& model) {
    switch (r.request.provider) {
    case Provider::CodexCLI: return {codex(r, model)};
    case Provider::GPTImage: return {gpt_image(r, model)};
    case Provider::ComfyUI: return comfy(r, endpoint, model);
    default: return {Error::UnsupportedMode};
    }
}

// Fixed-depth JSON subset. No object trees, skipped fields, implicit numeric
// conversions or recursion. Names are literal ASCII tokens in the v1 frames.
class Reader {
public:
    explicit Reader(std::string_view json) : rest_(json) {}

    bool take(char c) {
        space();
        if (rest_.empty() || rest_.front() != c) return false;
        rest_.remove_prefix(1);
        return true;
    }
    bool name(std::string_view s) {
        space();
        if (rest_.size() < s.size() + 2 || rest_.front() != '"' ||
            rest_[s.size() + 1] != '"' || rest_.substr(1, s.size()) != s) return false;
        rest_.remove_prefix(s.size() + 2);
        return true;
    }
    bool done() { space(); return rest_.empty(); }

    template<class T>
    bool number(T& value) {
        space();
        if (rest_.empty() || rest_[0] < '0' || rest_[0] > '9') return false;
        const auto* first = rest_.data();
        auto [end, error] = std::from_chars(first, first + rest_.size(), value);
        if (error != std::errc{} || (*first == '0' && end != first + 1)) return false;
        rest_.remove_prefix(static_cast<std::size_t>(end - first));
        return true;
    }

    DecodeError message(std::string& out) {
        if (!take('"')) return DecodeError::Malformed;
        while (!rest_.empty()) {
            char c = rest_.front();
            rest_.remove_prefix(1);
            if (c == '"') return text(out, Limits::text_bytes, true)
                ? DecodeError::None : DecodeError::InvalidText;
            if (static_cast<unsigned char>(c) < 32) return DecodeError::InvalidText;
            if (c != '\\') out += c;
            else {
                if (rest_.empty()) return DecodeError::Malformed;
                c = rest_.front();
                rest_.remove_prefix(1);
                switch (c) {
                case '"': case '\\': case '/': out += c; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u':
                    if (!unicode(out)) return DecodeError::InvalidText;
                    break;
                default: return DecodeError::InvalidText;
                }
            }
            if (out.size() > Limits::text_bytes) return DecodeError::Limit;
        }
        return DecodeError::Malformed;
    }

private:
    std::string_view rest_;
    void space() {
        while (!rest_.empty() && (rest_[0] == ' ' || rest_[0] == '\t' ||
               rest_[0] == '\r' || rest_[0] == '\n')) rest_.remove_prefix(1);
    }
    bool hex(std::uint32_t& code) {
        if (rest_.size() < 4) return false;
        const auto* first = rest_.data();
        const auto result = std::from_chars(first, first + 4, code, 16);
        if (result.ec != std::errc{} || result.ptr != first + 4) return false;
        rest_.remove_prefix(4);
        return true;
    }
    bool unicode(std::string& out) {
        std::uint32_t cp{};
        if (!hex(cp) || (cp >= 0xdc00 && cp <= 0xdfff)) return false;
        if (cp >= 0xd800 && cp <= 0xdbff) {
            if (!rest_.starts_with("\\u")) return false;
            rest_.remove_prefix(2);
            std::uint32_t low{};
            if (!hex(low) || low < 0xdc00 || low > 0xdfff) return false;
            cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
        }
        if (cp < 128) out += static_cast<char>(cp);
        else {
            const int tail = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
            const unsigned prefix = tail == 1 ? 0xc0 : tail == 2 ? 0xe0 : 0xf0;
            out += static_cast<char>(prefix | (cp >> (6 * tail)));
            for (int i = tail - 1; i >= 0; --i)
                out += static_cast<char>(0x80 | ((cp >> (6 * i)) & 63));
        }
        return true;
    }
};

// Only the canvas edge may clip a stamp. The S3 dab representation cannot
// attenuate one pixel of a stamp, so require full mask coverage for drawing.
bool fits(const Review& r, core::Dab d) {
    const auto b = *r.request.region;
    if (d.x < b.left || d.y < b.top || d.x >= b.right || d.y >= b.bottom) return false;
    const int x0 = std::max(0, d.x - d.radius), x1 = std::min(r.canvas_width - 1, d.x + d.radius);
    const int y0 = std::max(0, d.y - d.radius), y1 = std::min(r.canvas_height - 1, d.y + d.radius);
    if (x0 < b.left || y0 < b.top || x1 >= b.right || y1 >= b.bottom) return false;
    if (r.request.mask.empty()) return true;
    for (int y = y0; y <= y1; ++y) {
        const auto row = (y - b.top) * (b.right - b.left);
        for (int x = x0; x <= x1; ++x) {
            const int dx = x - d.x, dy = y - d.y;
            if (dx * dx + dy * dy <= d.radius * d.radius &&
                r.request.mask[static_cast<std::size_t>(row + x - b.left)] != 255) return false;
        }
    }
    return true;
}

DecodeError annotation(Reader& in, const Review& r, RedPen& pen) {
    if (!in.take('[') || !in.take('[')) return DecodeError::Malformed;
    std::size_t stamps = 1;
    do {
        if (pen.line.size() == Limits::commands) return DecodeError::Limit;
        Point p;
        if (!in.take('[') || !in.number(p.x) || !in.take(',') || !in.number(p.y) ||
            !in.take(']')) return DecodeError::Malformed;
        if (!fits(r, {p.x, p.y, 1, 65535})) return DecodeError::OutOfScope;
        if (!pen.line.empty()) {
            const auto last = pen.line.back();
            stamps += static_cast<std::size_t>(std::max(std::abs(p.x - last.x), std::abs(p.y - last.y)));
            if (stamps > Limits::commands) return DecodeError::Limit;
        }
        pen.line.push_back(p);
    } while (in.take(','));
    if (stamps < 2) return DecodeError::InvalidCommand;
    if (!in.take(']') || !in.take(',')) return DecodeError::Malformed;
    if (auto e = in.message(pen.comment); e != DecodeError::None) return e;
    return in.take(']') ? DecodeError::None : DecodeError::Malformed;
}

// Resolve only erasures expressible exactly as a subset of earlier dabs.
bool erase(integration::Edit& overlay, core::Dab disk) {
    if (disk.alpha != 65535) return false;
    const auto square = [](int n) { return std::int64_t{n} * n; };
    bool partial = false;
    auto removed = std::erase_if(overlay.dabs, [&](integration::Dab mark) {
        const auto d2 = square(mark.x - disk.x) + square(mark.y - disk.y);
        if (disk.radius >= mark.radius && d2 <= square(disk.radius - mark.radius)) return true;
        if (d2 <= square(disk.radius + mark.radius)) partial = true;
        return false;
    });
    return removed > 0 && !partial;
}

DecodeError drawing(Reader& in, const Review& r, Drawing& out) {
    if (!in.take('[')) return DecodeError::Malformed;
    int budget = Limits::work_pixels;
    do {
        if (out.commands.size() == Limits::commands) return DecodeError::Limit;
        if (!in.take('[')) return DecodeError::Malformed;
        Command op;
        auto& d = op.dab;
        if (in.name("new_layer")) {
            if (!out.commands.empty()) return DecodeError::InvalidCommand;
        } else {
            if (in.name("brush")) op.tool = Tool::Brush;
            else if (in.name("erase")) op.tool = Tool::Erase;
            else return DecodeError::InvalidCommand;
            if (!in.take(',') || !in.number(d.x) || !in.take(',') || !in.number(d.y) ||
                !in.take(',') || !in.number(d.radius) || !in.take(',') || !in.number(d.alpha))
                return DecodeError::Malformed;
            if (d.radius < 1 || d.radius > Canvas::max_radius || d.alpha < 1 || d.alpha > 65535)
                return DecodeError::InvalidCommand;
            const int side = d.radius * 2 + 1;
            budget -= side * side;
            if (budget < 0) return DecodeError::Limit;
            if (!fits(r, d)) return DecodeError::OutOfScope;
            if (op.tool == Tool::Brush)
                out.overlay.dabs.push_back({d.x, d.y, d.radius, static_cast<std::uint16_t>(d.alpha)});
            else if (!erase(out.overlay, d)) return DecodeError::InvalidCommand;
        }
        if (!in.take(']')) return DecodeError::Malformed;
        out.commands.push_back(op);
    } while (in.take(','));
    if (!in.take(']')) return DecodeError::Malformed;
    return out.overlay.dabs.empty() ? DecodeError::InvalidCommand : DecodeError::None;
}

DecodeError seed_reports(Reader& in, const Review& r, Image& image) {
    for (const auto& [port, value] : r.request.settings)
        if (port.name == "seed") image.seeds.push_back({port.node, value, {}});
    if (!in.take('[')) return DecodeError::Malformed;
    if (in.take(']')) return DecodeError::None;
    do {
        NodeId node{};
        std::uint64_t value{};
        if (!in.take('[') || !in.number(node) || !in.take(',') || !in.number(value) ||
            !in.take(']')) return DecodeError::Malformed;
        auto seed = std::ranges::find(image.seeds, node, &Seed::node);
        if (seed == image.seeds.end() || seed->reported) return DecodeError::InvalidNode;
        seed->reported = value;
    } while (in.take(','));
    return in.take(']') ? DecodeError::None : DecodeError::Malformed;
}

DecodeError image_header(Reader& in, const Review& r, Image& image) {
    if (!in.take('[')) return DecodeError::Malformed;
    const bool graph = r.key.provider == Provider::ComfyUI;
    if (graph) {
        if (!in.number(image.terminal) || !in.take(',')) return DecodeError::Malformed;
        if (std::ranges::find(r.terminals, image.terminal) == r.terminals.end())
            return DecodeError::InvalidNode;
    }
    if (!in.name("rgba8") || !in.take(',') || !in.number(image.width) ||
        !in.take(',') || !in.number(image.height)) return DecodeError::InvalidImage;
    const auto b = *r.request.region;
    if (image.width != b.right - b.left || image.height != b.bottom - b.top)
        return DecodeError::InvalidImage;
    if (graph) {
        if (!in.take(',')) return DecodeError::Malformed;
        if (auto e = seed_reports(in, r, image); e != DecodeError::None) return e;
    }
    return in.take(']') ? DecodeError::None : DecodeError::Malformed;
}

DecodeError body(const Review& r, const ResponseView& frame, Payload& out) {
    const auto& route = *operation(r.key.provider, r.request.mode);
    if (frame.format == Format::Unverified) return DecodeError::Unverified;
    if (frame.format != route.format) return DecodeError::WrongFormat;
    if (frame.json.size() > Limits::json_bytes || frame.rgba.size() > Limits::rgba_bytes)
        return DecodeError::Limit;
    // Count from the approved region, never multiply the two untrusted sizes.
    const auto count = route.output == Output::Image ? area(*r.request.region) : 0;
    if (frame.rgba.size() != count * 4) return DecodeError::InvalidImage;
    Reader in(frame.json);
    if (!in.take('{') || !in.name(route.field) || !in.take(':')) return DecodeError::WrongFormat;
    DecodeError error{};
    switch (route.output) {
    case Output::Text: error = in.message(std::get<integration::Advice>(out).text); break;
    case Output::Annotations: error = annotation(in, r, out.emplace<RedPen>()); break;
    case Output::Tools: error = drawing(in, r, out.emplace<Drawing>()); break;
    case Output::Image: error = image_header(in, r, out.emplace<Image>()); break;
    }
    if (error != DecodeError::None) return error;
    if (!in.take('}') || !in.done()) return DecodeError::Malformed;
    if (auto* image = std::get_if<Image>(&out)) {
        const auto& mask = r.request.mask;
        for (std::size_t i = 0; i < mask.size(); ++i) {
            if (mask[i]) continue;
            const auto px = frame.rgba.subspan(i * 4, 4);
            if (px[0] || px[1] || px[2] || px[3]) return DecodeError::OutOfScope;
        }
        image->mask = mask;
        image->rgba.assign(frame.rgba.begin(), frame.rgba.end());
    }
    return DecodeError::None;
}
} // namespace

bool Image::same_pixels(const Image& other) const {
    if (width <= 0 || height <= 0 || width != other.width || height != other.height) return false;
    const auto count = std::uint64_t(width) * std::uint64_t(height);
    return count <= Limits::pixels && rgba.size() == 4 * count && rgba == other.rgba;
}

ReplyTag Decoder::tag() const {
    if (!request_) return {};
    const auto& r = *request_;
    return {r.key, r.request.mode, r.destination, r.request.model, r.request.workflow,
            r.workflow_version, r.request.region};
}

Decoded Decoder::decode(const ResponseView& frame) const {
    Decoded result(request_);
    if (!request_) return result;
    const auto& r = *request_;
    const auto& t = frame.tag;
    if (t.key != r.key || t.mode != r.request.mode || t.destination != r.destination ||
        t.model != r.request.model || t.workflow != r.request.workflow ||
        t.workflow_version != r.workflow_version || !same_region(t.region, r.request.region))
        return result;
    try {
        Payload payload;
        result.error_ = body(r, frame, payload);
        if (result.error_ == DecodeError::None)
            result.reply_.emplace(t, std::move(payload), frame.format);
    } catch (const std::bad_alloc&) {
        result.error_ = DecodeError::Resource;
    }
    return result;
}

std::span<const Operation> operations() { return routes; }

const Operation* operation(Provider provider, Mode mode) {
    for (const auto& route : routes)
        if (route.provider == provider && route.mode == mode) return &route;
    return nullptr;
}

const Operation* operation(std::string_view id, unsigned version) {
    for (const auto& route : routes)
        if (route.id == id && route.version == version) return &route;
    return nullptr;
}

std::array<Field, 14> Operation::arguments() const {
    constexpr auto max_id = std::numeric_limits<std::uint64_t>::max();
    const bool graph = provider == Provider::ComfyUI, direct = provider == Provider::CodexCLI;
    return {{
        {"endpoint.destination", "registered_id", "bytes", 1, Limits::id_bytes},
        {"target.document", "uint64", "id", 1, max_id},
        {"target.revision", "uint64", "revision", 0, max_id},
        {"target.layer", "uint64", "id", 1, max_id},
        {"instruction", "utf8", "bytes", 1, Limits::instruction_bytes},
        {"model", "model_id", "bytes", 1, Limits::id_bytes},
        {"effort", "effort_id", "bytes", 1, Limits::id_bytes,
            direct ? Missing::ModelDefault : Missing::Forbidden},
        {"workflow", "approved_id", "bytes", 1, Limits::id_bytes,
            graph ? Missing::Reject : Missing::Forbidden},
        {"settings", "map<Port,Value>", "overrides", 0, Limits::overrides,
            direct ? Missing::Forbidden : Missing::ModelDefault},
        {"region", "half_open_document_xyxy", "pixels", 1, Limits::pixels,
            source == Source::OptionalRegion ? Missing::Empty : Missing::WholeLayer},
        {"mask", "coverage8_row_major", "bytes", 1, Limits::pixels,
            mode == Mode::Edit ? Missing::Empty : Missing::Forbidden},
        {"approval.send", "bool", "flag", 1, 1, Missing::False},
        {"approval.generate", "bool", "flag", output == Output::Image ? 1u : 0u, 1, Missing::False},
        {"approval.use_quota", "bool", "required_unless_unmetered", 0, 1, Missing::False}
    }};
}

std::span<const Field> Operation::returns() const {
    static constexpr Field advice[]{{"text", "utf8", "bytes", 1, Limits::text_bytes}};
    static constexpr Field pen[]{
        {"line", "document_xy[]", "vertices", 2, Limits::commands},
        {"comment", "utf8", "bytes", 1, Limits::text_bytes}};
    static constexpr Field drawing[]{
        {"commands", "Command[]", "operations", 1, Limits::commands},
        {"dab.radius", "int", "px", 1, Canvas::max_radius},
        {"dab.alpha", "int", "alpha16", 1, 65535},
        {"overlay", "Edit", "stamps", 1, Limits::commands}};
    static constexpr Field image[]{
        {"width", "int", "region_width_px", 1, Limits::pixels},
        {"height", "int", "region_height_px", 1, Limits::pixels},
        {"rgba", "straight_rgba8_row_major", "bytes", 4, Limits::rgba_bytes},
        {"mask", "coverage8_row_major", "bytes", 1, Limits::pixels, Missing::Empty},
        {"terminal", "uint32", "node_id", 1, std::numeric_limits<NodeId>::max()},
        {"seeds", "Seed[]", "nodes", 0, 128, Missing::Unreported}};
    switch (output) {
    case Output::Text: return advice;
    case Output::Annotations: return pen;
    case Output::Tools: return drawing;
    case Output::Image: return provider == Provider::ComfyUI ? std::span<const Field>(image)
                                                            : std::span<const Field>(image, 4);
    }
    return {};
}

Recovery Status::recovery() const {
    if (needs_reconciliation()) return Recovery::Reconcile;
    if (failure == Failure::Offline) return Recovery::CheckEndpoint;
    if (failure == Failure::Rejected) return Recovery::CheckRequest;
    if (failure == Failure::Resource || decode_error == DecodeError::Limit) return Recovery::ReduceWork;
    if (decode_error == DecodeError::Stale) return Recovery::RefreshTarget;
    if (failure == Failure::InvalidResponse) return Recovery::CheckResponse;
    return Recovery::None;
}

Adapter::Adapter(integration::Session& session, Endpoint endpoint, Transport& transport)
    : session_(session), endpoint_(std::move(endpoint)), transport_(transport) {}

Adapter::~Adapter() {
    if (status_.phase == Phase::Prepared) release(status_.key.id);
}

bool Adapter::pending() const {
    return status_.phase == Phase::Queued || status_.phase == Phase::Running;
}

bool Adapter::matches_pending(Key key) {
    if (!pending() || key != status_.key) return false;
    if (session_.proposals().scope(key.id)) return true;
    // The host may have cancelled in S3 and already prepared another request.
    (void)cancel(key.id);
    return false;
}

Error Adapter::prepare(Draft draft) {
    return prepare_impl(std::move(draft), 0);
}

Error Adapter::bind(RequestId id, Draft draft) {
    if (!id) return Error::WrongRequest;
    return prepare_impl(std::move(draft), id);
}

Error Adapter::prepare_impl(Draft draft, RequestId bound) {
    problem_node_ = 0;
    if (review_) return Error::Busy;
    if (status_.needs_reconciliation()) return Error::NeedsReconciliation;
    Review r;
    r.request = std::move(draft);
    const auto& d = r.request;
    integration::Kind kind{};
    const Model* model{};
    if (auto e = configure(session_.document(), endpoint_, r, kind, model); e != Error::None)
        return e;
    r.destination = endpoint_.destination;
    r.key.target = d.target;
    r.key.provider = d.provider;
    if (bound) {
        const auto& proposals = session_.proposals();
        const auto* scope = proposals.scope(bound);
        // Some hosts reserve an edit to preview a complete correction line.
        if (!scope || proposals.phase() != integration::Phase::Prepared ||
            (scope->kind != kind && !(kind == integration::Kind::Annotation &&
                                      scope->kind == integration::Kind::Edit)) ||
            scope->target != d.target || scope->destination != r.destination ||
            scope->model != d.model || !same_region(scope->region, d.region))
            return Error::WrongRequest;
    }
    r.key.id = bound ? bound : session_.prepare({d.target, kind, r.destination, d.model, d.region});
    if (!r.key.id) return Error::Busy;
    try {
        if (auto issue = serialize(r, endpoint_, *model)) {
            problem_node_ = issue.node;
            if (!bound) (void)session_.cancel(r.key.id);
            return issue.reason;
        }
        auto frozen = std::make_shared<const Review>(std::move(r));
        if (!claim(frozen->key.id)) return Error::Busy;
        review_ = std::move(frozen);
        bound_ = bound != 0;
        status_ = {review_->key, Phase::Prepared};
        return Error::None;
    } catch (...) {
        if (!bound) (void)session_.cancel(r.key.id);
        throw;
    }
}

Error Adapter::authorize(RequestId id, Approval approval) {
    if (status_.phase != Phase::Prepared || id != status_.key.id) return Error::WrongRequest;
    if (!session_.proposals().scope(id)) {
        (void)cancel(id);
        return Error::WrongRequest;
    }
    const auto& r = *review_;
    if (!approval.send || (r.key.output == Output::Image && !approval.generate) ||
        (r.usage != Usage::Unmetered && !approval.use_quota)) return Error::Consent;
    return check_target(session_.document(), r.request);
}

Packet Adapter::packet() const {
    const auto& r = *review_;
    Packet out{r.key, r.destination, r.request.region, r.json, {}, r.request.mask,
               r.request.workflow, r.workflow_version};
    out.decoder.request_ = review_;
    return out;
}

Error Adapter::dispatch(RequestId id, Approval approval) {
    if (bound_) return Error::WrongRequest;
    if (auto e = authorize(id, approval); e != Error::None) return e;
    auto out = packet();
    auto input = session_.dispatch(id, integration::Consent::Granted);
    if (!input) return Error::WrongRequest;
    if (uses_pixels(review_->request)) out.alpha = std::move(input->alpha);
    return send(std::move(out));
}

Error Adapter::submit(Key key, Approval approval, std::span<const std::uint16_t> source) {
    if (!bound_ || key != status_.key) return Error::WrongRequest;
    if (auto e = authorize(key.id, approval); e != Error::None) return e;
    if (session_.proposals().phase() != integration::Phase::Pending) return Error::WrongRequest;
    const auto& d = review_->request;
    if (source.size() != (uses_pixels(d) ? area(*d.region) : 0)) return Error::InvalidInput;
    auto out = packet();
    if (!source.empty()) {
        // A correctly sized crop from a different layer is still not approved.
        const auto b = *d.region;
        const auto layer = session_.document().layer_pixels(key.target.layer);
        std::size_t i = 0;
        for (int y = b.top; y < b.bottom; ++y)
            for (int x = b.left; x < b.right; ++x, ++i)
                if ((d.mask.empty() || d.mask[i]) && source[i] != layer.pixel(x, y).a)
                    return Error::InvalidInput;
        out.alpha.assign(source.begin(), source.end());
    }
    return send(std::move(out));
}

Error Adapter::send(Packet out) {
    const Key key = out.key;
    for (std::size_t i = 0; i < out.mask.size(); ++i)
        if (!out.mask[i]) out.alpha[i] = 0;
    // Consume approval before crossing the boundary. A throwing transport may
    // already have accepted the request, so there is no automatic retry.
    release(key.id);
    status_.phase = Phase::Queued;
    Failure failure;
    try {
        failure = transport_.submit(std::move(out));
    } catch (...) {
        failure = Failure::Unknown;
    }
    if (failure == Failure::None) return Error::None;
    (void)finish(key, failure);
    return Error::Transport;
}

Received Adapter::receive(Decoded&& decoded) {
    if (decoded.error_ == DecodeError::WrongRequest || !review_ ||
        decoded.request_.lock() != review_ || !matches_pending(status_.key) ||
        session_.proposals().phase() != integration::Phase::Pending)
        return DecodeError::WrongRequest;
    auto error = decoded.error_;
    if (error == DecodeError::None) {
        const auto current = check_target(session_.document(), review_->request);
        if (current == Error::Busy) return DecodeError::Busy;
        if (current != Error::None) error = DecodeError::Stale;
    }
    if (error != DecodeError::None) {
        status_.decode_error = error;
        (void)finish(status_.key, error == DecodeError::Resource ?
                     Failure::Resource : Failure::InvalidResponse);
        return error;
    }
    status_.validated_format = decoded.reply_->format;
    (void)finish(status_.key, Failure::None);
    return std::move(*decoded.reply_);
}

bool Adapter::progress(Key key, int percent, NodeId node) {
    if (!matches_pending(key) || percent < status_.percent || percent > 100)
        return false;
    if (node) {
        if (key.provider != Provider::ComfyUI) return false;
        const auto* w = unique_match(endpoint_.workflows, [&](const Workflow& item) {
            return item.id == review_->request.workflow;
        });
        if (!w || std::ranges::find(w->nodes, node, &Node::id) == w->nodes.end()) return false;
    }
    status_.phase = Phase::Running;
    status_.percent = percent;
    status_.node = node;
    return true;
}

bool Adapter::finish(Key key, Failure failure) {
    if (!matches_pending(key)) return false;
    if (failure == Failure::None) {
        status_.phase = Phase::Completed;
        status_.percent = 100;
    } else {
        status_.phase = Phase::Failed;
        status_.failure = failure;
        (void)session_.cancel(key.id);
    }
    review_.reset();
    return true;
}

bool Adapter::cancel(RequestId id) {
    if (!review_ || id != status_.key.id) return false;
    const bool submitted = pending();
    if (!submitted) release(id);
    status_.phase = Phase::Cancelled;
    (void)session_.cancel(id);
    review_.reset();
    if (submitted) {
        bool confirmed = false;
        try {
            confirmed = transport_.cancel(status_.key);
        } catch (...) {
            // Local cancellation stands even if remote status is unknown.
        }
        if (!confirmed && status_.key.id == id) status_.failure = Failure::StopUnconfirmed;
    }
    return true;
}

bool Adapter::reconcile(Key key, Receipt receipt) {
    if (key != status_.key || !status_.needs_reconciliation()) return false;
    if (receipt != Receipt::NotAccepted && receipt != Receipt::Stopped &&
        receipt != Receipt::Finished) return false;
    status_.receipt = receipt;
    return true;
}
} // namespace slopigment::studio::aiprovider
