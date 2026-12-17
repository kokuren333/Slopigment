// SPDX-License-Identifier: Apache-2.0
#include "modules/recording/module.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::recording;

constexpr Settings document{7, 11, 2, 3};
constexpr Settings screen{8, 12, 2, 4};
constexpr Sample point{3, 5, 42000, true};
constexpr std::array<std::uint32_t, 4> pixels{1, 2, 3, 4};

Command stroke(std::uint64_t revision) {
    return {{document.source, revision, 2}, Origin::Human, Action::Stroke, {}, {&point, 1}};
}

Frame frame() { return {screen.source, 2, 2, pixels}; }

void lifecycle() {
    CommandQueue commands;
    FrameQueue frames;
    CHECK(commands.status() == Status{} && frames.status() == Status{});
    CHECK(commands.push(5, stroke(0)) == Push::Inactive);
    CHECK(frames.push(5, frame()) == Push::Inactive);
    CHECK(!frames.pop() && !frames.stop(5) && !frames.fail_output(5));
    CHECK(commands.start(10, document));
    CHECK(commands.push(11, stroke(0)) == Push::Stored);
    auto saved = commands.status();
    CHECK(!commands.start(15, screen));
    CHECK(frames.start(20, screen));
    CHECK(frames.push(21, frame()) == Push::Stored);
    CHECK(frames.stop(26) && !frames.stop(30));
    CHECK(frames.push(31, frame()) == Push::Inactive);
    CHECK(!frames.start(32, screen));
    CHECK(frames.status().elapsed_us() == 6 && frames.front()->elapsed_us == 1);
    CHECK(commands.status() == saved);
    CHECK(commands.push(34, stroke(1)) == Push::Stored);
    CHECK(commands.stop(35) && !commands.start(36, document));
    saved = commands.status();
    CHECK(frames.pop() && !frames.pop());
    CHECK(frames.start(37, screen));
    CHECK(frames.push(37, frame()) == Push::Stored);
    CHECK(frames.front(0)->sequence == 1 && frames.status().consumed == 0);
    CHECK(commands.status() == saved && saved.settings == document);
    CHECK(commands.front()->elapsed_us == 1 && commands.pop());
    CHECK(commands.front()->elapsed_us == 24 && commands.pop());
    CHECK(commands.start(40, document));
    CHECK(commands.status().pending == 0 && !commands.front());
    CHECK(frames.push(41, frame()) == Push::Stored);
    CHECK(frames.status().settings == screen && frames.status().pending == 2);
}

void overflow() {
    CommandQueue commands;
    FrameQueue frames;
    CHECK(commands.start(10, document) && frames.start(20, screen));
    for (std::uint32_t i = 1; i <= 4; ++i) {
        std::array<std::uint32_t, 4> buffer{i, i + 1, i + 2, i + 3};
        const auto expected = i <= 2 ? Push::Stored : i == 3 ? Push::Failed : Push::Inactive;
        CHECK(commands.push(20 + i, stroke(i)) == expected);
        CHECK(frames.push(20 + i * i, {screen.source, 2, 2, buffer}) ==
              (i <= 2 ? Push::Stored : Push::ReplacedOldest));
        buffer.fill(0);
    }
    const auto c = commands.status();
    CHECK(c.state == State::Failed && c.failure == Failure::CommandOverflow);
    CHECK(c.pending == 2 && c.accepted == 2 && c.dropped == 1);
    CHECK(c.first_dropped == 3 && c.last_dropped == 3 && c.elapsed_us() == 13);
    CHECK(!commands.stop(50) && !commands.fail_output(50) && !commands.start(50, document));
    CHECK(commands.status() == c);
    const auto f = frames.status();
    CHECK(f.state == State::Running && f.failure == Failure::None);
    CHECK(f.pending == 2 && f.accepted == 4 && f.dropped == 2);
    CHECK(f.first_dropped == 1 && f.last_dropped == 2 && f.payload_bytes == 32);
    for (std::uint32_t i = 1; i <= 2; ++i) {
        CHECK(commands.front()->sequence == i && commands.front()->item.target.revision == i);
        CHECK(commands.pop());
        const auto* entry = frames.front();
        CHECK(entry->sequence == i + 2 && entry->elapsed_us == (i + 2) * (i + 2));
        CHECK(entry->item.width == 2 && entry->item.height == 2);
        for (std::size_t j = 0; j < 4; ++j) CHECK(entry->item.pixels[j] == i + 2 + j);
        CHECK(frames.pop());
    }
    CHECK(!commands.front() && !frames.front() && frames.status().payload_bytes == 0);
    CHECK(commands.start(1, document));
    CHECK(commands.status().dropped == 0 && commands.status().failure == Failure::None);
    CHECK(commands.push(1, stroke(4)) == Push::Stored && commands.front()->sequence == 1);
}

constexpr int width = 43, height = 11;
void equal_pixels(const Canvas& a, const Canvas& b) {
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) CHECK(a.alpha(x, y) == b.alpha(x, y));
}

