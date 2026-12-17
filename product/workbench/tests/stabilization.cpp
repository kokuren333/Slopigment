// SPDX-License-Identifier: Apache-2.0
#include "check.hpp"
#include "product/workbench/stabilizer.hpp"
#include <climits>
#include <type_traits>
#include <utility>

namespace slopigment::studio::workbench::tests {
namespace {
static_assert(sizeof(Stabilizer) <= 64 && std::is_trivially_copyable_v<Stabilizer>);
constexpr V screen{1080,710,96};

bool same(Sample a, Sample b) {
    return a.x == b.x && a.y == b.y && a.pressure == b.pressure && a.contact == b.contact;
}

struct Motion {
    double rms, lag;
    int worst, extra;
};

// Include every emitted point (even restored vertices) in the transverse
// error. Lag measures the newest tip BEFORE release in document pixels.
Motion line(int level, int stride, bool irregular, bool vertical = false, int amplitude = 2) {
    constexpr int count = 1000;
    Stabilizer filter;
    unsigned random = 187;
    int sum = 0, delay = 0, worst = 0, extra = 0;
    Sample previous{};
    const auto score = [&](Sample p) {
        const int error = (vertical ? p.x : p.y) - 100;
        sum += error * error;
    };
    for (int i = 0; i < count; ++i) {
        random = random * 1664525u + 1013904223u;
        const int jitter = irregular ? int((random >> 16) % 5) - 2 : i%2 ? amplitude : -amplitude;
        Sample raw{10 + i*stride, 100 + jitter, std::uint16_t(1 + i*61), true};
        if (vertical) std::swap(raw.x,raw.y);
        InkEvent e{i ? Event::Move : Event::Begin, 9, raw};
        const auto tail = filter.process(e, level);
        if (tail) {
            CHECK(i > 0 && same(*tail, previous));
            score(*tail);
            ++extra;
        }
        CHECK(e.event == (i ? Event::Move : Event::Begin) && e.pointer == 9);
        CHECK(e.sample.contact && e.sample.pressure == raw.pressure);
        if (!level || !i || stride >= 8) CHECK(!tail && same(e.sample, raw));
        const int lag = vertical ? raw.y - e.sample.y : raw.x - e.sample.x;
        CHECK(lag >= 0 && lag <= 3);
        CHECK(std::abs(raw.y-e.sample.y) <= 3 && std::abs(raw.x-e.sample.x) <= 3);
        worst = std::max(worst, lag);
        delay += lag;
        score(e.sample);
        previous = raw;
    }
    InkEvent up{Event::End, 9, {}};
    if (const auto tail = filter.process(up,level)) {
        CHECK(same(*tail,previous));
        score(*tail);
        ++extra;
    }
    return {std::sqrt(double(sum)/(count+extra)), double(delay)/count, worst, extra};
}

void motion() {
    for (bool irregular : {false,true}) {
        const auto raw = line(0,1,irregular);
        const auto medium = line(50,1,irregular);
        const auto slow = line(100,1,irregular);
        const auto vertical = line(100,1,irregular,true);
        const auto fast = line(100,12,irregular);
        CHECK(raw.rms > 1.3 && medium.rms < raw.rms && slow.rms < medium.rms);
        CHECK(slow.rms < raw.rms * (irregular ? .70 : .15));
        CHECK(slow.lag > 0 && slow.lag <= 1.1 && slow.worst <= 2);
        CHECK(slow.extra < 50 && slow.rms == vertical.rms && slow.lag == vertical.lag);
        CHECK(fast.rms == raw.rms && fast.worst == 0 && fast.extra == 0);
        std::cout << (irregular ? "irregular" : "alternating")
                  << " n=1000, RMS px (0/50/100) " << raw.rms << '/' << medium.rms << '/' << slow.rms
                  << ", slow lag mean/max " << slow.lag << '/' << slow.worst
                  << ", fast lag mean/max " << fast.lag << '/' << fast.worst << '\n';
    }
    const auto slow = line(100,2,false);
    const auto medium = line(100,6,false);
    CHECK(slow.rms < medium.rms && medium.rms < line(100,12,false).rms);
    CHECK(slow.lag/2 > medium.lag/6 && slow.worst <= 3 && medium.worst <= 3);
    // In a fitted view a 2px wobble on screen can be 6px on paper.
    const auto fit = line(100,3,false,false,6);
    CHECK(fit.rms < 3.1 && fit.worst <= 3);
    CHECK(line(100,12,false,false,6).worst == 0);
}

void oblique_motion() {
    // Both axes may alternate sign while the pen advances diagonally.
    // Measure error normal to the intended line and lag along it.
    for (const auto& [u,v] : {std::pair{1,1}, {1,-1}, {3,4}, {-4,3}, {-3,-4}, {4,-3}}) {
        const int scale = u == 1 ? 1 : 5;
        const double length = std::sqrt(double(u*u + v*v));
        for (int step : {1,2,12}) {
            Stabilizer filter;
            double before = 0, after = 0, worst = 0;
            const auto error = [=](Sample p) {
                const double sideways = (v*(p.x-16000)-u*(p.y-16000))/length;
                return sideways*sideways;
            };
            Sample last{};
            for (int i = 0; i < 1000; ++i) {
                const int j = i%2 ? 2 : -2;
                const auto at = [=](int n) { return (16000*scale+n+scale/2)/scale; };
                last = {at(u*i*step+v*j),at(v*i*step-u*j),65535,true};
                InkEvent e{i ? Event::Move : Event::Begin, 13, last};
                CHECK(!filter.process(e,100));
                const auto p = e.sample;
                before += error(last);
                after += error(p);
                worst = std::max(worst,std::abs((u*(last.x-p.x)+v*(last.y-p.y))/length));
                if (step == 12) CHECK(same(p,last));
            }
            InkEvent up{Event::End, 13, {}};
            const auto end = filter.process(up,100);
            if (step == 12) CHECK(!end && before == after && worst == 0);
            else {
                CHECK(end && same(*end,last));
                after += error(*end);
                CHECK(after < before*.10 && worst <= 3.);
            }
        }
    }
}

void pressure_and_corners() {
    // A low-pressure first tap must not wait for a second packet.
    Stabilizer path;
    const Sample tap{0,32767,1,true};
    InkEvent down{Event::Begin, 23, tap};
    CHECK(!path.process(down,100) && same(down.sample,tap));
    InkEvent up{Event::End, 23, {}};
    CHECK(!path.process(up,100));

    for (int step : {1,2,4,6,8,24}) {
        for (int sign : {-1,1}) {
            const Sample corner{300,300,52991,true};
            Sample last{};
            for (int i = 0; i <= 8; ++i) {
                auto p = corner;
                p.x += (i-8)*step*sign;
                InkEvent move{i ? Event::Move : Event::Begin, 23, p};
                CHECK(!path.process(move,100));
                last = move.sample;
            }
            InkEvent turn{Event::Move, 23, {300,300+step,13,true}};
            const auto vertex = path.process(turn,100);
            CHECK(same(vertex.value_or(last),corner));
            CHECK(turn.sample.x == 300 && turn.sample.y == 300+step && turn.sample.pressure == 13);
            CHECK(!path.process(up,100));
        }
    }
    // There may only be one incoming edge before an intentional corner.
    for (int step : {4,6,8,12}) {
        InkEvent start{Event::Begin, 23, {200,200,450,true}};
        InkEvent middle{Event::Move, 23, {200-step,200,34567,true}};
        InkEvent turn{Event::Move, 23, {200-step,200-step,65000,true}};
        const auto vertex = middle.sample, tip = turn.sample;
        CHECK(!path.process(start,100) && !path.process(middle,100));
        CHECK(same(path.process(turn,100).value_or(middle.sample),vertex));
        CHECK(same(turn.sample,tip) && !path.process(up,100));
    }
    // Fast exit after only a tiny lead-in, then a deliberate retrace.
    for (bool back : {false,true}) {
        InkEvent start{Event::Begin, 23, {200,200,20,true}};
        InkEvent middle{Event::Move, 23, {back ? 206 : 202,200,50200,true}};
        InkEvent turn{Event::Move, 23, {back ? 200 : 202,back ? 200 : 212,100,true}};
        const auto vertex = middle.sample, tip = turn.sample;
        CHECK(!path.process(start,100) && !path.process(middle,100));
        const auto restored = path.process(turn,100);
        CHECK(restored && same(*restored,vertex) && same(turn.sample,tip));
        CHECK(!path.process(up,100));
    }
    CHECK(!path.process(down,100));
    InkEvent move{Event::Move, 23, {2,32765,1000,true}};
    CHECK(!path.process(move,100) && move.sample.x != 2);
    for (unsigned pressure : {1u, 1024u, 65535u, 5u}) {
        InkEvent held{Event::Move, 23, {2,32765,std::uint16_t(pressure),true}};
        CHECK(!path.process(held,100));
        CHECK(held.sample.x == move.sample.x && held.sample.y == move.sample.y);
        CHECK(held.sample.pressure == pressure);
    }
    CHECK(same(path.process(up,100).value(), {2,32765,5,true}));
    CHECK(!path.process(up,100)); // No duplicate tail.

    // Long streams use the same fixed state. Alternate document extremes.
    for (int i = 0; i < 100000; ++i) {
        const int edge = i%2 ? 32767 : 0;
        const Sample raw{edge,edge,65535,true};
        InkEvent e{i ? Event::Move : Event::Begin, 42, raw};
        CHECK(!path.process(e,100) && same(e.sample,raw));
    }
    InkEvent cancel{Event::Cancel, 42, {}};
    CHECK(!path.process(cancel,100));
}

struct Sheet {
    Session session{17,320,128,{screen}};
    Workspace ui{session};
    const core::Document& doc = session.document();
    const Canvas& ink = doc.layers().canvas(1);
    explicit Sheet(int value = 100) {
        CHECK(ui.activate(Actual).verdict == Verdict::Ready && ui.zoom() == 1.);
        CHECK(ui.command(gui::Size2).verdict == Verdict::Ready);
        CHECK(ui.set_stabilization(doc.target(), value) == Verdict::Ready);
        (void)ui.paint();
    }
    Result send(A a, int u, int v, std::optional<unsigned> pressure = 1024, unsigned owner = 11,
                input::PacketStamp stamp = {}) {
        const auto p = ui.layout().paper;
        return ui.pointer({S::Pen,owner,a,p.x+u,p.y+v,true,a==A::Down || a==A::Update,
                           pressure,true,stamp});
    }
    std::vector<std::uint16_t> pixels() const {
        std::vector<std::uint16_t> result;
        for (int j = 0; j < 128; ++j) for (int i = 0; i < 320; ++i)
            result.push_back(ink.alpha(i,j));
        return result;
    }
};

void controls() {
    Sheet s(0);
    auto& ui = s.ui;
    const auto t = s.doc.target();
    CHECK(ui.stabilization() == 0 && ui.find(Stabilization)->value == 0);
    const auto track = ui.find(Stabilization)->track;
    const auto epoch = ui.epoch();
    CHECK(ui.route({E::Down,x(track),y(track),41}).event.consumed);
    CHECK(ui.set_stabilization(t,20) == Verdict::Busy);
    ui.route({E::Move,INT_MAX,y(track),41});
    CHECK(ui.find(Stabilization)->value == 100 && ui.stabilization() == 0);
    ui.route({E::Up,end(track)-1,y(track),42});
    CHECK(ui.captured() && ui.stabilization() == 0);
    ui.route({E::Cancel,0,0,41});
    CHECK(!ui.captured() && ui.find(Stabilization)->value == 0);
    CHECK(ui.activate(Stabilization,epoch).verdict == Verdict::Stale);
    reach(ui,Stabilization);
    ui.key({Key::End});
    ui.key({Key::Left,false,true});
    CHECK(ui.stabilization() == 0 && ui.find(Stabilization)->value == 95);
    ui.key({Key::Escape});
    CHECK(ui.find(Stabilization)->value == 0);
    ui.key({Key::Right});
    CHECK(ui.key({Key::Enter}).event.invoke == Stabilization && ui.stabilization() == 1);
    ui.key({Key::Home});
    ui.key({Key::Enter});
    CHECK(ui.stabilization() == 0);
    for (int value = 0; value <= 100; ++value) {
        const int u = track.x + ((track.width-1)*value + 50)/100;
        ui.route({E::Down,u,y(track),41});
        CHECK(ui.stabilization() == std::max(0,value-1));
        CHECK(ui.route({E::Up,u,y(track),41}).event.invoke == Stabilization);
        CHECK(ui.stabilization() == value && ui.find(Stabilization)->value == value);
    }
    for (int value : {INT_MIN,-1,101,INT_MAX})
        CHECK(ui.set_stabilization(t,value) == Verdict::Invalid);
    CHECK(ui.set_stabilization({},50) == Verdict::Invalid);
    CHECK(ui.set_stabilization({17,t.revision+1,1},50) == Verdict::Stale);
    CHECK(ui.stabilization() == 100 && !ui.unsaved() && t == s.doc.target());
    click(ui,FoldBrush);
    CHECK(!ui.find(Stabilization) && ui.set_stabilization(t,72) == Verdict::Ready);
    click(ui,FoldBrush);
    CHECK(ui.find(Stabilization)->value == 72);
    s.send(A::Down,5,5,0);
    CHECK(ui.inking() && !s.doc.drawing() && ui.set_stabilization(t,0) == Verdict::Busy);
    s.send(A::Update,10,10,1);
    CHECK(ui.set_stabilization(t,0) == Verdict::Busy && s.ink.alpha(10,10) == 64);
    CHECK(s.send(A::Up,250,95).committed && !s.ink.alpha(250,95));
    CHECK(ui.command(gui::Undo).committed && s.doc.redo_depth() == 1);
    CHECK(ui.set_stabilization(s.doc.target(),0) == Verdict::Ready);
    CHECK(ui.command(gui::Redo).committed && s.ink.alpha(10,10) == 64);
    // A caller with the new target must not silently refresh away an
    // external edit the displayed workbench has yet to observe.
    CHECK(s.session.create_layer(s.doc.target()) == Verdict::Ready);
    CHECK(ui.set_stabilization(s.doc.target(),30) == Verdict::Stale);
    CHECK(ui.stabilization() == 0 && ui.set_stabilization(s.doc.target(),30) == Verdict::Ready);
}

void calibrated_tips() {
    Sheet s;
    CHECK(s.ui.calibrate({{120,320,840}}));
    click(s.ui,Tone+5);
    CHECK(s.ui.density() == 50);
    s.send(A::Down,50,80,320);
    CHECK(s.ink.alpha(50,80) == 16384); // 320 -> 512 -> 32768, then 50% density
    s.send(A::Update,52,80,120);
    CHECK(!s.ui.calibrate({}));
    s.send(A::Update,52,80,840);
    CHECK(s.send(A::Up,120,91,1024).committed);
    CHECK(s.ink.alpha(52,80) == ((922u*65535+512)/1024)/2 && !s.ink.alpha(120,91));
    click(s.ui,Pressure);
    CHECK(!s.ui.pressure_enabled());
    s.send(A::Down,50,90,1);
    s.send(A::Update,52,90,1);
    s.send(A::Update,80,90,0);
    s.send(A::Update,120,90,1);
    CHECK(s.send(A::Up,120,90).committed);
    CHECK(s.ink.alpha(52,90) == 32767 && s.ink.alpha(120,90) == 32767);
    CHECK(!s.ink.alpha(80,90));
}

void gaps_and_history() {
    Sheet s;
    const auto target = s.doc.target();
    s.send(A::Down,2,7,0);
    s.send(A::Update,4,7,{});
    CHECK(!s.doc.drawing() && !s.ink.tile_count());
    for (int j = 0; j < 4; ++j) {
        const int start = 20 + j*70;
        s.send(A::Update,start,30,1);
        CHECK(s.ink.alpha(start,30) == 64);
        s.send(A::Update,start+2,30,512);
        s.send(A::Update,start+4,30,1024);
        CHECK(s.ink.alpha(start+4,30) < 65535);
        if (j == 0) s.send(A::Update,start+32,75,0);
        if (j == 1) s.send(A::Update,start+32,75,{});
        if (j == 2) s.send(A::Update,320,30,1024);
        if (j == 3) CHECK(s.send(A::Up,300,100).committed);
        CHECK(s.ink.alpha(start+4,30) == 65535);
        CHECK(!s.ink.alpha(start+32,75));
        if (j < 3) {
            CHECK(s.doc.drawing() && s.doc.target() == target && !s.doc.undo_depth());
            CHECK(s.send(A::Update,start+44,30,0).damage.empty());
        }
    }
    CHECK(!s.ink.alpha(300,100) && !s.ink.alpha(319,30));
    for (int i = 0; i < 3; ++i)
        for (int k = 6; k < 69; ++k) CHECK(!s.ink.alpha(20+i*70+k,30));
    const auto inked = s.pixels();
    CHECK(s.doc.undo_depth() == 1 && s.doc.target().revision == target.revision+1);
    CHECK(s.ui.command(gui::Undo).committed && !s.ink.tile_count());
    CHECK(s.ui.set_stabilization(s.doc.target(),0) == Verdict::Ready);
    CHECK(s.ui.command(gui::Redo).committed && s.pixels() == inked);
}

void cancellation() {
    Sheet s;
    const auto initial = s.doc.target();
    for (int i = 0; i < 6; ++i) {
        s.send(A::Down,24,60);
        s.send(A::Update,26,60);
        s.send(A::Update,55,60,{});
        s.send(A::Update,102,80);
        s.send(A::Update,104,80);
        s.send(A::Update,110,80,1024,19);
        s.send(A::Cancel,28,60,0,19);
        s.ui.capture_lost(19);
        CHECK(s.doc.drawing() && !s.ink.alpha(110,80));
        if (i == 0) s.send(A::Cancel,160,60);
        if (i == 1) s.ui.key({Key::Escape});
        if (i == 2) s.ui.focus_lost();
        if (i == 3) s.ui.capture_lost(11);
        if (i == 4) s.ui.pointer({S::Pen,11,A::Update,0,0,false,true,1024,true});
        if (i == 5) s.send(A::Disconnect,160,60,0,19);
        CHECK(!s.ui.captured() && !s.doc.drawing() && !s.ink.tile_count());
        CHECK(s.doc.target() == initial && !s.doc.undo_depth() && !s.ui.unsaved());
    }
    // An accepted stream ignores other owners, old packets, and other sources
    // even when they report the very same numeric pointer.
    s.send(A::Down,30,20,1024,42,{1,1,1});
    s.send(A::Update,32,20,1024,42,{1,1,3});
    s.send(A::Update,96,20,1024,42,{1,1,2});
    s.send(A::Up,97,20,1024,42,{1,2,4});
    const auto r = s.ui.layout().paper;
    s.ui.pointer({S::Mouse,42,A::Update,r.x+98,r.y+20,true,true});
    s.ui.pointer({S::PromotedMouse,42,A::Update,r.x+99,r.y+20,true,true});
    CHECK(s.doc.drawing() && !s.ink.alpha(95,20));
    s.send(A::Disconnect,0,0,0,999,{1,0,0});
    CHECK(!s.ink.tile_count() && !s.ui.captured());
    s.send(A::Down,250,3,512,55,{2,1,1});
    s.ui.end_ink();
    CHECK(s.ink.alpha(250,3) == 32768 && !s.ink.alpha(248,3));
    CHECK(s.doc.undo_depth() == 1 && !s.ink.alpha(32,20));

    // If the Session was independently released and reacquired, a late
    // endpoint must neither append to nor release the new owner's edit.
    s.send(A::Down,50,95,1024,55,{2,2,1});
    s.send(A::Update,52,95,1024,55,{2,2,2});
    CHECK(s.ui.inking() && s.doc.drawing() && s.ink.alpha(52,95) < 65535);
    CHECK(s.session.capture_lost().has_value());
    const InkEvent other{Event::Begin,98,{200,95,65535,true}};
    CHECK(s.session.mapped_ink(other,{1}).verdict == Verdict::Ready);
    CHECK(s.send(A::Up,54,95,0,55,{2,2,3}).verdict != Verdict::Ready);
    CHECK(!s.ui.inking() && s.doc.drawing() && s.session.workspace().owner() == 98);
    CHECK(!s.ink.alpha(52,95) && !s.ink.alpha(110,95) && s.ink.alpha(200,95) == 65535);
    CHECK(s.session.capture_lost().has_value() && s.ui.idle());
    CHECK(!s.ink.alpha(200,95) && s.doc.undo_depth() == 1);
}

void actual_ink() {
    Sheet raw(0), smooth;
    Retained display(smooth.ui.layout().client);
    display.apply(smooth.ui.paint(true));
    const auto start = smooth.ui.counters();
    Canvas reference(320,128);
    Stroke direct(reference,{1});
    for (int i = 0; i <= 120; ++i) {
        const int u = 20+i*2, v = 60+(i%2 ? 2 : -2);
        const auto a = i ? A::Update : A::Down;
        const unsigned force = 240u+unsigned(i)*6;
        const auto pressure = std::uint16_t((force*65535+512)/1024);
        direct.append({u,v,pressure,true});
        raw.send(a,u,v,force);
        smooth.send(a,u,v,force);
        const auto frame = smooth.ui.paint();
        CHECK(frame.background.empty() && frame.foreground.empty() && frame.images.size() <= 1);
        if (!frame.images.empty()) CHECK(area(frame.images.front().bounds) < 64);
        display.apply(frame);
        if (i == 0) CHECK(smooth.ink.alpha(u,v) == pressure);
        if (i == 60) CHECK(smooth.doc.drawing() && smooth.ink.alpha(u-2,60) > 0);
    }
    CHECK(raw.send(A::Up,299,80).committed);
    const auto result = smooth.send(A::Up,299,80);
    CHECK(result.committed && !result.damage.empty());
    display.apply(smooth.ui.paint());
    CHECK(smooth.ink.alpha(260,58) == std::uint16_t((960u*65535+512)/1024));
    CHECK(!smooth.ink.alpha(299,80));
    int raw_peaks = 0, smooth_peaks = 0;
    for (int j = 0; j < 128; ++j) for (int i = 0; i < 320; ++i) {
        CHECK(raw.ink.alpha(i,j) == reference.alpha(i,j));
        if (i > 40 && i < 240 && std::abs(j-60) >= 2) {
            raw_peaks += raw.ink.alpha(i,j) > 0;
            smooth_peaks += smooth.ink.alpha(i,j) > 0;
        }
    }
    CHECK(raw_peaks > 90 && smooth_peaks * 10 < raw_peaks);
    const auto end = smooth.ui.counters();
    CHECK(end.ink_packets-start.ink_packets == 122);
    CHECK(end.builds == start.builds && end.thumbnails == start.thumbnails);
    CHECK(end.measurements == start.measurements && end.ui_pixels == start.ui_pixels);
    CHECK(end.full_frames == start.full_frames && end.brush_strips == start.brush_strips);
    display.compare(smooth.ui);
    CHECK(smooth.ui.idle());
    display.verify(smooth.ui);
    // The second segment turns back at high speed. No diagonal shortcut.
    smooth.send(A::Down,20,90);
    for (int i = 1; i <= 12; ++i) smooth.send(A::Update,20+12*i,90);
    smooth.send(A::Update,164,106);
    smooth.send(A::Update,140,106);
    CHECK(smooth.ink.alpha(164,90) == 65535 && smooth.ink.alpha(164,106) == 65535);
    CHECK(!smooth.ink.alpha(159,95) && !smooth.ink.alpha(159,101));
    CHECK(smooth.send(A::Up,200,126).committed);
}
} // namespace

void stabilization_tests() {
    motion();
    oblique_motion();
    pressure_and_corners();
    controls();
    calibrated_tips();
    gaps_and_history();
    cancellation();
    actual_ink();
}
} // namespace slopigment::studio::workbench::tests

int main() {
    try { slopigment::studio::workbench::tests::stabilization_tests(); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
