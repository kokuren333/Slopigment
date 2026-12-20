// SPDX-License-Identifier: Apache-2.0
#include "modules/core/module.hpp"
#include "modules/rendering/module.hpp"
#include <algorithm>
#include <array>
#include <bitset>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr int width = 640, height = 360, tile = 32, columns = 20, rows = 12;
constexpr auto period = 33333us;
constexpr std::size_t max_queue = 32;
using Id = std::uint64_t;
struct Point { Sample sample; std::chrono::milliseconds time; };
struct StrokeJob { Id id; int radius; std::vector<Point> points; };
struct Command { Id id{}; std::optional<StrokeJob> stroke; };
struct Patch { Bounds box; std::vector<std::uint16_t> pixels; };
struct Frame {
    Id seq{}, revision{}, stroke_id{};
    bool drawing{};
    std::array<std::optional<Patch>, columns * rows> tiles;
};
struct Input {
    std::mutex lock;
    std::condition_variable cv;
    std::deque<Command> queue;
    bool closed{};
};
struct Output {
    std::mutex lock;
    std::condition_variable cv;
    Frame pending;
    bool ready{}, closed{};
};

// Keep stdout exclusively for patches. One writer; partial pipe writes never
// cause the drawing thread to skip or stall pen events.
bool write_frame(const Frame& frame) {
    std::cout << "{\"frame_seq\":" << frame.seq << ",\"revision\":" << frame.revision
              << ",\"stroke_id\":" << frame.stroke_id << ",\"drawing\":"
              << (frame.drawing ? "true" : "false") << ",\"regions\":[";
    bool first = true;
    for (const auto& slot : frame.tiles) if (slot) {
        const auto& p = *slot;
        if (!first) std::cout << ',';
        first = false;
        std::cout << "{\"x\":" << p.box.left << ",\"y\":" << p.box.top << ",\"w\":"
                  << p.box.right - p.box.left << ",\"h\":" << p.box.bottom - p.box.top
                  << ",\"gray16\":[";
        for (std::size_t n = 0; n < p.pixels.size(); ++n) {
            if (n) std::cout << ',';
            std::cout << p.pixels[n];
        }
        std::cout << "]}";
    }
    std::cout << "]}\n" << std::flush;
    return static_cast<bool>(std::cout);
}

void write_frames(Output& out) {
    for (;;) {
        Frame next;
        {
            std::unique_lock guard(out.lock);
            out.cv.wait(guard, [&] { return out.ready || out.closed; });
            if (!out.ready) return;
            next = std::move(out.pending);
            out.pending = {};
            out.ready = false;
        }
        if (!write_frame(next)) return;
    }
}