void replay() {
    Canvas paper(width, height);
    paper.dab({3, 5, 12000, true}, 1);
    const auto original = paper;
    const Brush pen{2, 1, false}, eraser{3, 1, true};
    std::array<Sample, 3> ink{point, Sample{17, 5, 0, true}, Sample{37, 5, 48000, true}};
    std::array<Sample, 2> erase{Sample{2, 5, 65535, true}, Sample{5, 5, 65535, true}};
    auto painted = paper;
    draw_stroke(painted, pen, ink);
    auto erased = painted;
    draw_stroke(erased, eraser, erase);
    CHECK(painted.alpha(3, 5) > paper.alpha(3, 5) && !erased.alpha(3, 5));
    auto connected = paper;
    draw_stroke(connected, pen, std::array{ink.front(), ink.back()});
    CHECK(connected.alpha(17, 5) && !painted.alpha(17, 5));
    auto alternative = paper;
    alternative.dab({10, 9, 65535, true}, 1);

    // Start after two edits and one undo. A cancelled attempt preserves the old redo.
    CommandQueue commands;
    const std::array<Command, 7> input{{
        {{7, 3, 2}, Origin::Human, Action::Cancel, {}, {}, 3},
        {{7, 3, 2}, Origin::Human, Action::Redo, {}, {}, 2},
        {{7, 4, 2}, Origin::Human, Action::Undo, {}, {}, 2},
        {{7, 5, 2}, Origin::Human, Action::Stroke, pen, ink, 4},
        {{7, 6, 2}, Origin::Human, Action::Undo, {}, {}, 4},
        {{7, 7, 2}, Origin::Human, Action::Redo, {}, {}, 4},
        {{7, 8, 2}, Origin::Automation, Action::Stroke, eraser, erase, 5}
    }};
    CHECK(commands.start(100, {document.source, 21, input.size(), ink.size()}));
    constexpr std::array<Micros, 7> offsets{0, 0, 3, 4, 5, 9000000, 9000001};
    for (std::size_t i = 0; i < input.size(); ++i)
        CHECK(commands.push(100 + offsets[i], input[i]) == Push::Stored);
    ink.fill({});
    erase.fill({});

    // A synthetic destination fails with a complete image still waiting to be read.
    FrameQueue frames;
    std::array<std::uint32_t, width * height> buffer{};
    const auto index = [](int x, int y) { return static_cast<std::size_t>(y * width + x); };
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) buffer[index(x, y)] = paper.alpha(x, y);
    CHECK(frames.start(200, {screen.source, 22, 1, buffer.size()}));
    CHECK(frames.push(201, {screen.source, width, height, buffer}) == Push::Stored);
    CHECK(frames.fail_output(202) && frames.status().dropped == 0);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto i = index(x, y);
            CHECK(buffer[i] == original.alpha(x, y) && frames.front()->item.pixels[i] == buffer[i]);
        }
    }
    CHECK(frames.pop());
    CHECK(commands.stop(100 + offsets.back() + 4));
    CHECK(commands.status().payload_bytes == 5 * sizeof(Sample));
    struct Expected { const Canvas* image; std::uint64_t revision; std::size_t undo, redo; };
    const std::array<Expected, 7> expected{{
        {&paper, 3, 1, 1}, {&alternative, 4, 2, 0}, {&paper, 5, 1, 1},
        {&painted, 6, 2, 0}, {&paper, 7, 1, 1}, {&painted, 8, 2, 0}, {&erased, 9, 3, 0}
    }};
    struct Snapshot { Canvas image; std::uint64_t stroke_id; };
    std::vector<Snapshot> history{{Canvas(width, height), 0}, {paper, 1}, {alternative, 2}};
    std::size_t current = 1;
    std::uint64_t revision = 3;
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (offsets[i]) CHECK(!commands.front(offsets[i] - 1));
        const auto* entry = commands.front(offsets[i]);
        CHECK(entry && entry->sequence == i + 1 && entry->elapsed_us == offsets[i]);
        const auto& item = entry->item;
        CHECK(item.target == input[i].target && item.origin == input[i].origin);
        CHECK(item.target.revision == revision && item.stroke_id == input[i].stroke_id);
        CHECK(item.action == input[i].action && item.samples.size() == input[i].samples.size());
        switch (item.action) {
        case Action::Stroke:
            while (history.size() > current + 1) history.pop_back();
            history.push_back({history[current].image, item.stroke_id});
            draw_stroke(history[++current].image, item.brush, item.samples);
            break;
        case Action::Cancel: break;
        case Action::Undo:
            CHECK(current && history[current].stroke_id == item.stroke_id);
            --current;
            break;
        case Action::Redo:
            CHECK(current + 1 < history.size() && history[current + 1].stroke_id == item.stroke_id);
            ++current;
            break;
        }
        if (item.action != Action::Cancel) ++revision;
        CHECK(commands.pop());
        CHECK(revision == expected[i].revision && current == expected[i].undo);
        CHECK(history.size() - current - 1 == expected[i].redo);
        equal_pixels(history.at(current).image, *expected[i].image);
    }
    CHECK(!commands.front() && !commands.pop() && commands.status().payload_bytes == 0);
    CHECK(commands.status().consumed == input.size() && commands.status().elapsed_us() == offsets.back() + 4);
    equal_pixels(paper, original);
}

void failures() {
    CommandQueue commands;
    FrameQueue frames;
    CHECK(commands.start(4, document) && frames.start(6, screen));
    CHECK(commands.push(7, stroke(0)) == Push::Stored);
    CHECK(frames.push(8, frame()) == Push::Stored);
    const auto before = commands.status();
    CHECK(frames.fail_output(9) && !frames.fail_output(10));
    CHECK(frames.status().state == State::Failed && frames.status().failure == Failure::Output);
    CHECK(frames.status().dropped == 0 && frames.status().elapsed_us() == 3);
    CHECK(frames.push(12, frame()) == Push::Inactive && frames.front()->item.pixels[3] == 4);
    CHECK(commands.status() == before && commands.push(12, stroke(1)) == Push::Stored);
    CHECK(frames.pop() && frames.start(13, screen));
    CHECK(commands.stop(14) && commands.fail_output(15));
    CHECK(commands.status().failure == Failure::Output && commands.status().dropped == 0);
    CHECK(commands.status().last_us == 14 && commands.front()->item.samples[0].pressure == point.pressure);
    CHECK(frames.push(16, frame()) == Push::Stored && frames.pop());
    CHECK(commands.pop() && commands.pop() && commands.start(17, document));
    CHECK(frames.status().state == State::Running && frames.status().failure == Failure::None);
    CHECK(frames.stop(18) && frames.fail_output(20));
    CHECK(frames.status().failure == Failure::Output && frames.status().last_us == 18);
    CHECK(frames.status().consumed == 1 && frames.status().dropped == 0);
    CHECK(commands.push(21, stroke(2)) == Push::Stored);
}

void timing() {
    // A shared arrival order keeps ties distinguishable after separate drains.
    CommandQueue commands;
    FrameQueue frames;
    CHECK(commands.start(0, document) && frames.start(2000, {screen.source, 1, 3, 4}));
    CHECK(commands.push(5000, stroke(0), 1) == Push::Stored);
    CHECK(frames.push(5000, frame(), 2) == Push::Stored);
    CHECK(commands.push(5000, stroke(1), 3) == Push::Stored);
    CHECK(frames.push(4000, frame(), 4) == Push::Stored);
    CHECK(commands.stop(8000) && frames.push(9000, frame(), 5) == Push::Stored);
    CHECK(frames.stop(11000));
    CHECK(frames.status().elapsed_us() == 9000 && frames.status().regressions == 1);
    CHECK(commands.status().elapsed_us() == 8000 && commands.status().regressions == 0);
    for (auto order : {2u, 4u, 5u}) {
        const auto* entry = frames.front();
        CHECK(entry->source_order == order && entry->elapsed_us == (order == 5 ? 7000 : 3000));
        CHECK(entry->input_us == (order == 2 ? 5000 : order == 4 ? 4000 : 9000));
        CHECK(frames.pop());
    }
    for (auto order : {1u, 3u}) {
        CHECK(commands.front(5000)->source_order == order && !commands.front(4999));
        CHECK(commands.pop());
    }

    constexpr auto end = std::numeric_limits<Micros>::max();
    CHECK(frames.start(0, screen) && commands.start(end - 1, document));
    CHECK(commands.push(end, stroke(4)) == Push::Stored);
    CHECK(frames.push(2, frame()) == Push::Stored && frames.front()->elapsed_us == 2);
    CHECK(commands.push(0, stroke(5)) == Push::Stored && commands.stop(end));
    CHECK(commands.status().regressions == 1 && commands.status().elapsed_us() == 1);
    CHECK(commands.front()->sequence == 1 && commands.pop());
    CHECK(commands.front(1)->sequence == 2 && commands.front()->input_us == 0 && commands.pop());
    CHECK(commands.start(55, document) && commands.stop(54));
    CHECK(commands.status().regressions == 1 && commands.status().elapsed_us() == 0);
    CHECK(commands.status().last_input_us == 54 && commands.status().last_us == 55);
    CHECK(frames.pop() && frames.push(end, frame()) == Push::Stored && frames.stop(end));
    CHECK(!frames.front(end - 1) && frames.front(end)->elapsed_us == end);
    CHECK(frames.status().elapsed_us() == end && frames.status().regressions == 0);
}

