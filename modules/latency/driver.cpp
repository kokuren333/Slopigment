// SPDX-License-Identifier: Apache-2.0
#include "modules/latency/module.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace slopigment::studio::latency {
void regressions();

namespace {
constexpr std::array traces{Trace::Contact, Trace::Ramp, Trace::ShortLines, Trace::Cancel,
                            Trace::LineDense, Trace::LineSparse, Trace::CurveDense,
                            Trace::CurveSparse, Trace::CurveThin};
constexpr std::array profiles{Profile::Normal, Profile::Light, Profile::Firm};

template<class T, std::size_t N>
T parse(std::string_view arg, const std::array<T, N>& choices) {
    for (auto value : choices) if (arg == name(value)) return value;
    throw std::invalid_argument("unknown trace or pressure profile");
}

unsigned repetitions(std::string_view arg) {
    unsigned n{};
    const auto end = arg.data() + arg.size();
    const auto [ptr, error] = std::from_chars(arg.data(), end, n);
    if (error != std::errc{} || ptr != end || !n || n > 100)
        throw std::invalid_argument("repetitions must be in 1..100");
    return n;
}

void target(Target t) {
    std::cout << R"({"document":)" << t.document << R"(,"revision":)" << t.revision
              << R"(,"layer":)" << t.layer << '}';
}

int report(Replay input) {
    const auto r = replay(input);
    std::cout << R"({"trace":")" << name(input.trace) << R"(","profile":")" << name(input.profile)
              << R"(","before":)";
    target(r.before);
    std::cout << R"(,"after":)";
    target(r.after);
    std::cout << R"(,"packets":)" << r.packets << R"(,"ignored":)" << r.ignored
              << R"(,"zero":)" << r.zero << R"(,"missing":)" << r.missing
              << R"(,"marks":)" << r.marks << R"(,"missed_tips":)" << r.missed_tips
              << R"(,"commits":)" << r.commits << R"(,"tiles":)" << r.tiles
              << R"(,"ink_pixels":)" << r.ink_pixels << R"(,"alpha_checksum":")" << r.alpha_checksum << '"'
              << R"(,"undo_depth":)" << r.undo_depth << R"(,"redo_depth":)" << r.redo_depth
              << R"(,"first_mismatch":)";
    if (r.first_mismatch) std::cout << *r.first_mismatch;
    else std::cout << "null";
    std::cout << R"(,"onsets":[)";
    for (std::size_t i = 0; i < r.onsets.size(); ++i) {
        if (i) std::cout << ',';
        const auto& s = r.onsets[i];
        std::cout << R"({"down_index":)" << s.down_index << R"(,"first_index":)" << s.first_index
                  << R"(,"raw":)" << s.raw << R"(,"alpha":)" << s.alpha
                  << R"(,"core_width_px":)" << s.core_width_px << '}';
    }
    std::cout << R"(],"middle_widths_px":[)";
    for (std::size_t i = 0; i < r.middle_widths_px.size(); ++i) {
        if (i) std::cout << ',';
        std::cout << r.middle_widths_px[i];
    }
    std::cout << "]}\n";
    return r.first_mismatch ? 1 : 0;
}

void measure(Benchmark command) {
    const auto f = fixture(command.input);
    const auto result = benchmark(command);
    const auto spacing = f.brush.spacing ? f.brush.spacing : std::max(1, f.brush.radius / 4);
    for (const auto& g : result.groups) {
        std::cout << name(command.input.trace) << ',' << name(command.input.profile) << ','
                  << f.width << ',' << f.height << ',' << f.ink_layers << ',' << f.brush.radius
                  << ',' << spacing << ',' << command.repetitions << ',' << result.packets_per_run
                  << ',' << name(g.phase) << ',' << g.samples << ',' << g.ignored << ',' << g.rejected
                  << ',' << g.damaged << ',' << g.committed << ',' << g.time.p50_us << ','
                  << g.time.p95_us << ',' << g.time.p99_us << ',' << g.time.max_us << ','
                  << g.mean_sum_us << '\n';
    }
}
} // namespace

int run(int argc, char** argv) {
    if (argc == 1) {
        regressions();
        std::cout << "PASS pen trace regressions\n";
        return 0;
    }
    const std::string_view mode = argv[1];
    if (mode == "--list" && argc == 2) {
        std::cout << operations_json();
        return 0;
    }
    if ((mode != "--bench" && mode != "--replay") || argc > 5 || (mode == "--replay" && argc == 5))
        throw std::invalid_argument("usage: wave_latency_test [--list | --replay [trace [profile]] | "
                                    "--bench [trace [profile [repetitions]]]]");
    Benchmark command;
    if (argc >= 3) command.input.trace = parse(argv[2], traces);
    if (argc >= 4) command.input.profile = parse(argv[3], profiles);
    if (argc == 5) command.repetitions = repetitions(argv[4]);
    if (mode == "--replay") return report(command.input);
    std::cout << std::fixed << std::setprecision(3)
              << "trace,profile,width_px,height_px,ink_layers,radius_px,spacing_px,repetitions,"
                 "packets_per_run,phase,n,ignored,rejected,damaged,committed,p50_us,p95_us,p99_us,"
                 "max_us,mean_sum_us\n";
    if (argc >= 3) measure(command);
    else for (auto trace : traces) {
        measure({{trace}});
        if (trace == Trace::ShortLines)
            for (auto profile : {Profile::Light, Profile::Firm}) measure({{trace, profile}});
    }
    return 0;
}
} // namespace slopigment::studio::latency

int main(int argc, char** argv) try {
    return slopigment::studio::latency::run(argc, argv);
} catch (const std::invalid_argument& e) {
    std::cerr << e.what() << '\n';
    return 2;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