struct Active { StrokeJob job; Target target; Clock::time_point start; std::size_t offset{}; };
void run(Input& in, Output& out) {
    core::Document doc(1, width, height);
    const Bounds canvas{0, 0, width, height};
    std::deque<StrokeJob> jobs;
    std::optional<Active> active;
    std::bitset<columns * rows> dirty;
    bool state_changed = false;
    auto next_frame = Clock::now();
    Id frame_seq = 0, last_id = 0;

    const auto mark = [&](Bounds b) {
        b = {std::max(0, b.left), std::max(0, b.top), std::min(width, b.right), std::min(height, b.bottom)};
        if (b.empty()) return;
        for (int y = b.top / tile; y <= (b.bottom - 1) / tile; ++y)
            for (int x = b.left / tile; x <= (b.right - 1) / tile; ++x)
                dirty.set(y * columns + x);
    };
    const auto emit = [&] {
        if (dirty.none() && !state_changed) return;
        Frame local;
        local.seq = ++frame_seq;
        local.revision = doc.target().revision;
        local.stroke_id = last_id;
        local.drawing = doc.drawing();
        for (int i = 0; i < columns * rows; ++i) if (dirty.test(i)) {
            const int x = (i % columns) * tile, y = (i / columns) * tile;
            Bounds b{x, y, std::min(x + tile, width), std::min(y + tile, height)};
            const auto w = std::size_t(b.right - b.left), h = std::size_t(b.bottom - b.top);
            Patch p{b, std::vector<std::uint16_t>(w * h)};
            (void)rendering::render(doc.layers(), {b, p.pixels, w}, b, canvas);
            local.tiles[i] = std::move(p);
        }
        // A waiting output slot is also a one-frame coalescer. Keep any tile
        // the newest frame did not overwrite, including a Cancel restore.
        {
            std::lock_guard guard(out.lock);
            for (std::size_t i = 0; i < local.tiles.size(); ++i)
                if (local.tiles[i]) out.pending.tiles[i] = std::move(local.tiles[i]);
            out.pending.seq = local.seq;
            out.pending.revision = local.revision;
            out.pending.stroke_id = local.stroke_id;
            out.pending.drawing = local.drawing;
            out.ready = true;
        }
        out.cv.notify_one();
        dirty.reset();
        state_changed = false;
    };

    for (;;) {
        std::deque<Command> commands;
        bool input_closed;
        {
            std::lock_guard guard(in.lock);
            commands.swap(in.queue);
            input_closed = in.closed;
        }
        for (auto& cmd : commands) {
            if (cmd.stroke) {
                if (jobs.size() >= max_queue) {
                    std::cerr << "stroke " << cmd.id << ": pending queue full; rejected\n";
                } else if ((active && active->job.id == cmd.id) || std::any_of(jobs.begin(), jobs.end(),
                           [&](const auto& job) { return job.id == cmd.id; })) {
                    std::cerr << "stroke " << cmd.id << ": duplicate pending id; rejected\n";
                } else jobs.push_back(std::move(*cmd.stroke));
            } else {
                std::erase_if(jobs, [&](const auto& job) { return job.id == cmd.id; });
                if (active && active->job.id == cmd.id) {
                    last_id = cmd.id;
                    if (doc.drawing()) mark(doc.ink(active->target, {Event::Cancel, 1, {}}).damage);
                    active.reset();
                    state_changed = true;
                }
            }
        }

        const auto now = Clock::now();
        if (!active && !jobs.empty()) {
            active.emplace(Active{std::move(jobs.front()), doc.target(), now});
            jobs.pop_front();
        }
        while (active && active->start + active->job.points[active->offset].time <= now) {
            auto& current = *active;
            auto idx = current.offset++;
            last_id = current.job.id;
            const bool first = idx == 0, final = current.offset == current.job.points.size();
            const Event event = first ? Event::Begin : final ? Event::End : Event::Move;
            auto result = doc.ink(current.target, {event, 1, current.job.points[idx].sample},
                                  Brush{current.job.radius});
            mark(result.damage);
            if (result.verdict != Verdict::Ready) {
                if (doc.drawing()) mark(doc.ink(current.target, {Event::Cancel, 1, {}}).damage);
                std::cerr << "stroke " << current.job.id << ": core rejected event\n";
                active.reset(); state_changed = true;
            } else if (final) {
                if (first) mark(doc.ink(current.target, {Event::End, 1, {}}).damage);
                active.reset(); state_changed = true;
            } else if (first) state_changed = true;
        }
        if (now >= next_frame) {
            emit();
            next_frame = now + period;
        }
        if (input_closed && !active && jobs.empty()) { emit(); break; }
        auto next = (dirty.any() || state_changed) ? next_frame : Clock::time_point::max();
        if (!active && !jobs.empty()) next = now;
        if (active) next = std::min(next, active->start + active->job.points[active->offset].time);
        std::unique_lock guard(in.lock);
        const auto changed = [&] { return !in.queue.empty() || in.closed != input_closed; };
        if (next == Clock::time_point::max()) in.cv.wait(guard, changed);
        else in.cv.wait_until(guard, next, changed);
    }
}

std::optional<Command> decode(const std::string& line) {
    std::istringstream src(line);
    char kind;
    Id id;
    if (!(src >> kind >> id) || id > 9007199254740991ULL) return {};
    if (kind == 'c') {
        std::string trailing;
        if (src >> trailing) return {};
        return Command{id, {}};
    }
    int radius, count;
    if (kind != 's' || !(src >> radius >> count) || radius < 1 || radius > 64 ||
        count < 1 || count > 4096) return {};
    StrokeJob s{id, radius, {}};
    s.points.reserve(count);
    int last = 0;
    for (int i = 0; i < count; ++i) {
        int x, y, pressure, ms;
        if (!(src >> x >> y >> pressure >> ms) || x < 0 || x >= width || y < 0 || y >= height ||
            pressure < 0 || pressure > 65535 || ms < last || ms > 120000) return {};
        s.points.push_back({{x, y, static_cast<std::uint16_t>(pressure), true}, std::chrono::milliseconds(ms)});
        last = ms;
    }
    std::string trailing;
    if (src >> trailing) return {};
    return Command{id, std::move(s)};
}
}

int main() {
    std::ios::sync_with_stdio(false);
    Input in;
    Output out;
    int outcome = 0;
    std::thread writer(write_frames, std::ref(out));
    std::thread producer([&] {
        try { run(in, out); }
        catch (const std::exception& e) { std::cerr << "adapter: " << e.what() << '\n'; outcome = 1; }
        {
            std::lock_guard guard(out.lock);
            out.closed = true;
        }
        out.cv.notify_one();
    });
    // Python validates the JSON wire. Bound internal lines too if directly invoked.
    std::string line;
    line.reserve(1024);
    bool over = false;
    const auto enqueue = [&] {
        if (over) { std::cerr << "adapter: internal request too long\n"; return; }
        if (line.empty()) return;
        auto cmd = decode(line);
        if (!cmd) { std::cerr << "adapter: invalid internal request\n"; return; }
        {
            std::lock_guard guard(in.lock);
            if (in.queue.size() >= max_queue) { std::cerr << "adapter: input queue full; request rejected\n"; return; }
            in.queue.push_back(std::move(*cmd));
        }
        in.cv.notify_one();
    };
    char c;
    while (std::cin.get(c)) {
        if (c == '\n') { enqueue(); line.clear(); over = false; }
        else if (line.size() < 131072) line.push_back(c);
        else over = true;
    }
    enqueue();
    {
        std::lock_guard guard(in.lock);
        in.closed = true;
    }
    in.cv.notify_one();
    producer.join();
    writer.join();
    return outcome;
}
