// SPDX-License-Identifier: Apache-2.0
#include "modules/exposure/module.hpp"
#include "test_support.hpp"
#include <array>
#include <iostream>
#include <limits>
#include <string>
#include <utility>

#ifdef NDEBUG
#error "Exposure tests must keep assertions enabled in all configurations."
#endif

#ifdef EXPOSURE_TEST_CATALOG
void test_operation_examples();
#endif

namespace {
using namespace slopigment::studio::exposure;
using slopigment::studio::Origin;
using slopigment::studio::Target;
namespace sprite = slopigment::studio::sprite;
constexpr Target target{700, 11, 92};
constexpr ShotId shot = 42;
constexpr auto max_frame = std::numeric_limits<Frame>::max();

struct Fixture {
    Context context{target, Origin::Human, Access::Edit};
    ShotId bound_shot;
    Sheet sheet;
    explicit Fixture(Target binding = target, ShotId id = shot)
        : bound_shot(id), sheet(binding.document, binding.layer, id) {
        context.live = binding;
    }
    Request request(Command command) const {
        return {context.live, bound_shot, sheet.revision(), std::move(command)};
    }
    Reply send(Command command, Error expected = Error::Ok) {
        const auto before = sheet.revision();
        auto result = sheet.invoke(context, request(std::move(command)));
        if (result.error != expected)
            throw std::runtime_error("expected " + std::string(error_id(expected)) +
                                     ", got " + std::string(error_id(result.error)));
        CHECK(!result.changed || result.error == Error::Ok);
        CHECK(result.revision == before + result.changed);
        CHECK(result.revision == sheet.revision());
        CHECK(result.undo + result.redo <= Sheet::max_history);
        if (expected != Error::Ok) CHECK(std::holds_alternative<std::monostate>(result.value));
        return result;
    }
    void apply(Command command) {
        CHECK(send(std::move(command)).changed);
    }
    template<class T> T read(Command command) {
        auto result = send(std::move(command));
        CHECK(!result.changed);
        return std::get<T>(std::move(result.value));
    }
    State state() { return read<State>(Inspect{}); }
    View sample(std::uint64_t us, Clock clock = Clock::Shot) {
        return read<View>(Sample{us, clock});
    }
    std::vector<Frame> gaps(Frame a, Frame b) {
        return read<std::vector<Frame>>(Gaps{a, b});
    }
    void rejected(Command command, Error reason) {
        auto before = send(Inspect{});
        auto result = send(std::move(command), reason);
        CHECK(result.undo == before.undo && result.redo == before.redo);
        CHECK(state() == std::get<State>(before.value));
    }
};

void cell_states() {
    Fixture fg, bg({target.document, target.revision, 51});
    const ShotRange range{41, 56, {25, 1}};
    fg.apply(Create{range, 781, 34});
    bg.apply(Create{range, 908, 908, true});
    const auto initial = fg.state();
    CHECK(fg.gaps(1, 16).size() == 14);
    CHECK(bg.gaps(1, 16).empty());
    fg.apply(Hold{1, 1, 5});
    fg.apply(SetCell{7, Kind::Blank});
    fg.apply(SetCell{8, Kind::Blank});
    fg.apply(Hold{16, 10, 7});
    CHECK(fg.gaps(1, 16) == std::vector<Frame>{6, 9});
    CHECK(fg.read<std::vector<Run>>(Timing{}) == std::vector<Run>{
        {1, 5, Kind::Key, 781, 1}, {6, 1, Kind::Missing}, {7, 1, Kind::Blank},
        {8, 1, Kind::Blank}, {9, 1, Kind::Missing}, {10, 7, Kind::Key, 34, 16}});
    for (Frame i = 1; i <= 16; ++i) {
        const auto t = (i - 1) * 40'000;
        const auto sample = fg.sample(t);
        CHECK(sample.local == i && sample.sequence == i + 40);
        CHECK(sample == fg.sample(t + 39'999));
        CHECK(bg.sample(t).slot.drawing == 908);
        if (i == 1 || i == 16) CHECK(sample.slot == initial.rows[i - 1]);
        else if (i < 6) CHECK(sample.slot == Slot{Kind::Hold, 781, 1});
        else if (i > 9) CHECK(sample.slot == Slot{Kind::Hold, 34, 16});
        else if (i == 6 || i == 9) CHECK(sample.slot == Slot{});
        else CHECK(sample.slot == Slot{Kind::Blank});
    }
    const auto old = fg.state();
    fg.rejected(Hold{1, 1, 8}, Error::Protected);
    fg.rejected(Hold{2, 2, 3}, Error::InvalidCell);
    fg.rejected(SetCell{7, Kind::Inbetween, 86}, Error::Protected);
    fg.rejected(SetCell{11, Kind::Missing}, Error::Protected);
    fg.apply(Hold{1, 1, 2});
    CHECK(fg.gaps(1, 16) == std::vector<Frame>{3, 4, 5, 6, 9});
    fg.apply(SetCell{7, Kind::Missing});
    fg.apply(Undo{});
    fg.apply(Undo{});
    CHECK(fg.state() == old);
    CHECK(!fg.send(Hold{1, 1, 5}).changed);
    CHECK(fg.send(Inspect{}).redo == 2);
    fg.apply(Redo{});
    fg.apply(Redo{});
    CHECK(fg.gaps(1, 16) == std::vector<Frame>{3, 4, 5, 6, 7, 9});
    bg.rejected(Hold{1, 1, 1}, Error::Protected);
    bg.rejected(Retime{1, 16, Notation::Counts, {8, 8}}, Error::Protected);
}

void hold_boundaries() {
    constexpr Frame length = 9;
    for (Frame anchor = 1; anchor <= length; ++anchor) {
        Fixture f;
        f.apply(Create{{11, 10 + length}, 9, 7});
        if (anchor != 1 && anchor != length)
            f.apply(SetCell{anchor, Kind::Inbetween, 9});
        const auto before = f.state();
        for (Frame first = 0; first <= length + 1; ++first) {
            for (Frame count = 0; count <= length + 1; ++count) {
                const Hold hold{anchor, first, count};
                const auto end = first + count;
                if (!first || first > anchor || end <= anchor || end > length + 1) {
                    f.rejected(hold, Error::InvalidRange);
                } else if ((first == 1 && anchor != 1) || (end > length && anchor != length)) {
                    f.rejected(hold, Error::Protected);
                } else {
                    CHECK(f.send(hold).changed == (count > 1));
                    auto expected = before;
                    for (Frame i = first; i < end; ++i)
                        if (i != anchor)
                            expected.rows[i - 1] = {Kind::Hold, before.rows[anchor - 1].drawing, anchor};
                    CHECK(f.state() == expected);
                    if (count > 1) f.apply(Undo{});
                    CHECK(f.state() == before);
                }
            }
        }
    }
    Fixture middle;
    middle.apply(Create{{1, length}, 11, 12});
    middle.apply(SetCell{5, Kind::Inbetween, 13});
    middle.apply(Hold{5, 2, 7});
    const auto wide = middle.state();
    middle.rejected(Hold{5, 2, 8}, Error::Protected);
    middle.apply(Hold{5, 3, 4});
    CHECK(middle.gaps(1, length) == std::vector<Frame>{2, 7, 8});
    middle.apply(Undo{});
    CHECK(middle.state() == wide);
}

void cadence() {
    constexpr std::array<DrawingId, 7> art{96, 701, 36, 701, 20, 201, 52};
    for (Frame step : {1u, 2u, 3u}) {
        Fixture f;
        const Frame n = static_cast<Frame>(art.size()) * step;
        f.apply(Create{{101, 100 + n}, art.front(), art.back()});
        for (Frame a = 1; a + 1 < art.size(); ++a)
            f.apply(SetCell{a + 1, Kind::Inbetween, art[a]});
        const auto before = f.state();
        CHECK(f.send(Retime{1, n, Notation::Counts,
                            std::vector<Frame>(art.size(), step)}).changed == (step != 1));
        const auto after = f.state();
        CHECK(after.rows.size() == n && f.gaps(1, n).empty());
        for (Frame i = 0; i < n; ++i) {
            const auto& row = after.rows[i];
            CHECK(row.drawing == art[i / step]);
            CHECK(row.source >= i / step * step + 1 && row.source <= (i / step + 1) * step);
            CHECK(row.kind == Kind::Hold || row.source == i + 1);
            CHECK(after.rows[row.source - 1].kind != Kind::Hold);
            CHECK(f.sample((i * 1'000'000u + 23) / 24).slot == row);
        }
        if (step > 1) {
            f.apply(Undo{});
            CHECK(f.state() == before);
            f.apply(Redo{});
            CHECK(f.state() == after);
        }
    }
}

void timing_notation() {
    Fixture a, b;
    for (auto* f : {&a, &b}) f->apply(Create{{53, 72}, 67, 56});
    a.apply(Retime{1, 20, Notation::Counts, {8, 12}});
    b.apply(Retime{1, 20, Notation::Starts, {1, 9}});
    CHECK(a.state() == b.state());
    CHECK(a.read<std::vector<Run>>(Timing{}) == std::vector<Run>{
        {1, 8, Kind::Key, 67, 1}, {9, 12, Kind::Key, 56, 20}});
    CHECK(a.sample(333'333) == View{8, 60, {Kind::Hold, 67, 1}});
    CHECK(a.sample(333'334) == View{9, 61, {Kind::Hold, 56, 20}});
    CHECK(a.sample(1'000'000).local == 20);
    const auto old = a.state();
    a.apply(Retime{1, 20, Notation::Starts, {1, 10}});
    auto expected = old;
    expected.rows[8] = {Kind::Hold, 67, 1};
    CHECK(a.state() == expected);
    a.apply(Undo{});
    CHECK(a.state() == old);
    for (auto counts : {std::vector<Frame>{0, 20}, {10, 11}, {8, 11}, {20}, {5, max_frame}})
        a.rejected(Retime{1, 20, Notation::Counts, counts}, Error::InvalidTiming);
    for (auto starts : {std::vector<Frame>{0, 9}, {1, 1}, {2, 9}, {1, 21}, {1, max_frame}})
        a.rejected(Retime{1, 20, Notation::Starts, starts}, Error::InvalidTiming);
    a.rejected(Retime{1, 15, Notation::Counts, {15}}, Error::InvalidInterval);
    a.rejected(Retime{2, 20, Notation::Counts, {19}}, Error::InvalidInterval);
    a.rejected(Retime{20, 1, Notation::Counts, {1}}, Error::InvalidRange);
    CHECK(a.send(Inspect{}).redo == 1);
    a.apply(Redo{});
    CHECK(a.state() == expected);

    Fixture repeated;
    repeated.apply(Create{{11, 16}, 8, 8});
    repeated.apply(Retime{1, 6, Notation::Counts, {2, 4}});
    CHECK(repeated.read<std::vector<Run>>(Timing{}) == std::vector<Run>{
        {1, 2, Kind::Key, 8, 1}, {3, 4, Kind::Key, 8, 6}});
}

void registration() {
    Fixture f;
    f.apply(Create{{51, 75}, 412, 938});
    f.apply(SetCell{4, Kind::Key, 880});
    f.apply(SetCell{17, Kind::Key, 702});
    f.apply(Hold{4, 4, 4});
    f.apply(SetCell{9, Kind::Manual, 811});
    f.apply(SetCell{12, Kind::Blank});
    const auto original = f.state();
    const auto version = f.sheet.revision();
    const auto neutral = f.read<Guides>(References{10});
    CHECK(neutral == Guides{{4, 880}, {17, 702}});
    const Registration marks{{9, 17}, {170, 67}, {36, 23}};
    const auto aligned = f.read<Guides>(References{10, marks});
    CHECK(aligned == Guides{{4, 880, 27, 6}, {17, 702, -134, -44}});
    using Limits = std::numeric_limits<std::int32_t>;
    const Registration large{{Limits::min(), 7}, {9, 3}, {Limits::max(), 5}};
    CHECK(f.read<Guides>(References{10, large}).left.dx_px == 4'294'967'295LL);
    CHECK(f.read<Guides>(References{10}) == neutral);
    for (Frame protected_frame : {1u, 6u, 12u, 17u, 25u})
        f.rejected(References{protected_frame}, Error::InvalidCell);
    CHECK(f.state() == original && f.sheet.revision() == version);
}

void weight_cues() {
    Fixture f;
    f.apply(Create{{9, 17, {20, 1}}, 2, 3});
    const auto before = f.state();
    const WidthCue cue{{51, 122}, 384};
    CHECK(!f.read<Guides>(References{4}).cue);
    f.apply(SetWidthCue{4, cue});
    const auto annotated = f.state();
    CHECK(f.gaps(1, 9) == std::vector<Frame>{2, 3, 4, 5, 6, 7, 8});
    CHECK(f.read<Guides>(References{4}).cue == cue);
    CHECK(f.sample(150'000).slot == Slot{});
    f.rejected(SetWidthCue{3, WidthCue{{0, 0}, 0}}, Error::InvalidGuide);
    f.rejected(SetWidthCue{1, cue}, Error::Protected);
    f.rejected(Hold{1, 1, 5}, Error::Protected);
    f.rejected(Retime{1, 9, Notation::Counts, {5, 4}}, Error::Protected);
    f.rejected(SetCell{4, Kind::Blank}, Error::Protected);
    f.apply(Undo{});
    CHECK(f.state() == before);
    f.apply(Redo{});
    CHECK(f.state() == annotated);
    f.apply(SetCell{4, Kind::Inbetween, 66});
    f.apply(Retime{1, 9, Notation::Counts, {5, 2, 2}});
    CHECK(f.read<Guides>(References{6}).cue == cue);
    CHECK(!f.state().rows[3].cue);
    CHECK(f.sample(250'000).slot == Slot{Kind::Inbetween, 66, 6});
    f.apply(SetWidthCue{6, {}});
    CHECK(!f.read<Guides>(References{6}).cue);
}

void sprite_boundaries() {
    sprite::Document sprite_doc(1, 1);
    Fixture f({target.document, target.revision, sprite_doc.layers().front().id});
    f.apply(Create{{1, 24}, 1234, 538});
    f.apply(Hold{1, 1, 4});
    f.apply(SetCell{5, Kind::Blank});
    f.apply(Hold{24, 21, 4});
    for (Frame i = 1; i < 24; ++i) sprite_doc.add_frame(1);
    sprite_doc.move_frame(sprite_doc.frames().back().id, 0);
    std::vector<sprite::FrameId> ids;
    for (const auto& frame : sprite_doc.frames()) ids.push_back(frame.id);
    const auto plan = f.read<SpritePlan>(PlanSprite{ids});
    CHECK(plan.start_ms == 0 && plan.times.size() == ids.size());
    CHECK(plan.holds.size() == 6 && plan.blank == std::vector{ids[4]});
    CHECK(plan.missing == std::vector<sprite::FrameId>(ids.begin() + 5, ids.begin() + 20));
    for (std::size_t i = 0; i < ids.size(); ++i) {
        CHECK(plan.times[i].frame == ids[i]);
        CHECK(plan.times[i].duration_ms == (i % 3 == 2 ? 41 : 42));
        sprite_doc.set_duration(plan.times[i].frame, plan.times[i].duration_ms);
    }
    for (const auto& hold : plan.holds)
        sprite_doc.link_cell(hold.destination, hold.source);
    CHECK(sprite_doc.total_duration_ms() == 1000);
    CHECK(sprite_doc.tile_count() == 0);
    for (std::uint64_t t = 0; t <= 1000; ++t) {
        const auto view = f.sample(1000 * t);
        const auto expected_index = t == 1000 ? 23 : 24 * t / 1000;
        const auto id = sprite_doc.frame_at_time(t, sprite::Playback::Once);
        CHECK(id == ids[expected_index]);
        CHECK(view.local == expected_index + 1);
        const auto src = sprite_doc.cell_source({id, f.context.live.layer});
        CHECK(src == (view.slot.source ? ids[view.slot.source - 1] : id));
    }
    CHECK(f.sample(41'666).local == 1 && f.sample(41'667).local == 2);
    CHECK(f.sample(83'000).local == 2 && f.sample(83'334).local == 3);
    f.rejected(PlanSprite{{1, 2, 3}}, Error::InvalidBinding);
    ids[8] = ids[5];
    f.rejected(PlanSprite{ids}, Error::InvalidBinding);
    ids[8] = 0;
    f.rejected(PlanSprite{ids}, Error::InvalidBinding);
}

void drift() {
    constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
    for (const Rate rate : std::array{Rate{24, 1}, Rate{24000, 1001}, Rate{30000, 1001},
                                     Rate{60, 1}, Rate{1000, 1}, Rate{1, 1}}) {
        Fixture f;
        constexpr Frame length = 37;
        f.apply(Create{{13, 12 + length, rate}, 1, 1, false, sprite::Playback::Loop});
        CHECK(f.gaps(1, length).size() == length - 2);
        // Independent oracle at the instant just before and just after each
        // transition. Do not repeat a loop rounded to integer microseconds.
        const auto period = std::uint64_t{1'000'000} * rate.denominator;
        for (std::uint64_t k = 1; k <= 100'000; ++k) {
            const auto t = (k * period + rate.numerator - 1) / rate.numerator;
            CHECK(f.sample(t - 1).local == 1 + (k - 1) % length);
            CHECK(f.sample(t).local == 1 + k % length);
        }
        const auto reduced = maximum % (length * period);
        CHECK(f.sample(maximum).local == 1 + (reduced * rate.numerator / period) % length);
        const auto first = (12 * period + rate.numerator - 1) / rate.numerator;
        const auto stop = (49 * period + rate.numerator - 1) / rate.numerator;
        f.rejected(Sample{first - 1, Clock::Sequence}, Error::InvalidRange);
        CHECK(f.sample(first, Clock::Sequence).local == 1);
        CHECK(f.sample(stop - 1, Clock::Sequence).local == length);
        f.rejected(Sample{stop, Clock::Sequence}, Error::InvalidRange);
        f.rejected(Sample{maximum, Clock::Sequence}, Error::InvalidRange);
    }

    // Quantizing each shot from zero would accumulate an error at every cut.
    Fixture sequence;
    const Rate rate{24000, 1001};
    sequence.apply(Create{{1, 7, rate}, 1, 2});
    std::uint64_t total_ms = 0;
    const PlanSprite plan{{9, 31, 7, 18, 29, 5, 17}, Clock::Sequence};
    for (Frame cut = 0; cut < 10'000; ++cut) {
        if (cut) sequence.apply(Conform{{cut * 7 + 1, cut * 7 + 7, rate}});
        const auto segment = sequence.read<SpritePlan>(plan);
        CHECK(segment.start_ms == total_ms);
        for (Frame i = 0; i < 7; ++i) {
            const auto duration = segment.times[i].duration_ms;
            CHECK(duration == 41 || duration == 42);
            total_ms += static_cast<std::uint64_t>(duration);
            CHECK(total_ms == (std::uint64_t{cut * 7 + i + 1} * 1001 + 23) / 24);
        }
    }
    CHECK(total_ms == 2'919'584);

    Fixture hi;
    hi.apply(Create{{max_frame - 1, max_frame, {1'000'000, 1'000'000}}, 1, 2});
    const auto end = std::uint64_t{max_frame} * 1'000'000;
    CHECK(hi.sample(end - 1, Clock::Sequence).sequence == max_frame);
    hi.rejected(Sample{end, Clock::Sequence}, Error::InvalidRange);
    const auto final = hi.read<SpritePlan>(PlanSprite{{2, 3}, Clock::Sequence});
    CHECK(final.start_ms == end / 1000 - 2000 && final.times.back().duration_ms == 1000);
    CHECK(hi.sample(maximum).local == 2);
}

void keyed_interval() {
    Fixture f;
    f.apply(Create{{200, 223}, 74, 74});
    for (Frame key : {5u, 12u, 20u}) f.apply(SetCell{key, Kind::Key, 600 + key});
    CHECK(f.gaps(5, 12) == std::vector<Frame>{6, 7, 8, 9, 10, 11});
    f.apply(Hold{5, 5, 2});
    f.apply(SetCell{8, Kind::Manual, 300});
    CHECK(f.gaps(5, 12) == std::vector<Frame>{7, 9, 10, 11});
    f.apply(SetCell{9, Kind::Inbetween, 508});
    f.apply(SetCell{18, Kind::Inbetween, 508});
    const auto initial = f.state();
    const auto obsolete = f.request(SetCell{9, Kind::Inbetween, 700});
    f.apply(Hold{5, 5, 3});
    auto held = initial;
    held.rows[6] = {Kind::Hold, 605, 5};
    CHECK(f.state() == held);
    f.rejected(SetCell{6, Kind::Inbetween, 71}, Error::Protected);
    f.rejected(SetCell{8, Kind::Inbetween, 72}, Error::Protected);
    f.rejected(SetCell{12, Kind::Blank}, Error::Protected);
    f.rejected(Hold{5, 5, 4}, Error::Protected);
    f.rejected(Retime{5, 12, Notation::Counts, {2, 1, 4, 1}}, Error::Protected);
    f.rejected(Gaps{5, 20}, Error::InvalidInterval);
    f.rejected(Gaps{12, 5}, Error::InvalidInterval);
    f.rejected(Gaps{5, 11}, Error::InvalidInterval);
    f.rejected(Gaps{5, 25}, Error::InvalidRange);
    f.context.origin = Origin::Assistant;
    CHECK(f.sheet.invoke(f.context, obsolete).error == Error::Stale);
    f.apply(SetCell{9, Kind::Inbetween, 700});
    auto updated = held;
    updated.rows[8].drawing = 700;
    CHECK(f.state() == updated); // including the other use of drawing 508
    CHECK(f.gaps(5, 12) == std::vector<Frame>{10, 11});
    f.context.origin = Origin::Human;
    f.apply(Undo{});
    CHECK(f.state() == held);
    f.apply(Undo{});
    CHECK(f.state() == initial);
    CHECK(f.sheet.invoke(f.context, obsolete).error == Error::Stale);
    f.apply(Redo{});
    f.apply(Redo{});
    CHECK(f.state() == updated);
    f.apply(Hold{9, 9, 2});
    f.rejected(SetCell{9, Kind::Inbetween, 940}, Error::Protected);
    f.apply(Hold{9, 9, 1});
    CHECK(f.state() == updated);
    f.apply(Retime{5, 12, Notation::Starts, {5, 8, 9, 11}});
    auto local = updated;
    local.rows[9] = {Kind::Hold, 700, 9};
    local.rows[10] = {Kind::Hold, 612, 12};
    CHECK(f.state() == local);
    f.apply(Undo{});
    CHECK(f.state() == updated);
}

void storyboard_changes() {
    Fixture a;
    a.apply(Create{{8, 12, {25, 1}}, 1, 8});
    a.apply(SetCell{3, Kind::Key, 99});
    const auto original = a.state();
    a.rejected(Conform{{8, 10}}, Error::Protected);
    a.apply(Conform{{8, 18, {25, 1}}});
    const auto longer = a.state();
    CHECK(longer.rows.size() == 11 && longer.rows[2] == original.rows[2]);
    CHECK(longer.rows.back() == Slot{Kind::Key, 8, 11});
    CHECK(a.gaps(3, 11) == std::vector<Frame>{4, 5, 6, 7, 8, 9, 10});
    a.apply(Undo{});
    CHECK(a.state() == original);
    a.apply(Redo{});
    a.apply(Hold{11, 9, 3});
    a.rejected(Conform{{8, 21}}, Error::Protected);
    a.apply(Hold{11, 11, 1});
    a.apply(Conform{original.range});
    CHECK(a.state() == original);

    Fixture b(target, shot + 1);
    b.apply(Create{{13, 15, {25, 1}}, 492, 492, true});
    const auto still = b.state();
    CHECK(a.sample(479'999, Clock::Sequence).local == 5);
    CHECK(b.sample(480'000, Clock::Sequence).local == 1);
    a.rejected(Sample{480'000, Clock::Sequence}, Error::InvalidRange);
    b.rejected(Sample{479'999, Clock::Sequence}, Error::InvalidRange);
    a.apply(Conform{longer.range});
    b.apply(Conform{{19, 21, {25, 1}}});
    CHECK(b.state().rows == still.rows);
    CHECK(a.sample(719'999, Clock::Sequence).local == 11);
    CHECK(b.sample(720'000, Clock::Sequence).local == 1);
    b.apply(Conform{{19, 27, {25, 1}}});
    CHECK(b.gaps(1, 9).empty() && b.sample(200'000).slot.drawing == 492);
    b.apply(Conform{{19, 19, {25, 1}}});
    CHECK(b.state().rows == std::vector<Slot>{{Kind::Key, 492, 1}});
    b.apply(Undo{});
    b.apply(Undo{});
    b.apply(Undo{});
    CHECK(b.state() == still);

    Fixture single;
    single.apply(Create{{1, 1}, 37, 37});
    CHECK(single.sample(123456).slot == Slot{Kind::Key, 37, 1});
    single.apply(Conform{{100, 103}});
    CHECK(single.gaps(1, 4) == std::vector<Frame>{2, 3});
    single.apply(Conform{{100, 100}});
    CHECK(single.state().rows.size() == 1);
}

void all_short_timings() {
    // All nontrivial compositions of a nine-frame shot. The two input
    // notations must agree on every row, including the keyed closing frame.
    constexpr Frame length = 9;
    for (unsigned mask = 1; mask < (1u << (length - 1)); ++mask) {
        std::vector<Frame> counts, starts{1};
        for (Frame boundary = 1; boundary < length; ++boundary) {
            if (mask & (1u << (boundary - 1))) {
                counts.push_back(boundary + 1 - starts.back());
                starts.push_back(boundary + 1);
            }
        }
        counts.push_back(length + 1 - starts.back());
        Fixture f;
        f.apply(Create{{100, 108}, 100, 99 + counts.size()});
        for (Frame i = 1; i + 1 < counts.size(); ++i)
            f.apply(SetCell{i + 1, Kind::Inbetween, 100 + i});
        const auto original = f.state();
        const bool changed = f.send(Retime{1, length, Notation::Counts, counts}).changed;
        const auto timed = f.state();
        const auto runs = f.read<std::vector<Run>>(Timing{});
        CHECK(runs.size() == counts.size());
        Frame frame = 1;
        for (std::size_t i = 0; i < counts.size(); ++i) {
            CHECK(runs[i].first == starts[i] && runs[i].count == counts[i]);
            CHECK(runs[i].drawing == 100 + i);
            Frame anchors = 0;
            for (Frame j = 0; j < counts[i]; ++j, ++frame) {
                const auto& row = timed.rows[frame - 1];
                CHECK(row.drawing == 100 + i);
                CHECK(row.source >= starts[i] && row.source < starts[i] + counts[i]);
                CHECK(timed.rows[row.source - 1].drawing == row.drawing);
                CHECK(timed.rows[row.source - 1].kind != Kind::Hold);
                anchors += (row.kind != Kind::Hold);
            }
            CHECK(anchors == 1);
        }
        CHECK(frame == length + 1);
        CHECK(timed.rows.front() == original.rows.front());
        CHECK(timed.rows.back() == original.rows.back());
        if (changed) f.apply(Undo{});
        CHECK(f.state() == original);
        CHECK(f.send(Retime{1, length, Notation::Starts, starts}).changed == changed);
        CHECK(f.state() == timed);
        CHECK(!f.send(Retime{1, length, Notation::Counts, counts}).changed);
    }
}

void validation() {
    Fixture f;
    f.send(Inspect{}, Error::NoSheet);
    f.send(SetCell{1, Kind::Inbetween, 1}, Error::NoSheet);
    f.send(Undo{}, Error::NoHistory);
    f.send(Redo{}, Error::NoHistory);
    f.send(Create{{0, 8}, 1, 2}, Error::InvalidRange);
    f.send(Create{{8, 7}, 1, 2}, Error::InvalidRange);
    f.send(Create{{1, max_frame}, 1, 2}, Error::Limit);
    f.send(Create{{1, Sheet::max_rows + 1}, 1, 2}, Error::Limit);
    f.send(Create{{1, 2}, 1, 0}, Error::InvalidDrawing);
    f.send(Create{{1, 1}, 2, 3}, Error::InvalidDrawing);
    f.send(Create{{1, 7}, 2, 3, true}, Error::InvalidDrawing);
    f.send(Create{{1, 7}, 2, 3, false, static_cast<sprite::Playback>(7)}, Error::InvalidTiming);
    for (Rate rate : std::array{Rate{0, 1}, Rate{1, 0}, Rate{1, 2}, Rate{1001, 1},
                                Rate{1'000'001, 3'000}, Rate{max_frame, max_frame}})
        f.send(Create{{1, 3, rate}, 1, 2}, Error::InvalidRate);
    CHECK(f.sheet.revision() == 0);
    f.apply(Create{{1, Sheet::max_rows}, 4, 9});
    CHECK(f.gaps(1, Sheet::max_rows).size() == Sheet::max_rows - 2);
    f.rejected(Create{{1, 5}, 2, 3}, Error::AlreadyExists);
    f.rejected(SetCell{0, Kind::Inbetween, 6}, Error::InvalidRange);
    f.rejected(SetCell{5, Kind::Hold, 2}, Error::InvalidCell);
    f.rejected(SetCell{5, static_cast<Kind>(77), 2}, Error::InvalidCell);
    f.rejected(SetCell{5, Kind::Blank, 2}, Error::InvalidDrawing);
    f.rejected(SetCell{5, Kind::Key, 0}, Error::InvalidDrawing);
    f.rejected(Hold{1, 1, 0}, Error::InvalidRange);
    f.rejected(Hold{1, 2, 3}, Error::InvalidRange);
    f.rejected(Hold{1, 1, max_frame}, Error::InvalidRange);
    f.rejected(Hold{Sheet::max_rows, Sheet::max_rows, 2}, Error::InvalidRange);
    f.rejected(Hold{1, 1, Sheet::max_rows}, Error::Protected);
    f.rejected(Conform{{1, 1}}, Error::Protected);
    f.rejected(Conform{{4, 5, {1, 0}}}, Error::InvalidRate);
    f.rejected(Gaps{0, 2}, Error::InvalidRange);
    f.rejected(SetWidthCue{max_frame, {}}, Error::InvalidRange);
    f.rejected(References{0}, Error::InvalidRange);
    f.rejected(Sample{0, static_cast<Clock>(7)}, Error::InvalidTiming);
    f.rejected(Retime{1, 3, static_cast<Notation>(7), {3}}, Error::InvalidTiming);
    f.rejected(Retime{2, 4, Notation::Starts, {}}, Error::InvalidTiming);
    f.apply(Undo{});
    f.send(Inspect{}, Error::NoSheet);
    f.apply(Redo{});
    CHECK(f.state().range.last == Sheet::max_rows);
}

void guards_and_history() {
    Fixture f;
    const Create create{{91, 97}, 5, 2};
    const auto initial = f.request(create);
    f.context.access = Access::Read;
    f.send(create, Error::Denied);
    f.context.access = Access::Edit;
    f.context.drawing = true;
    f.send(create, Error::Busy);
    f.context.drawing = false;
    f.context.locked = true;
    f.send(create, Error::Locked);
    f.context.locked = false;
    for (auto wrong : {Target{0, 11, 92}, Target{700, 11, 0}, Target{701, 11, 92},
                       Target{700, 12, 92}, Target{700, 11, 10}}) {
        auto req = initial;
        req.expected = wrong;
        const auto reason = !wrong.document || !wrong.layer ? Error::InvalidTarget : Error::Stale;
        CHECK(f.sheet.invoke(f.context, req).error == reason);
        if (wrong.document != target.document || wrong.layer != target.layer) {
            auto other = f.context;
            other.live = wrong;
            CHECK(f.sheet.invoke(other, req).error == reason);
        }
    }
    auto req = initial;
    req.shot = 0;
    CHECK(f.sheet.invoke(f.context, req).error == Error::InvalidTarget);
    req.shot = shot + 1;
    CHECK(f.sheet.invoke(f.context, req).error == Error::Stale);
    req = initial;
    req.version = 2;
    CHECK(f.sheet.invoke(f.context, req).error == Error::Unsupported);
    CHECK(f.sheet.revision() == 0);
    f.apply(create);
    CHECK(f.sheet.invoke(f.context, initial).error == Error::Stale);
    const auto old = f.request(Hold{1, 1, 3});
    ++f.context.live.revision;
    CHECK(f.sheet.invoke(f.context, old).error == Error::Stale);
    f.context.origin = static_cast<Origin>(8);
    f.send(Inspect{}, Error::Denied);
    f.context.origin = Origin::Assistant;
    f.context.access = static_cast<Access>(8);
    f.send(Inspect{}, Error::Denied);
    f.context.access = Access::Read;
    f.rejected(Undo{}, Error::Denied);
    f.context.access = Access::Edit;
    f.context.drawing = true;
    f.rejected(Undo{}, Error::Busy);
    f.context.drawing = false;
    f.apply(Undo{});
    f.context.locked = true;
    f.send(Redo{}, Error::Locked);
    f.context.locked = false;
    f.apply(Redo{});
    f.apply(SetCell{3, Kind::Inbetween, 700});
    f.apply(Undo{});
    f.rejected(SetCell{1, Kind::Blank}, Error::Protected);
    f.apply(SetCell{3, Kind::Inbetween, 701});
    f.rejected(Redo{}, Error::NoHistory);
    f.context.origin = Origin::Automation;
    for (std::size_t i = 0; i < Sheet::max_history + 3; ++i)
        f.apply(SetCell{3, Kind::Inbetween, 1000 + i});
    CHECK(f.send(Inspect{}).undo == Sheet::max_history);
    const auto final = f.state();
    for (std::size_t i = 0; i < Sheet::max_history; ++i) f.apply(Undo{});
    f.rejected(Undo{}, Error::NoHistory);
    CHECK(f.state().rows[2].drawing == 1002);
    for (std::size_t i = 0; i < Sheet::max_history; ++i) f.apply(Redo{});
    CHECK(f.state() == final);
}

} // namespace

int main() {
    try {
        cell_states();
        hold_boundaries();
        cadence();
        timing_notation();
        registration();
        weight_cues();
        sprite_boundaries();
        drift();
        keyed_interval();
        storyboard_changes();
        all_short_timings();
        validation();
        guards_and_history();
#ifdef EXPOSURE_TEST_CATALOG
        test_operation_examples();
#endif
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