void limits() {
    FrameQueue frames;
    constexpr auto largest = std::numeric_limits<std::size_t>::max();
    constexpr auto dimension = std::numeric_limits<std::uint32_t>::max();
    for (Settings invalid : {Settings{0, 2, 1, 1}, Settings{1, 0, 1, 1}, Settings{1, 2, 0, 1},
                             Settings{1, 2, 1, 0}, Settings{1, 2, largest, 1},
                             Settings{1, 2, 1, largest}, Settings{1, 2, 1, FrameQueue::max_bytes / 4}}) {
        CHECK(!frames.start(0, invalid) && frames.status().failure == Failure::InvalidSettings);
        CHECK(frames.status().reserved_bytes == 0 && !frames.front());
    }
    const auto reject_frame = [&](Frame item, Failure error) {
        CHECK(frames.start(0, {screen.source, 31, 1, 4}));
        CHECK(frames.push(0, frame()) == Push::Stored);
        CHECK(frames.push(1, item) == Push::Failed && frames.status().failure == error);
        CHECK(frames.status().dropped == 0 && frames.status().accepted == 1);
        CHECK(frames.front()->item.pixels[0] == 1 && frames.pop());
    };
    reject_frame({12, 2, 2, pixels}, Failure::WrongSource);
    reject_frame({8, 0, 2, {}}, Failure::InvalidItem);
    reject_frame({8, 1, 3, pixels}, Failure::InvalidItem);
    reject_frame({8, 2, 2, {}}, Failure::InvalidItem);
    reject_frame({8, dimension, dimension, {}}, Failure::TooLarge);
    CHECK(frames.start(0, {screen.source, 31, 1, 4}));
    CHECK(frames.push(0, frame()) == Push::Stored);
    auto shorter = frames.front()->item;
    shorter.pixels = shorter.pixels.subspan(1);
    shorter.width = 3;
    shorter.height = 1;
    CHECK(frames.push(1, shorter) == Push::ReplacedOldest);
    CHECK(frames.status().payload_bytes == 12 && frames.front()->item.pixels[2] == 4);

    CommandQueue commands;
    const auto reject_command = [&](Command item, Failure error) {
        CHECK(commands.start(3, document));
        CHECK(commands.push(3, item) == Push::Failed && commands.status().failure == error);
        CHECK(!commands.front() && commands.status().dropped == 0);
    };
    auto bad = stroke(0);
    bad.target.document = 9;
    reject_command(bad, Failure::WrongSource);
    bad = stroke(0);
    bad.target.layer = 0;
    reject_command(bad, Failure::InvalidItem);
    bad = stroke(0);
    bad.brush.spacing = 2;
    reject_command(bad, Failure::InvalidItem);
    bad = stroke(0);
    bad.origin = static_cast<Origin>(-1);
    reject_command(bad, Failure::InvalidItem);
    bad = stroke(0);
    bad.action = static_cast<Action>(-1);
    reject_command(bad, Failure::InvalidItem);
    bad = stroke(0);
    bad.action = Action::Cancel;
    reject_command(bad, Failure::InvalidItem);
    bad = stroke(0);
    bad.samples = {};
    reject_command(bad, Failure::InvalidItem);
    const std::array<Sample, 4> excess{};
    bad.samples = excess;
    reject_command(bad, Failure::TooLarge);
}

void sustained() {
    constexpr std::uint32_t count = 8192;
    for (const std::uint32_t slots : {1u, 3u, 8u}) {
        CommandQueue commands;
        FrameQueue frames;
        CHECK(commands.start(0, {document.source, 1, slots, 1}));
        CHECK(frames.start(0, {screen.source, 2, slots, 4}));
        std::uint32_t oldest = 1;
        std::uint32_t dropped = 0;
        for (std::uint32_t i = 1; i <= count; ++i) {
            const std::array<std::uint32_t, 4> data{i, i, i, i};
            const auto size = 1 + i % 4;
            const bool full = i - oldest == slots;
            const Frame next{screen.source, size, 1, {data.data(), size}};
            CHECK(frames.push(i * 5, next) == (full ? Push::ReplacedOldest : Push::Stored));
            if (full) { ++oldest; ++dropped; }
            const auto* first = frames.front();
            CHECK(first->sequence == oldest && first->elapsed_us == oldest * 5);
            CHECK(first->item.pixels.size() == 1 + oldest % 4 && first->item.pixels.back() == oldest);
            if (i % 3 == 0) { CHECK(frames.pop()); ++oldest; }
            const auto status = frames.status();
            std::size_t bytes = 0;
            for (auto n = oldest; n <= i; ++n) bytes += (1 + n % 4) * sizeof(std::uint32_t);
            CHECK(status.dropped == dropped && status.pending == i + 1 - oldest);
            CHECK(status.payload_bytes == bytes && status.reserved_bytes <= FrameQueue::max_bytes);
            CHECK(status.consumed + status.dropped + status.pending == status.accepted);
            CHECK(commands.push(i, stroke(i - 1)) == Push::Stored);
            CHECK(commands.front()->item.target.revision == i - 1 && commands.pop());
        }
        CHECK(frames.stop(count * 5) && commands.stop(count));
        while (const auto* entry = frames.front()) {
            CHECK(entry->sequence == oldest && entry->item.pixels[0] == oldest);
            CHECK(frames.pop());
            ++oldest;
        }
        CHECK(oldest == count + 1 && !frames.status().payload_bytes);
        CHECK(commands.status().consumed == count && !commands.status().dropped);
    }
}

// Decode fields independently of the writer, including unsigned high bytes.
std::uint64_t number(std::string_view data, std::size_t offset, std::size_t bytes = 8) {
    CHECK(offset <= data.size() && bytes <= data.size() - offset && bytes <= 8);
    std::uint64_t value = 0;
    for (std::size_t i = bytes; i; --i)
        value = value * 256 + static_cast<unsigned char>(data[offset + i - 1]);
    return value;
}

LayerModel drawing(int stage) {
    LayerModel image(73, 17);
    image.selected_canvas().dab({35, 5, 37000, true}, 4);
    image.set_opacity(1, 41000);
    image.delete_layer(image.create_layer());
    const auto hidden = image.create_layer();
    image.selected_canvas().dab({34, 5, 65535, true}, 3);
    image.set_visible(hidden, false);
    CHECK(image.create_layer() == 4);
    image.move_layer(4, 2);
    image.set_opacity(4, 61000);
    if (stage >= 1) image.selected_canvas().dab({3, 5, 18000, true}, 2);
    if (stage == 2) image.selected_canvas().dab({69, 8, 61000, true}, 3);
    return image;
}

