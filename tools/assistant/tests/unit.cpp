// SPDX-License-Identifier: Apache-2.0
#include "assistant.hpp"
#include <array>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace assistant;
void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}
void rejects(string_view input, string_view code = "invalid_json") {
    try {
        (void)parse(input);
    } catch (const Failure& e) {
        check(e.code == code,"wrong JSON failure");
        return;
    }
    throw std::runtime_error("invalid JSON accepted");
}
void parser_cases() {
    const auto data = parse(R"({"n":18446744073709551615,"s":"\uD83D\uDD8C\uFE0F\u0000紙","m":[null,true,-12,0.00001e4]})");
    check(data.at("n").u64() == UINT64_MAX,"64-bit number");
    check(data.at("s").str() == string("🖌️\0紙",11),"UTF-8 and escaped NUL");
    check(parse(dump(data)) == data,"lossless round trip");
    for (auto bad : {"","-","00","-01","NaN","+1","1e-","0.","1true","[0,]","{,}","{","{[]:1}",
                     R"({"x":1,"\u0078":2})",R"("\ud801")",R"("\udc00")",R"("\uda00\u0041")",
                     R"("\q")",R"("\u000z")","\"\n\"","true false","[[]","{\"k\" 2}","/* */null",
                     "\"\x80\"","\"\xc0\x80\"","\"\xe0\x80\x80\"","\"\xed\xa0\x80\"",
                     "\"\xf0\x80\x80\x80\"","\"\xf4\x90\x80\x80\"","\"\xf5\x80\x80\x80\""})
        rejects(bad);
    rejects(string_view("null\0",5));
    rejects(string(max_line+1,' '),"input_limit");
    rejects(string(max_depth,'[')+"0"+string(max_depth,']'),"input_limit");
    rejects("\""+string(max_string+1,'a')+"\"","input_limit");
    rejects(string(65,'1'),"input_limit");
    auto n = string(max_depth-1,'[')+"0"+string(max_depth-1,']');
    check(dump(parse(n)) == n,"depth edge");
    check(parse("\""+string(max_string,'a')+"\"").str().size() == max_string,"string edge");
    string list = "[0";
    for (std::size_t i=2; i<max_nodes; ++i) list += ",0";
    check(parse(list+"]").list().size() == max_nodes-1,"node edge");
    rejects(list+",0]","input_limit");
}

constexpr int width = 135, height = 19;
void compare(Engine& engine, const slopigment::LayerModel& expected) {
    const auto page = engine.call("document.render",Object{});
    const auto& gray = page.at("gray16").list();
    check(gray.size() == width*height,"render size");
    for (int y=0; y<height; ++y)
        for (int x=0; x<width; ++x)
            check(gray[y*width+x].as_int() == expected.sample_gray(x,y),"gray16 != core");
}

// Independent reference: direct LayerModel + Stroke, no Session, dispatcher,
// event filter, coverage mappings, examples or JSON-based expectations.
void rendering_cases() {
    slopigment::LayerModel expected(width,height);
    Engine engine;
    engine.call("document.create",Object{{"width",width},{"height",height}});
    compare(engine,expected);
    std::mt19937 gen(6812);
    const auto below = [&](int limit) { return static_cast<int>(gen() % static_cast<unsigned>(limit)); };
    for (int i=0; i<45; ++i) {
        if (i%9 == 0) {
            const auto id = expected.create_layer();
            const int opacity = 6000+below(59000);
            expected.set_opacity(id,opacity);
            engine.call("layer.create",Object{});
            engine.call("layer.opacity",Object{{"opacity",opacity}});
        }
        const int r = 1+below(7), step = below(r+1);
        const bool erase = i%4 == 3;
        const int density = 1+below(100);
        engine.call("brush.set",Object{{"radius",r},{"spacing",step}});
        engine.call("color.density",Object{{"density",density}});
        engine.call("workspace.control",Object{{"control",erase ? "eraser" : "brush"}});
        Array packets;
        std::vector<slopigment::Sample> samples;
        for (int j=0; j<9; ++j) {
            const int x = below(width), y = below(height);
            const int pressure = j == 3 || j == 6 ? 0 : 1+below(1024);
            auto p = (pressure*65535+512)/1024;
            if (p && !erase) p = std::max(1,p*density/100);
            samples.push_back({x,y,static_cast<std::uint16_t>(p),true});
            packets.emplace_back(Object{{"action",j?"update":"down"},{"x",x},{"y",y},
                {"pointer",UINT32_MAX},{"pressure",j == 6 ? Json{} : Json(pressure)}});
            if (j == 1 || j == 4 || j == 8) {
                auto result = engine.call("pen.samples",Object{{"samples",packets}});
                check(result.at("drawing").flag(),"ownership lost");
                packets.clear();
            }
        }
        const auto cancel = i%7 == 1;
        const auto end = engine.call("pen.samples",Object{{"samples",Array{
            Object{{"action",cancel ? "cancel":"up"},{"pointer",UINT32_MAX}}}}});
        check(end.at("committed").flag() == !cancel,"commit mismatch");
        if (!cancel) {
            engine.call("history.undo",Object{});
            compare(engine,expected);
            engine.call("history.redo",Object{});
            slopigment::draw_stroke(expected.selected_canvas(),{r,step,erase},samples);
        }
        compare(engine,expected);
    }
}
void catalog_cases() {
    std::set<string> ids;
    for (const auto& op : catalog()) {
        check(ids.insert(op.id).second,"duplicate operation ID");
        check(op.run && !op.example.empty() && op.example.back().get_str("op") == op.id,"missing executable example");
        check(lookup(op.id) == &op,"lookup failed");
        auto descriptor = op.describe();
        check(parse(dump(descriptor)) == descriptor,"invalid metadata");
    }
    const auto total = coverage().at("counts").at("all").at("total").as_int();
    check(total > 0,"empty inventory");
}
} // namespace
int main() {
    try {
        parser_cases();
        catalog_cases();
        rendering_cases();
        std::cout << "JSON, schemas and 45 synthetic stroke sequences agree with the direct core.\n";
        return 0;
    } catch (const assistant::Failure& e) {
        std::cerr << e.code << ' ' << e.path << ' ' << e.message << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
    }
    return 1;
}
