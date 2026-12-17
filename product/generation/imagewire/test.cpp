// SPDX-License-Identifier: Apache-2.0
#include "product/generation/imagewire/fixture.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>

namespace image_fixture {
namespace {
using namespace std::chrono_literals;
using namespace slopigment::studio;
using namespace generation;
using std::string;
using std::string_view;

constexpr string_view submitted = "VLSIFFMMHT";
constexpr string_view released = "VLSIFFMMHTU";
string_view test_case;
Request request() {
    return {{7501,7,3},{1,1,9,5},string(prompt),string(model),string(effort),true};
}

// Run this test executable itself under a scenario name. The only evidence
// outside its scratch directory is a short sequence of operation codes.
struct Peer {
    fs::path file, events;
    Peer(const fs::path& self, string_view name)
        : file(root()/(string(name)+self.extension().string())), events(root()/(string(name)+".events")) {
        test_case = name;
        check(fs::copy_file(self,file));
    }
    ~Peer() {
        std::error_code ec;
        fs::remove(file,ec);
        fs::remove(events,ec);
    }
    string trace() const {
        std::ifstream in(events,std::ios::binary);
        return {std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()};
    }
    bool reached(char code) const {
        const auto until = wire::Clock::now()+4s;
        do {
            if (trace().find(code) != string::npos) return true;
            std::this_thread::sleep_for(5ms);
        } while (wire::Clock::now() < until);
        return false;
    }
    Reply run(const Request& r, std::stop_token stop = {}, std::chrono::milliseconds timeout = 8s) const {
        return wire::with_executable(r,stop,file,timeout);
    }
};

void rejected(const Reply& reply, string_view reason = {}) {
    check(!reply.error.empty() && reply.image.rgba.empty() && !reply.image.width && !reply.image.height);
    check(reply.error.find(reason) != string::npos);
    for (auto secret : {prompt,model,effort,string_view("sensitive"),string_view("private-"),
                        string_view("possible-result"),string_view("imagewire-test-temp")})
        check(reply.error.find(secret) == string::npos);
}

void before_launch(const fs::path& self) {
    Peer peer(self,"invalid");
    auto input = request();
    std::stop_source cancel;
    cancel.request_stop();
    rejected(generate({},cancel.get_token()),"中止");
    rejected(peer.run(input,cancel.get_token()),"中止");
    rejected(wire::with_executable(input,{},fs::path{},1s),"CLI");
    for (auto text : {string{},string("　 \n"),string("\xe0\x80\x80"),string("x\0",2),
                      string("\u200b\u200d"),string(16385,'x')}) {
        input.prompt = text;
        rejected(peer.run(input),"依頼文");
    }
    input = request();
    input.model.clear();
    rejected(peer.run(input),"依頼文");
    input = request();
    input.effort = "other\nvalue";
    rejected(peer.run(input),"依頼文");
    input.effort.clear();
    rejected(peer.run(input),"依頼文");
    input = request();
    input.target.document = 0;
    rejected(peer.run(input),"依頼文");
    input = request();
    input.target.layer = 0;
    rejected(peer.run(input),"依頼文");
    for (auto area : {slopigment::Bounds{},slopigment::Bounds{-1,0,5,2},
                      slopigment::Bounds{0,0,32769,5},slopigment::Bounds{1,2,2,1}}) {
        input = request();
        input.region = area;
        rejected(peer.run(input),"依頼文");
    }
    check(peer.trace().empty());
}

template<class F> bool refuses(F f) {
    try { f(); }
    catch (...) { return true; }
    return false;
}

void codecs() {
    test_case = "codecs";
    const wire::Budget budget{wire::Clock::now()+8s,{}};
    const auto decode = [&](string_view text){ return wire::decode(text,true,budget); };
    const auto parse = [](string_view text) {
        std::size_t used{};
        return wire::parse_frame(text,used);
    };
    for (auto extra : {0,5,6}) {
        auto valid = encode(png(samples,extra));
        check(decode(valid).rgba == samples);
        const auto last = valid.find_last_not_of('=');
        if (last+1 < valid.size()) {
            ++valid[last]; // Same decoded bytes, nonzero pad bits.
            check(refuses([&]{ decode(valid); }));
        }
    }
    auto valid = encode(png(samples));
    for (const auto& text : {string{},valid.substr(1),valid+"===="," "+valid.substr(1),
                             valid.substr(0,3)+"="+valid.substr(4),valid+"\n",string("AAAA"),
                             string("data:image/png;base64,")+valid,valid.substr(0,4)+"____"+valid.substr(8)})
        check(refuses([&]{ decode(text); }));
    {
        string too_big(wire::encoded_limit,'A');
        check(refuses([&]{ decode(too_big); }));
        too_big += "AAAA";
        check(refuses([&]{ decode(too_big); }));
        too_big.resize(wire::frames.line_bytes+1);
        check(refuses([&]{ parse(too_big); }));
    }

    const string head = R"({"method":"item/completed","params":{"item":{"type":"imageGeneration",)";
    const string big(assistant::max_string+1,'A');
    const auto frame = head+R"("result":")"+big+R"("}}})";
    check(refuses([&]{ assistant::parse(frame); }));
    check(parse(frame).at("params").at("item").at("result").str() == big);
    std::size_t used = wire::frames.ordinary_limit-3;
    check(wire::parse_frame("{}",used).object());
    check(refuses([&]{ wire::parse_frame("{}",used); }));
    const auto escaped = head+R"("res\u0075lt":")"+big.substr(2)+R"(\u002b\/"}}})";
    check(parse(escaped).at("params").at("item").at("result").str() == big.substr(2)+"+/");
    for (const auto& bad : {
            head+R"("result":null,"revisedPrompt":")"+big+R"("}}})",
            head+R"("result":null,"res\u0075lt":")"+big+R"("}}})",
            head+R"("result":")"+big+R"(","result":"AAAA"}}})",
            head+R"("result":")"+big+R"(\q"}}})",
            frame.substr(0,frame.size()-4),frame+frame,
            R"({"method":"item/completed","params":{"item":{"type":"agentMessage","result":")"+big+R"("}}})",
            R"({"id":1,"result":")"+big+R"("})"})
        check(refuses([&]{ parse(bad); }));
}

void edges() {
    test_case = "edges";
    const wire::Budget budget{wire::Clock::now()+8s,{}};
    // Fully transparent red must not tint the neighbouring blue when fitted.
    const Bytes edge{255,0,0,0, 0,0,255,255, 0,255,0,127, 0,255,0,128};
    auto decoded = wire::decode(encode(png(edge)),true,budget);
    check(decoded.rgba == edge);
    auto r = request();
    r.region = {0,0,2,1};
    const auto placed = fit(r,std::move(decoded),2,1);
    check(placed.image.rgba == Bytes{0,0,255,128, 0,255,0,128});
    color::Surface layer(2,1);
    layer.import_srgb8(placed.image.rgba);
    const auto blue = layer.pixel(0,0);
    const auto black = color::source_over(blue,{0,0,0,65535});
    const auto white = color::source_over(blue,{65535,65535,65535,65535});
    check(black == color::Rgba16{0,0,32896,65535});
    check(white == color::Rgba16{32639,32639,65535,65535});
}

void studio_default() {
    test_case = "studio-default";
    using assistant::Object;
    codex::rpc::Turn normal("studio",aiprompt::Options{});
    normal.bind(Object{{"turn",Object{{"status","inProgress"},{"id","one"},{"items",assistant::Array{}}}}});
    Object image{{"type","imageGeneration"},{"id","art"},{"status","completed"},{"result",encode(png(samples))}};
    try {
        normal.event(Object{{"method","item/completed"},{"params",Object{
            {"item",image},{"threadId","studio"},{"turnId","one"},{"completedAtMs",123}}}});
    } catch (codex::Error error) {
        check(error == codex::Error::Disallowed);
        return;
    }
    check(false);
}

void successes(const fs::path& self) {
    for (string_view name : {"standard","early","old","summary","summary-file","split","inline-path","large",
                             "opaque","keep-alpha"}) {
        Peer peer(self,name);
        auto input = request();
        input.transparent = name!="opaque" && name!="keep-alpha";
        // Allow slower CI machines to process the multi-MiB fixture.
        const auto started = wire::Clock::now();
        auto reply = peer.run(input,{},name=="large" ? 30s : 8s);
        if (name=="large") {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                wire::Clock::now()-started);
            std::cerr << "large image round trip: " << elapsed.count() << " ms, trace="
                      << peer.trace() << " error=" << reply.error << '\n';
        }
        check(peer.trace() == released);
        check(reply.error.empty() && reply.image.width == 4 && reply.image.height == 1);
        auto expected = samples;
        if (name == "opaque") for (std::size_t i=3; i<expected.size(); i+=4) expected[i] = 255;
        check(reply.image.rgba == expected);
        const auto placed = fit(input,std::move(reply.image),10,6);
        check(placed.target == input.target && placed.x == 3 && placed.y == 2);
        check(placed.image.rgba == expected); // Preserve RGB at alpha 0, 127, 128 and 255.
    }
}

void rejected_before_send(const fs::path& self) {
    for (string_view name : {"login","wrong-version","missing-feature","disabled","removed",
                             "shell-on","duplicate-feature","feature-error","feature-cycle",
                             "hidden","no-text","unreported-input","no-effort","model-cycle","bad-thread-model",
                             "bad-thread-effort","persist","unsafe","hook"}) {
        Peer peer(self,name);
        const auto reply = peer.run(request());
        rejected(reply);
        const auto trace = peer.trace();
        check(!trace.empty() && submitted.starts_with(trace) && trace.size() < submitted.size());
        if (name == "login") check(trace == "VL");
        if (name == "missing-feature" || name == "disabled" || name == "feature-error") {
            check(trace.find('M') == string::npos);
            rejected(reply,"画像生成機能");
        }
        if (name == "hidden" || name == "no-effort" || name == "no-text" || name=="unreported-input")
            check(trace == "VLSIFFMM");
    }
}

void malformed(const fs::path& self) {
    struct Case { string_view name, reason{}, trace{submitted}; };
    for (Case row : {
        Case{"wrong-rpc","開始"}, Case{"start-error","開始"}, Case{"early-error","開始"},
        Case{"nil-turn"}, Case{"wrong-thread"}, Case{"disconnect","接続"}, Case{"broken-json"},
        Case{"bad-model","自動切替"}, Case{"bad-effort","自動切替"}, Case{"reroute","自動切替"},
        Case{"terminal-effort","自動切替"}, Case{"retry","正常"}, Case{"approval","許可"},
        Case{"command","許可"}, Case{"mcp","許可"}, Case{"view","許可"}, Case{"web","許可"},
        Case{"upload","許可"}, Case{"changed-text","許可"}, Case{"input","許可"},
        Case{"input-at-start","許可"}, Case{"bad-input"}, Case{"orphan"}, Case{"text-only","ありません"},
        Case{"wrong-type"}, Case{"missing-thread"}, Case{"foreign-only","ありません"},
        Case{"new-id"}, Case{"wrong-item"}, Case{"bad-id"}, Case{"body-turn"}, Case{"missing-time"},
        Case{"bad-status","正常"}, Case{"pending","正常"}, Case{"usage","利用上限"},
        Case{"failure","正常"}, Case{"missing-failure"}, Case{"generation-mismatch","識別子"},
        Case{"bad-flag","透過"}, Case{"opaque-fallback","透過",released}, Case{"empty","ありません"},
        Case{"file-id","未対応"}, Case{"path-only","未対応"}, Case{"id-and-path","未対応"},
        Case{"bad-base64","PNG",released}, Case{"bad-crc","PNG",released}, Case{"not-png","PNG",released},
        Case{"invalid-inline","PNG",released}, Case{"start-twice"}, Case{"multiple"}, Case{"duplicate"},
        Case{"late-duplicate",{},released}, Case{"double-end",{},released}, Case{"summary-only"},
        Case{"after-release",{},released}, Case{"extra-reply",{},released}, Case{"nonzero-exit","接続",released},
        Case{"summary-change"}, Case{"summary-id"}, Case{"summary-origin","識別子"},
        Case{"summary-duplicate"}, Case{"summary-tool","許可"},
        Case{"failed","正常"}, Case{"turn-error","正常"}, Case{"interrupted","中止"},
        Case{"no-terminal","接続"}}) {
        Peer peer(self,row.name);
        auto reply = peer.run(request());
        check(peer.trace() == row.trace);
        rejected(reply,row.reason);
    }
}

void interruptions(const fs::path& self) {
    for (string_view name : {"cancel","cancel-race","cancel-no-ack","cancel-after-image","timeout"}) {
        Peer peer(self,name);
        Reply reply;
        const auto start = wire::Clock::now();
        if (name == "timeout") {
            reply = peer.run(request(),{},1500ms);
            rejected(reply,"時間切れ");
        } else {
            std::jthread worker([&](std::stop_token stop){ reply = peer.run(request(),stop); });
            check(peer.reached(name=="cancel-after-image" ? 'B' : 'T'));
            worker.request_stop();
            worker.join();
            rejected(reply,name=="cancel-no-ack" || name=="cancel-after-image" ? "未確認" : "中止");
        }
        check(wire::Clock::now()-start < 5s);
        check(peer.trace() == (name=="cancel-after-image" ? "VLSIFFMMHTBX" : "VLSIFFMMHTX"));
    }
}

void isolation(const fs::path& self) {
    Peer first(self,"first"), second(self,"second");
    auto a = request(), b = request();
    b.target = {7502,9,5};
    Reply one;
    std::jthread worker([&](std::stop_token stop){ one = first.run(a,stop); });
    check(first.reached('B'));
    auto two = second.run(b);
    const auto flag = root()/"release-first";
    check(bool(std::ofstream(flag).put('1')));
    worker.join();
    check(fs::remove(flag));
    check(first.trace() == "VLSIFFMMHTBU" && second.trace() == released);
    check(one.error.empty() && two.error.empty());
    const auto p = fit(a,std::move(one.image),10,6);
    const auto q = fit(b,std::move(two.image),10,6);
    auto different = samples;
    different[4] = 13;
    check(p.target == a.target && q.target == b.target);
    check(p.image.rgba == samples && q.image.rgba == different);
}
} // namespace

int test(const fs::path& self) {
    try {
        check(fs::is_empty(root()));
        before_launch(self);
        codecs();
        edges();
        studio_default();
        successes(self);
        rejected_before_send(self);
        malformed(self);
        interruptions(self);
        isolation(self);
        check(fs::is_empty(root()));
        return 0;
    } catch (Failure failure) {
        std::cerr << "Fixture " << test_case << " failed at check " << failure.line << '\n';
    } catch (...) {
        std::cerr << "Fixture " << test_case << " failed\n";
    }
    return 1;
}
} // namespace image_fixture

int main(int argc, char** argv) {
    if (argc > 1) return image_fixture::child(argc,argv);
    return image_fixture::test(std::filesystem::absolute(argv[0]));
}