void check_image(std::string_view record, const LayerModel& expected, LayerId layer) {
    const auto& canvas = expected.canvas(layer);
    CHECK(number(record, 8, 4) == static_cast<unsigned>(expected.width()));
    CHECK(number(record, 12, 4) == static_cast<unsigned>(expected.height()));
    std::size_t offset = 112;
    for (int y = 0; y < expected.height(); ++y) {
        for (int x = 0; x < expected.width(); ++x, offset += 4) {
            CHECK(number(record, offset, 2) == canvas.alpha(x, y));
            CHECK(number(record, offset + 2, 2) == expected.sample_gray(x, y));
        }
    }
    CHECK(offset == record.size());
}

void deterministic_replay() {
    const auto before = drawing(0), initial = drawing(1), future = drawing(2);
    const HistoryImage undo{101, 4, &before}, redo{102, 4, &future};
    const ReplaySeed seed{7, 3, &initial, {&undo, 1}, {&redo, 1}};
    const Brush pen{2, 1, false}, eraser{3, 1, true};
    std::array<Sample, 5> trail{point, Sample{12, 5, 28000, true}, Sample{19, 5, 0, true},
                                Sample{53, 5, 60000, true}, Sample{70, 5, 43000, true}};
    // A live pen supplies separate batches. Omitting its zero sample paints the gap.
    auto painted = drawing(1);
    Stroke live(painted.selected_canvas(), pen);
    live.append(std::span{trail}.first(2));
    live.append(std::span{trail}.subspan(2));
    live.finish();
    auto joined = drawing(1);
    draw_stroke(joined.selected_canvas(), pen, std::array{trail[1], trail[3]});
    CHECK(joined.canvas(4).alpha(35, 5) && !painted.canvas(4).alpha(35, 5));
    auto erased = drawing(1);
    erased.selected_canvas() = painted.canvas(4);
    draw_stroke(erased.selected_canvas(), eraser, {&point, 1});
    CHECK(erased.canvas(4).alpha(3, 5) < painted.canvas(4).alpha(3, 5));
    const std::array<Command, 8> actions{{
        {{7, 3, 4}, Origin::Human, Action::Cancel, {}, {}, 103},
        {{7, 3, 4}, Origin::Human, Action::Redo, {}, {}, 102},
        {{7, 4, 4}, Origin::Human, Action::Undo, {}, {}, 102},
        {{7, 5, 4}, Origin::Assistant, Action::Stroke, pen, trail, 104},
        {{7, 6, 4}, Origin::Human, Action::Undo, {}, {}, 104},
        {{7, 7, 4}, Origin::Automation, Action::Redo, {}, {}, 104},
        {{7, 8, 4}, Origin::Human, Action::Stroke, eraser, {&point, 1}, 105},
        {{7, 9, 4}, Origin::Human, Action::Undo, {}, {}, 105}
    }};
    const std::array<const LayerModel*, 8> images{
        &initial, &future, &initial, &painted, &initial, &painted, &erased, &painted};
    constexpr std::array<unsigned, 8> undos{1, 2, 1, 2, 1, 2, 3, 2}, redos{1, 0, 1, 0, 1, 0, 0, 1};
    constexpr std::array<Micros, 8> times{10, 14, 14, 13, 18, 19, 900003, 900005};
    CommandQueue queue;
    CHECK(queue.start(10, {7, 21, actions.size(), trail.size()}));
    for (std::size_t i = 0; i < actions.size(); ++i)
        CHECK(queue.push(times[i], actions[i], i + 3) == Push::Stored);
    trail.fill({});
    CHECK(queue.stop(900010));
    const auto state = queue.status();
    std::ostringstream stream;
    const auto report = replay(queue, seed, stream);
    constexpr std::size_t size = 112 + 73 * 17 * 4;
    CHECK(report.outcome == Outcome::Complete && report.failure == Failure::None);
    CHECK(report.frames == actions.size() && report.bytes == size * report.frames);
    CHECK(report.last_sequence == 8 && report.revision == 10 && report.undo == 2 && report.redo == 1);
    CHECK(stream.view().size() == report.bytes && state.regressions == 1);
    for (std::size_t i = 0; i < actions.size(); ++i) {
        const auto row = stream.view().substr(size * i, size);
        CHECK(row.substr(0, 4) == "SLR1" && row[4] == 1 && !row[7]);
        CHECK(row[5] == 1 + static_cast<int>(actions[i].action));
        CHECK(row[6] == 1 + static_cast<int>(actions[i].origin));
        CHECK(number(row, 16) == 7 && number(row, 24) == 21);
        CHECK(number(row, 32) == i + 1 && number(row, 40) == i + 3);
        CHECK(number(row, 48) == times[i] && number(row, 56) == (i == 3 ? 4 : times[i] - 10));
        CHECK(number(row, 64) == actions[i].stroke_id && number(row, 72) == 4);
        CHECK(number(row, 80) == 3 + i && number(row, 88) == undos[i] && number(row, 96) == redos[i]);
        CHECK(number(row, 104) == 10);
        check_image(row, *images[i], 4);
    }
    std::ostringstream pages;
    ExportOptions options;
    options.through_us = 4;
    auto part = replay(queue, seed, pages, options);
    CHECK(part.outcome == Outcome::Pending && part.frames == 4);
    options.through_us = times.back();
    options.max_frames = 2;
    options.after_sequence = part.last_sequence;
    part = replay(queue, seed, pages, options);
    CHECK(part.outcome == Outcome::Limit && part.last_sequence == 6 && part.revision == 8);
    options.after_sequence = part.last_sequence;
    CHECK(replay(queue, seed, pages, options).outcome == Outcome::Complete);
    CHECK(pages.view() == stream.view() && state == queue.status());
    CHECK(!queue.at(actions.size()) && !queue.at(std::numeric_limits<std::size_t>::max()));
    CHECK(initial.selected_id() == 4 && initial.canvas(4).alpha(3, 5) == 18000);
    CHECK(!initial.canvas(4).alpha(69, 8) && future.canvas(4).alpha(69, 8) == 61000);
}

class ByteSink : public std::streambuf {
public:
    enum class Fault { Full, Cancel, Throw, Flush };
    std::size_t boundary;
    Fault fault;
    std::stop_source stop;
    std::string bytes;

    ByteSink(std::size_t end, Fault mode) : boundary(end), fault(mode) {
        if (!end && fault == Fault::Cancel) stop.request_stop();
    }
    std::streamsize xsputn(const char* data, std::streamsize) override {
        if (bytes.size() == boundary) {
            if (fault == Fault::Full) return 0;
            if (fault == Fault::Throw) throw std::runtime_error("test sink");
        }
        bytes.push_back(*data);
        if (fault == Fault::Cancel && bytes.size() == boundary) stop.request_stop();
        return 1;
    }
    int sync() override { return fault == Fault::Flush && bytes.size() >= boundary ? -1 : 0; }
};

void stream_boundaries() {
    LayerModel initial(2, 2);
    const ReplaySeed seed{7, 0, &initial};
    CommandQueue commands;
    FrameQueue frames;
    CHECK(commands.start(100, {7, 11, 3, 1}) && frames.start(102, {8, 12, 3, 4}));
    constexpr Sample dot{1, 0, 35000, true};
    const std::array<Command, 3> edits{{
        {{7, 0, 1}, Origin::Human, Action::Cancel, {}, {}, 1},
        {{7, 0, 1}, Origin::Human, Action::Stroke, {}, {&dot, 1}, 2},
        {{7, 1, 1}, Origin::Human, Action::Undo, {}, {}, 2}
    }};
    for (unsigned i = 0; i < 3; ++i) {
        const std::array<std::uint32_t, 4> raw{0x8040aa11, 0xffffffff, 0, i};
        CHECK(commands.push(105 + i, edits[i], 2 * i + 1) == Push::Stored);
        CHECK(frames.push(105 + i, {8, 2, 2, raw}, 2 * i + 2) == Push::Stored);
    }
    CHECK(commands.stop(108) && frames.stop(111));
    const auto original_commands = commands.status(), original_frames = frames.status();
    for (bool ink : {false, true}) {
        const auto emit = [&](std::ostream& os, ExportOptions options = {}) {
            return ink ? replay(commands, seed, os, options) : export_frames(frames, os, options);
        };
        constexpr std::size_t size = 128;
        std::ostringstream reference;
        const auto expected = emit(reference);
        CHECK(expected.outcome == Outcome::Complete && expected.bytes == 3 * size);
        if (!ink) {
            for (unsigned i = 0; i < 3; ++i) {
                const auto row = reference.view().substr(size * i, size);
                CHECK(row.substr(0, 4) == "SLR1" && number(row, 4, 4) == 2);
                CHECK(number(row, 8, 4) == 2 && number(row, 12, 4) == 2);
                CHECK(number(row, 16) == 8 && number(row, 24) == 12 && number(row, 32) == i + 1);
                CHECK(number(row, 40) == 2 * i + 2 && number(row, 48) == 105 + i);
                CHECK(number(row, 56) == 3 + i && number(row, 104) == 102);
                for (std::size_t n = 64; n < 104; ++n) CHECK(!row[n]);
                CHECK(number(row, 112, 4) == 0x8040aa11 && number(row, 116, 4) == 0xffffffff);
                CHECK(number(row, 120, 4) == 0 && number(row, 124, 4) == i);
            }
        }
        for (std::size_t end = 0; end < expected.bytes; ++end) {
            for (auto fault : {ByteSink::Fault::Full, ByteSink::Fault::Cancel}) {
                ByteSink sink(end, fault);
                std::ostream os(&sink);
                ExportOptions options;
                options.cancel = sink.stop.get_token();
                const auto first = emit(os, options);
                if (fault == ByteSink::Fault::Full)
                    CHECK(first.outcome == Outcome::Failed && first.failure == Failure::Output);
                else CHECK(first.outcome == Outcome::Cancelled && first.failure == Failure::None);
                CHECK(first.frames == end / size && first.bytes == size * first.frames);
                CHECK(first.last_sequence == first.frames && sink.bytes == reference.view().substr(0, end));
                std::ostringstream retry;
                retry << sink.bytes.substr(0, first.bytes);
                const auto rest = emit(retry, {.after_sequence = first.last_sequence});
                CHECK(rest.outcome == Outcome::Complete && rest.frames + first.frames == 3);
                CHECK(emit(retry, {.after_sequence = rest.last_sequence}).bytes == 0);
                CHECK(retry.view() == reference.view());
            }
        }
        for (auto fault : {ByteSink::Fault::Throw, ByteSink::Fault::Flush}) {
            ByteSink sink(size + 1, fault);
            std::ostream os(&sink);
            os.exceptions(std::ios::badbit | std::ios::failbit);
            const auto result = emit(os);
            CHECK(result.failure == Failure::Output && result.frames == 1 && result.bytes == size);
        }
        for (std::size_t cap = 1; cap <= expected.bytes; ++cap) {
            std::ostringstream os;
            const auto result = emit(os, {.max_bytes = cap});
            CHECK(result.frames == cap / size && result.bytes == result.frames * size);
            CHECK(result.outcome == (cap < expected.bytes ? Outcome::Limit : Outcome::Complete));
            CHECK(result.required_bytes == (cap < expected.bytes ? size : 0));
            CHECK(os.view() == reference.view().substr(0, result.bytes));
        }
        std::ostringstream empty;
        for (const auto& bad : {ExportOptions{.max_frames = 0}, ExportOptions{.max_bytes = 0},
                                ExportOptions{.max_bytes = ExportOptions::byte_limit + 1},
                                ExportOptions{.after_sequence = 4}})
            CHECK(emit(empty, bad).failure == Failure::InvalidSettings);
        CHECK(empty.view().empty());
    }
    CHECK(commands.status() == original_commands && frames.status() == original_frames);
    CHECK(initial.canvas(1).tile_count() == 0);
}

void independent_cancellation() {
    enum class Interruption { CancelRun, CancelExport, FailExport };
    constexpr std::array<Sample, 2> path{point, Sample{37, 5, 50000, true}};
    for (bool interrupt_screen : {false, true})
    for (auto mode : {Interruption::CancelRun, Interruption::CancelExport, Interruption::FailExport})
    for (bool abandon_pen : {false, true}) {
        LayerModel original(width, height), live(width, height);
        original.selected_canvas().dab({5, 5, 5000, true}, 2);
        live.selected_canvas() = original.canvas(1);
        auto control = original.canvas(1);
        CommandQueue commands;
        FrameQueue frames;
        const ReplaySeed seed{7, 0, &original};
        CHECK(commands.start(10, document) && frames.start(11, screen));
        const Command marker{{7, 0, 1}, Origin::Human, Action::Cancel, {}, {}, 11};
        CHECK(commands.push(12, marker) == Push::Stored);
        CHECK(frames.push(13, frame()) == Push::Stored);
        Stroke pen(live.selected_canvas(), {});
        pen.append(path[0]);
        const auto in_progress = live.canvas(1);
        const auto other = interrupt_screen ? commands.status() : frames.status();
        std::ostringstream output;
        if (mode == Interruption::CancelRun) {
            const auto cancel = [&](auto& queue) {
                CHECK(queue.cancel(14) && !queue.cancel(15) && !queue.fail_output(16));
                const auto state = queue.status();
                CHECK(state.state == State::Cancelled && state.failure == Failure::None);
                CHECK(state.discarded() == 1 && !state.dropped && !state.payload_bytes);
                CHECK(!queue.front() && !queue.pop() && !queue.stop(17));
            };
            if (interrupt_screen) {
                cancel(frames);
                CHECK(export_frames(frames, output).failure == Failure::Incomplete);
            } else {
                cancel(commands);
                CHECK(replay(commands, seed, output).failure == Failure::Incomplete);
            }
        } else {
            const bool user_stop = mode == Interruption::CancelExport;
            ByteSink sink(15, user_stop ? ByteSink::Fault::Cancel : ByteSink::Fault::Full);
            std::ostream os(&sink);
            if (!interrupt_screen) CHECK(commands.stop(14));
            const auto state = interrupt_screen ? frames.status() : commands.status();
            ExportOptions options{.cancel = sink.stop.get_token()};
            const auto result = interrupt_screen ? export_frames(frames, os, options)
                                                 : replay(commands, seed, os, options);
            CHECK(result.outcome == (user_stop ? Outcome::Cancelled : Outcome::Failed));
            CHECK(result.failure == (user_stop ? Failure::None : Failure::Output));
            CHECK(!result.frames && !result.bytes && sink.bytes.size() == 15);
            CHECK((interrupt_screen ? frames.status() : commands.status()) == state);
        }
        CHECK(pen.active() && output.view().empty());
        equal_pixels(live.canvas(1), in_progress);
        CHECK((interrupt_screen ? commands.status() : frames.status()) == other);
        pen.append(path[1]);
        if (abandon_pen) pen.cancel();
        else {
            pen.finish();
            draw_stroke(control, {}, path);
        }
        equal_pixels(live.canvas(1), control);
        if (interrupt_screen) {
            const Command commit{{7, 0, 1}, Origin::Human, Action::Stroke, {}, path, 12};
            CHECK(commands.push(18, abandon_pen ? marker : commit) == Push::Stored);
            CHECK(commands.stop(19));
            const auto report = replay(commands, seed, output);
            CHECK(report.outcome == Outcome::Complete && report.frames == 2);
            CHECK(report.revision == !abandon_pen && report.undo == !abandon_pen);
            check_image(output.view().substr(report.bytes / 2), live, 1);
            if (mode == Interruption::CancelRun)
                CHECK(frames.start(20, screen) && !frames.status().discarded());
        } else {
            const std::uint32_t center = live.canvas(1).alpha(20, 5);
            CHECK(frames.push(18, {8, 1, 1, {&center, 1}}) == Push::Stored);
            CHECK(frames.stop(19));
            const auto report = export_frames(frames, output);
            CHECK(report.outcome == Outcome::Complete && report.frames == 2);
            CHECK(number(output.view(), 128 + 112, 4) == center && bool(center) != abandon_pen);
            if (mode == Interruption::CancelRun)
                CHECK(commands.start(20, document) && !commands.status().discarded());
        }
        equal_pixels(live.canvas(1), control);
    }
}

void replay_guards() {
    LayerModel blank(8, 8), initial(8, 8), future(8, 8), wrong_size(7, 8);
    initial.selected_canvas().dab(point, 1);
    future.selected_canvas() = initial.canvas(1);
    future.selected_canvas().dab({7, 7, 12000, true}, 1);
    const HistoryImage earlier{1, 1, &blank}, later{2, 1, &future};
    constexpr auto tile = Canvas::tile_bytes();
    const ReplaySeed seed{7, 3, &initial, {&earlier, 1}, {&later, 1}, 2, 2 * tile};
    const Command undo{{7, 3, 1}, Origin::Human, Action::Undo, {}, {}, 1};
    const Command redo{{7, 3, 1}, Origin::Human, Action::Redo, {}, {}, 2};
    const Command paint{{7, 3, 1}, Origin::Human, Action::Stroke, {}, {&point, 1}, 3};
    const auto run = [&](Command command, ReplaySeed start, Failure failure, const LayerModel* expected = nullptr) {
        CommandQueue queue;
        CHECK(queue.start(1, document) && queue.push(2, command) == Push::Stored && queue.stop(3));
        std::ostringstream stream;
        const auto result = replay(queue, start, stream);
        CHECK(result.failure == failure && queue.status().pending == 1);
        if (failure != Failure::None) {
            CHECK(result.outcome == Outcome::Failed && !result.frames && !result.last_sequence);
            CHECK(stream.view().empty());
        } else {
            CHECK(result.outcome == Outcome::Complete && result.frames == 1 && result.revision == 4);
            if (expected) check_image(stream.view(), *expected, 1);
        }
    };
    run(undo, seed, Failure::None, &blank);
    run(redo, seed, Failure::None, &future);
    auto bad = seed;
    --bad.max_tile_bytes;
    run(undo, bad, Failure::TooLarge);
    bad = seed;
    bad.max_edits = 1;
    run(undo, bad, Failure::TooLarge);
    bad = seed;
    bad.max_tile_bytes = 3 * tile;
    run(paint, bad, Failure::None);
    --bad.max_tile_bytes;
    run(paint, bad, Failure::TooLarge);
    bad = seed;
    bad.document = 8;
    run(redo, bad, Failure::WrongSource);
    bad = seed;
    bad.revision = 1;
    run(redo, bad, Failure::StaleRevision);
    bad = seed;
    bad.image = nullptr;
    run(redo, bad, Failure::InvalidSettings);
    bad = seed;
    bad.undo = {};
    run(undo, bad, Failure::History);
    const HistoryImage invalid{1, 1, &wrong_size};
    bad.undo = {&invalid, 1};
    run(undo, bad, Failure::History);
    auto edit = undo;
    edit.stroke_id = 2;
    run(edit, seed, Failure::History);
    edit.target.layer = 9;
    run(edit, seed, Failure::WrongLayer);
    edit = undo;
    bad = seed;
    edit.target.revision = bad.revision = std::numeric_limits<Micros>::max();
    run(edit, bad, Failure::SequenceExhausted);
    const Sample empty{2, 2, 0, true};
    edit = paint;
    edit.samples = {&empty, 1};
    run(edit, {7, 3, &initial}, Failure::InvalidItem);

    std::ostringstream os;
    CommandQueue queue;
    CHECK(queue.start(1, document) && queue.push(2, undo) == Push::Stored);
    CHECK(replay(queue, seed, os).failure == Failure::Incomplete);
    CHECK(queue.stop(3) && queue.pop() && replay(queue, seed, os).failure == Failure::Incomplete);
    CHECK(queue.start(4, {7, 1, 1, 1}) && queue.push(5, undo) == Push::Stored);
    CHECK(queue.push(6, paint) == Push::Failed && replay(queue, seed, os).failure == Failure::Incomplete);
    CHECK(os.view().empty() && queue.pop());
    CHECK(queue.start(7, document) && queue.push(8, paint) == Push::Stored);
    edit = redo;
    ++edit.target.revision;
    CHECK(queue.push(9, edit) == Push::Stored && queue.stop(10));
    const auto branched = replay(queue, {7, 3, &initial, seed.undo, seed.redo}, os);
    CHECK(branched.failure == Failure::History && branched.frames == 1 && branched.last_sequence == 1);
    CHECK(branched.revision == 4 && branched.undo == 2 && !branched.redo);
    CHECK(initial.canvas(1).alpha(3, 5) == point.pressure && !initial.canvas(1).alpha(7, 7));
}

void rolling_history() {
    LayerModel initial(199, 3);
    CommandQueue queue;
    CHECK(queue.start(0, {7, 21, 193, 1}));
    std::uint64_t revision = 0;
    const auto add = [&](Action action, unsigned id) {
        Sample sample{3 * static_cast<int>(id), 1, 65535, true};
        Command next{{7, revision, 1}, Origin::Human, action, {}, {}, id};
        if (action == Action::Stroke) next.samples = {&sample, 1};
        CHECK(queue.push(revision++, next) == Push::Stored);
    };
    for (unsigned i = 1; i <= 65; ++i) add(Action::Stroke, i);
    for (unsigned i = 65; i > 1; --i) add(Action::Undo, i);
    for (unsigned i = 2; i <= 65; ++i) add(Action::Redo, i);
    CHECK(queue.stop(193));
    std::ostringstream stream;
    const auto result = replay(queue, {7, 0, &initial}, stream);
    CHECK(result.outcome == Outcome::Complete && result.frames == 193);
    CHECK(result.revision == 193 && result.undo == 64 && !result.redo);
    for (unsigned i = 1; i <= 193; ++i) {
        const auto count = i <= 65 ? i : i <= 129 ? 130 - i : i - 128;
        const auto row = stream.view().substr((i - 1) * (112 + 199 * 3 * 4));
        CHECK(number(row, 80) == i && number(row, 88) == (i < 65 ? i : count - 1));
        CHECK(number(row, 96) == (i < 65 ? 0 : 65 - count));
        for (unsigned n = 1; n <= 65; ++n)
            CHECK(number(row, 112 + (199 + 3 * n) * 4, 2) == (n <= count ? 65535 : 0));
    }
}

void capture_gaps_and_motion() {
    FrameQueue queue;
    CHECK(queue.start(1, {8, 12, 3, 7}));
    constexpr std::array<unsigned, 5> centers{2, 3, 4, 4, 3};
    for (unsigned i = 0; i < centers.size(); ++i) {
        std::array<std::uint32_t, 7> line{};
        line[centers[i]] = 100 + i;
        CHECK(queue.push(1 + i * i, {8, 7, 1, line}, 2 * i + 1) ==
              (i < 3 ? Push::Stored : Push::ReplacedOldest));
    }
    std::ostringstream os;
    auto part = export_frames(queue, os, {.through_us = 3});
    CHECK(part.outcome == Outcome::Pending && part.dropped == 2 && part.unavailable == 2);
    CHECK(os.view().empty() && queue.stop(19));
    part = export_frames(queue, os, {.max_frames = 1});
    CHECK(part.outcome == Outcome::Limit && part.last_sequence == 3 && part.unavailable == 2);
    part = export_frames(queue, os, {.after_sequence = part.last_sequence});
    CHECK(part.outcome == Outcome::Gaps && !part.unavailable && part.dropped == 2 && part.frames == 2);
    CHECK(queue.status().pending == 3 && !queue.status().consumed);
    for (unsigned i = 2; i < centers.size(); ++i) {
        const auto row = os.view().substr((i - 2) * 140, 140);
        CHECK(number(row, 32) == i + 1 && number(row, 40) == 2 * i + 1);
        CHECK(number(row, 48) == 1 + i * i && number(row, 56) == i * i);
        for (unsigned x = 0; x < 7; ++x)
            CHECK(number(row, 112 + 4 * x, 4) == (x == centers[i] ? 100 + i : 0));
    }
    CommandQueue commands;
    CHECK(commands.start(0, document));
    CHECK(commands.push(1, {{7, 0, 1}, Origin::Human, Action::Cancel}) == Push::Stored);
    CHECK(commands.stop(2));
    LayerModel oversize(4096, 4097);
    const auto too_big = replay(commands, {7, 0, &oversize}, os);
    CHECK(too_big.failure == Failure::TooLarge && !too_big.frames);
    CHECK(too_big.required_bytes == 112 + 4096 * 4097 * 4 && os.view().size() == 3 * 140);
}

void single_layer_grays() {
    LayerModel image(768, 768);
    for (int i = 0; i <= 65535; ++i)
        image.selected_canvas().dab({3 * (i % 256) + 1, 3 * (i / 256) + 1,
                                     static_cast<std::uint16_t>(i), true}, 1);
    CommandQueue queue;
    CHECK(queue.start(0, document));
    CHECK(queue.push(1, {{7, 0, 1}, Origin::Human, Action::Cancel}) == Push::Stored);
    CHECK(queue.stop(2));
    for (int opacity : {65535, 65534}) {
        image.set_opacity(1, opacity);
        std::ostringstream stream;
        CHECK(replay(queue, {7, 0, &image}, stream).outcome == Outcome::Complete);
        check_image(stream.view(), image, 1);
        for (unsigned i = 0; i <= 65535; ++i) {
            const auto center = 3 * (i % 256) + 1 + 768 * (3 * (i / 256) + 1);
            CHECK(number(stream.view(), 112 + center * 4, 2) == i);
        }
    }
}

void host_parity() {
    constexpr auto ink = Track::Commands, screen_track = Track::Screen;
    Recorder host;
    std::array<bool, std::variant_size_v<Arguments>> exercised{};
    const auto call = [&](Track track, std::uint64_t order, Arguments args) {
        const auto& op = operations()[args.index()];
        const Request request{op.id, op.version, track, order, args};
        auto reply = host.dispatch(request);
        CHECK(reply.failure == Failure::None);
        exercised[args.index()] = true;
        return reply;
    };
    for (const auto& op : operations()) {
        CHECK(op.version == 1 && op.id.starts_with("recording.") && !op.purpose_ja.empty());
        CHECK(std::count_if(operations().begin(), operations().end(),
                            [&](auto other) { return op.id == other.id; }) == 1);
        CHECK(operation_types_json().find("\"" + std::string(op.input_type) + "\":{") != std::string_view::npos);
        CHECK(op.example_json.starts_with('{') && op.example_json.ends_with('}'));
    }
    const Settings config{7, 11, 3, 4};
    const Start start{0, config};
    CHECK(host.dispatch({"recording.start", 2, ink, 0, start}).failure == Failure::Unsupported);
    CHECK(host.dispatch({"recording.start", 1, ink, 0, Stop{}}).failure == Failure::Unsupported);
    CHECK(host.dispatch({"recording.unknown", 1, ink, 0, start}).failure == Failure::Unsupported);
    CHECK(host.dispatch({"recording.frame", 1, ink, 0, RecordFrame{}}).failure == Failure::Unsupported);
    CHECK(call(ink, 0, Inspect{}).status == Status{});
    const auto first = call(ink, 0, start);
    const auto second = call(screen_track, 0, Start{2, config});
    CHECK(first.start_order == 1 && second.start_order == 2);
    const Sample dot{1, 0, 35000, true};
    Command edit{{7, 0, 1}, Origin::Human, Action::Stroke, {}, {&dot, 1}, 1};
    const Command back{{7, 1, 1}, Origin::Assistant, Action::Undo, {}, {}, 1};
    const std::array<std::uint32_t, 2> data{7, 9};
    const Frame capture{7, 2, 1, data};
    const auto accepted = call(ink, 1, RecordCommand{5, edit});
    CHECK(accepted.order == 3 && accepted.pushed == Push::Stored);
    CHECK(host.dispatch({"recording.command", 1, ink, 1, RecordCommand{5, edit}}).failure == Failure::Conflict);
    CHECK(call(ink, 0, Inspect{}).status == accepted.status);
    CHECK(call(screen_track, 2, RecordFrame{5, capture}).order == 4);
    CHECK(call(ink, 3, RecordCommand{5, back}).order == 5);
    CHECK(call(screen_track, 4, RecordFrame{4, capture}).order == 6);
    const auto left = call(ink, 5, Stop{8});
    CHECK(call(screen_track, 6, RecordFrame{9, capture}).order == 8);
    const auto right = call(screen_track, 8, Stop{11});
    CHECK(left.status.elapsed_us() == 8 && right.status.elapsed_us() == 9);
    CHECK(!left.status.regressions && right.status.regressions == 1);
    CHECK(!call(screen_track, 9, Peek{0, 2}).frame && !call(ink, 7, Peek{0, 4}).command);
    const auto* a = call(ink, 7, Peek{0, 5}).command;
    const auto* b = call(ink, 7, Peek{1, 5}).command;
    const auto* x = call(screen_track, 9, Peek{0, 3}).frame;
    const auto* y = call(screen_track, 9, Peek{1, 3}).frame;
    const auto* z = call(screen_track, 9, Peek{2, 7}).frame;
    CHECK(a && b && x && y && z && a->elapsed_us == b->elapsed_us);
    CHECK(x->elapsed_us == 3 && y->elapsed_us == 3 && y->input_us == 4 && z->elapsed_us == 7);
    const std::array reversed{right.end_order, z->source_order, left.end_order, y->source_order,
                              b->source_order, x->source_order, a->source_order, second.start_order, first.start_order};
    for (std::size_t n = 0; n < reversed.size(); ++n) CHECK(reversed[n] == reversed.size() - n);

    CommandQueue direct;
    FrameQueue direct_frames;
    CHECK(direct.start(0, config) && direct_frames.start(2, config));
    CHECK(direct.push(5, edit, 3) == Push::Stored && direct.push(5, back, 5) == Push::Stored);
    CHECK(direct_frames.push(5, capture, 4) == Push::Stored && direct_frames.push(4, capture, 6) == Push::Stored);
    CHECK(direct_frames.push(9, capture, 8) == Push::Stored && direct_frames.stop(11) && direct.stop(8));
    CHECK(left.status == direct.status() && right.status == direct_frames.status());
    LayerModel blank(2, 1);
    const ReplaySeed seed{7, 0, &blank};
    std::ostringstream reference, actual;
    CHECK(call(ink, 7, ReplayTo{seed, &actual}).output == replay(direct, seed, reference));
    CHECK(actual.view() == reference.view() && actual.view().size() == 240);
    const ExportOptions options{.max_frames = 1, .max_bytes = 120};
    CHECK(call(screen_track, 9, ExportTo{&actual, options}).output == export_frames(direct_frames, reference, options));
    CHECK(actual.view() == reference.view() && actual.view().size() == 360);
    CHECK(host.dispatch({"recording.replay", 1, ink, 7, ReplayTo{}}).failure == Failure::InvalidSettings);
    CHECK(call(ink, 7, Pop{}).order == 10 && call(ink, 10, Pop{}).order == 11);
    CHECK(call(ink, 11, start).start_order == 12);
    CHECK(host.dispatch({"recording.cancel", 1, ink, 7, CancelRun{5}}).failure == Failure::Conflict);
    CHECK(call(ink, 12, CancelRun{6}).status.state == State::Cancelled);
    const auto failed = call(screen_track, 9, OutputFailed{12});
    CHECK(failed.status.failure == Failure::Output && failed.end_order == 9 && failed.order == 14);
    for (auto hit : exercised) CHECK(hit);
}

void origin_and_eraser_parity() {
    // The already resolved brush mode is independent of the caller's origin.
    // Physical pen-end notifications are outside this command format.
    const std::array<Sample, 2> path{point, Sample{12, 5, 34000, true}};
    LayerModel blank(16, 9), ink(16, 9), erased(16, 9), wrong_tool(16, 9);
    const Brush brush{2, 1, false}, eraser{2, 1, true};
    draw_stroke(ink.selected_canvas(), brush, path);
    erased.selected_canvas() = wrong_tool.selected_canvas() = ink.canvas(1);
    draw_stroke(erased.selected_canvas(), eraser, {&point, 1});
    draw_stroke(wrong_tool.selected_canvas(), brush, {&point, 1});
    CHECK(erased.canvas(1).alpha(3, 5) < ink.canvas(1).alpha(3, 5));
    CHECK(wrong_tool.canvas(1).alpha(3, 5) > ink.canvas(1).alpha(3, 5));
    const std::array<const LayerModel*, 4> expected{&ink, &erased, &ink, &erased};
    std::string previous;
    for (auto origin : {Origin::Human, Origin::Assistant, Origin::Automation}) {
        Recorder recorder;
        std::uint64_t order = 0;
        const auto send = [&](std::string_view id, Arguments args) {
            auto result = recorder.dispatch({id, 1, Track::Commands, order, args});
            CHECK(result.failure == Failure::None);
            order = result.order;
            return result;
        };
        send("recording.start", Start{0, {7, 11, 4, 2}});
        send("recording.command", RecordCommand{1, {{7, 0, 1}, origin, Action::Stroke, brush, path, 1}});
        send("recording.command", RecordCommand{2, {{7, 1, 1}, origin, Action::Stroke, eraser, {&point, 1}, 2}});
        send("recording.command", RecordCommand{3, {{7, 2, 1}, origin, Action::Undo, {}, {}, 2}});
        send("recording.command", RecordCommand{4, {{7, 3, 1}, origin, Action::Redo, {}, {}, 2}});
        send("recording.stop", Stop{5});
        std::ostringstream stream;
        const auto reply = send("recording.replay", ReplayTo{{7, 0, &blank}, &stream});
        CHECK(reply.output && reply.output->outcome == Outcome::Complete && reply.output->frames == 4);
        auto bytes = stream.str();
        constexpr auto size = 112 + 16 * 9 * 4;
        for (std::size_t i = 0; i < expected.size(); ++i) {
            check_image(std::string_view(bytes).substr(i * size, size), *expected[i], 1);
            CHECK(bytes[i * size + 6] == static_cast<int>(origin) + 1);
            bytes[i * size + 6] = 0;
        }
        CHECK(previous.empty() || previous == bytes);
        previous = std::move(bytes);
    }
}
} // namespace

int main() {
    lifecycle();
    overflow();
    replay();
    failures();
    timing();
    limits();
    sustained();
    deterministic_replay();
    stream_boundaries();
    independent_cancellation();
    replay_guards();
    rolling_history();
    capture_gaps_and_motion();
    single_layer_grays();
    host_parity();
    origin_and_eraser_parity();
    std::cout << "recording checks passed\n";
}
