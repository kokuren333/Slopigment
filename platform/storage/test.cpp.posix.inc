// SPDX-License-Identifier: Apache-2.0
namespace fs = std::filesystem;
fs::path test_root;

struct Temp {
    fs::path path;
    Temp() {
        auto pattern = (test_root / "project-test-XXXXXX").string();
        CHECK(::mkdtemp(pattern.data()) != nullptr);
        path = pattern;
    }
    Temp(const Temp&) = delete;
    ~Temp() { fs::remove_all(path); }
    Binding bind(std::uint64_t document = 10, Access access = Access::Replace,
                 std::uint64_t project = 71) const {
        return {path, document, project, access};
    }
};

Buffer contents(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    Buffer bytes(fs::file_size(file));
    CHECK(input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())));
    return bytes;
}

void fixture(const fs::path& file, const Buffer& bytes) {
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    CHECK(output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())));
    output.close();
    CHECK(output);
}

Snapshot freeze(Session& session, const Project& p, std::uint64_t revision,
                std::uint64_t document = 10) {
    Snapshot snapshot;
    const Target target{document, revision, p.selected_id};
    CHECK(session.capture(p, target, false, Structure::Raster, snapshot) == Error::None);
    CHECK(snapshot.target() == target);
    return snapshot;
}

void initial(const Temp& temp, const Project& p, std::uint64_t revision = 1,
             Destination to = Destination::Saved) {
    Session session;
    auto empty = previous();
    CHECK(session.open(temp.bind(10, Access::Create, p.project_id), Source::Empty, empty) == Error::None);
    CHECK(empty == previous() && session.status().dirty(revision));
    CHECK(session.publish(freeze(session, p, revision), to) == Error::None);
    CHECK(session.status().dirty(revision) == (to == Destination::Recovery));
}

Status restored(const Temp& temp, Source from, const Project& p, std::uint64_t revision) {
    Session reader;
    Project opened;
    CHECK(reader.open(temp.bind(42, Access::Read, 0), from, opened) == Error::None);
    CHECK(opened == p);
    const auto state = reader.status();
    CHECK((from == Source::Saved ? state.saved : state.recovery) == revision);
    CHECK(state.dirty(revision) == (from == Source::Recovery));
    Snapshot denied;
    CHECK(reader.capture(opened, {42, revision, opened.selected_id}, false, Structure::Raster,
                         denied) == Error::Denied);
    return state;
}

Project revised() {
    auto p = sample();
    p.layers[1].rgba[0] ^= 0xf0;
    p.layers[1].opacity = 202;
    std::swap(p.layers[0], p.layers[1]);
    return p;
}

void writer_handoff() {
    for (bool legacy : {false, true}) {
        Temp temp;
        auto art = corners(257, 129, 3);
        art.project_id = 71;
        art.layers[0].name = art.layers[1].name = "描画";
        art.layers[2].name = "線画";
        art.last_layer_id = 20;
        if (legacy) fixture(temp.path / saved_name, save(art));
        else initial(temp, art, 0);
        const auto lines = art.layers.back();
        Snapshot old;
        {
            Session writer, competing;
            Project p;
            CHECK(writer.open(temp.bind(), Source::Saved, p) == Error::None && p == art);
            CHECK(!writer.status().dirty(0) && p.next_layer_id() == 21);
            old = freeze(writer, p, 7);
            CHECK(competing.open(temp.bind(11), Source::Saved, p) == Error::Busy && p == art);
        }
        const auto original = contents(temp.path / saved_name);
        {
            Session writer;
            Project p;
            CHECK(writer.open(temp.bind(11), Source::Saved, p) == Error::None && p == art);
            CHECK(check_proposal({11, 7, p.selected_id}, old.target(), false) == Verdict::Stale);
            CHECK(writer.publish(old, Destination::Saved) == Error::Stale);
            CHECK(contents(temp.path / saved_name) == original);
            p.last_layer_id = 3; // the three live IDs alone would pass the v1 codec
            Snapshot invalid;
            CHECK(writer.capture(p, {11, 1, p.selected_id}, false, Structure::Raster,
                                 invalid) == Error::InvalidLayer);
            p.last_layer_id = art.last_layer_id;
            p.layers[0].rgba[4] = 88;
            auto edit = freeze(writer, p, 1, 11);
            art = p;
            p.layers.clear(); // the pending save must own its immutable snapshot
            CHECK(writer.publish(edit, Destination::Saved) == Error::None);
            CHECK(!writer.status().dirty(1) && writer.status().dirty(2));
            CHECK(writer.publish(old, Destination::Recovery) == Error::Stale);
        }
        {
            Session writer;
            Project p;
            CHECK(writer.open(temp.bind(12), Source::Saved, p) == Error::None && p == art);
            CHECK(p.layers.back() == lines && p.next_layer_id() == 21);
            p.selected_id = p.last_layer_id = *p.next_layer_id();
            p.layers.push_back({21, true, 1234, "仕上げ", Buffer(p.width * p.height * 4)});
            p.layers.back().rgba[3] = 17;
            CHECK(writer.publish(freeze(writer, p, 2, 12), Destination::Saved) == Error::None);
            art = p;
        }
        CHECK(art.layers[2] == lines);
        restored(temp, Source::Saved, art, 2);
    }
}

template<class Callback> Progress observe(Callback& callback) {
    return {[](void* ptr, Phase phase, std::size_t written, std::size_t total) noexcept {
        return (*static_cast<Callback*>(ptr))(phase, written, total);
    }, &callback};
}

void reversed_saves() {
    for (bool additional : {false, true}) for (bool fail : {false, true}) {
        Temp temp;
        const auto second = revised();
        auto third = second;
        third.layers[1].rgba[3] = 99;
        {
            Session writer;
            Project p;
            CHECK(writer.open(temp.bind(), Source::Empty, p) == Error::None);
            auto early = freeze(writer, sample(), 1);
            auto later = freeze(writer, second, 2);
            auto extra = freeze(writer, third, 3);
            Status before;
            Buffer main, candidate;
            auto interleave = [&](Phase step, auto, auto) {
                if (step != Phase::Writing) return true;
                CHECK(writer.publish(later, Destination::Saved) == Error::None);
                if (additional) CHECK(writer.publish(extra, Destination::Recovery) == Error::None);
                before = writer.status();
                main = contents(temp.path / saved_name);
                if (additional) candidate = contents(temp.path / recovery_name);
                if (fail) {
                    // Only the old staging file remains. Damage its header while
                    // the old writer is paused after writing the first bytes.
                    for (const auto& entry : fs::directory_iterator(temp.path))
                        if (entry.path().extension() == ".tmp") fixture(entry.path(), {0});
                }
                return true;
            };
            CHECK(writer.publish(early, Destination::Saved, observe(interleave)) ==
                  (fail ? Error::ChecksumMismatch : Error::Stale));
            CHECK(writer.status() == before && before.saved == 2);
            CHECK(before.dirty(additional ? 3 : 2) == additional);
            CHECK(contents(temp.path / saved_name) == main);
            if (additional) CHECK(contents(temp.path / recovery_name) == candidate);
            else CHECK(!fs::exists(temp.path / recovery_name));
        }
        CHECK(restored(temp, Source::Saved, second, 2).recovery_pending == additional);
        if (additional) restored(temp, Source::Recovery, third, 3);
    }
}

// Synchronous death test. The parent waits for its test child to exit without
// unwinding. Nothing owns the directory lease when the fresh reader starts.
template<class Test>
void interrupt(Test test) {
    const auto pid = ::fork();
    CHECK(pid >= 0);
    if (!pid) {
        try { test(); } catch (...) { ::_exit(2); }
        ::_exit(3); // expected interruption point was never reached
    }
    int result{};
    pid_t ended;
    do { ended = ::waitpid(pid, &result, 0); } while (ended < 0 && errno == EINTR);
    CHECK(ended == pid && WIFEXITED(result) && WEXITSTATUS(result) == 71);
}

void interrupted_publication() {
    const auto before = sample();
    auto after = corners(257, 129, 3);
    after.project_id = 71;
    after.last_layer_id = before.last_layer_id;
    std::size_t tested = 0;
    for (const auto dest : {Destination::Saved, Destination::Recovery})
    for (bool first : {false, true})
    for (auto phase : {Phase::Writing, Phase::Verified, Phase::Replaced}) {
        Temp temp;
        if (!first) initial(temp, before, 1, dest);
        const auto file = temp.path / (dest == Destination::Saved ? saved_name : recovery_name);
        const auto other = temp.path / (dest == Destination::Saved ? recovery_name : saved_name);
        const auto prior = first ? Buffer{} : contents(file);
        const auto source = dest == Destination::Saved ? Source::Saved : Source::Recovery;
        interrupt([&] {
            Session writer;
            Project p;
            CHECK(writer.open(temp.bind(), first ? Source::Empty : source, p) == Error::None);
            Progress progress{[](void* ptr, Phase step, std::size_t offset, std::size_t size) noexcept {
                if (step == *static_cast<Phase*>(ptr) &&
                    (step != Phase::Writing || (offset > 1024 && offset < size))) ::_exit(71);
                return true;
            }, &phase};
            (void)writer.publish(freeze(writer, after, 2), dest, progress);
        });
        CHECK(!fs::exists(other));
        if (phase == Phase::Replaced) restored(temp, source, after, 2);
        else {
            if (first) {
                Session reader;
                Project p = before;
                CHECK(!fs::exists(file) && reader.open(temp.bind(), source, p) == Error::Missing);
                CHECK(p == before);
            } else {
                CHECK(contents(file) == prior);
                restored(temp, source, before, 1);
            }
            Session retry;
            Project p;
            CHECK(retry.open(temp.bind(), first ? Source::Empty : source, p) == Error::None);
            CHECK(retry.publish(freeze(retry, after, 2), dest) == Error::None);
        }
        restored(temp, source, after, 2);
        ++tested;
    }
    std::cout << "interrupted publications=" << tested << '\n';
}

void checkpoint_resume() {
    const auto baseline = sample();
    const auto first = revised();
    auto second = first;
    second.layers.back().rgba[0] = 34;
    for (unsigned trial = 0; trial < 3; ++trial) {
        for (bool normal : {false, true}) {
            Temp temp;
            initial(temp, baseline);
            const auto main = contents(temp.path / saved_name);
            auto edit = [&] {
                Session writer;
                Project p;
                CHECK(writer.open(temp.bind(11), Source::Saved, p) == Error::None && p == baseline);
                CHECK(writer.publish(freeze(writer, first, 2, 11), Destination::Recovery) == Error::None);
                CHECK(writer.status().saved == 1 && writer.status().dirty(2));
                auto unsaved = freeze(writer, second, 3, 11);
                if (!normal) ::_exit(71);
                CHECK(writer.publish(unsaved, Destination::Saved) == Error::None);
                CHECK(!writer.status().dirty(3) && !writer.status().recovery);
            };
            if (normal) {
                edit();
                CHECK(!restored(temp, Source::Saved, second, 3).recovery_pending);
                CHECK(!fs::exists(temp.path / recovery_name));
                continue;
            }
            interrupt(edit);
            CHECK(restored(temp, Source::Saved, baseline, 1).recovery_pending);
            const auto candidate = contents(temp.path / recovery_name);
            {
                Session writer;
                Project p;
                CHECK(writer.open(temp.bind(12), Source::Saved, p) == Error::None && p == baseline);
                Snapshot blocked;
                CHECK(writer.capture(second, {12, 3, second.selected_id}, false, Structure::Raster,
                                     blocked) == Error::RecoveryPending);
            }
            CHECK(restored(temp, Source::Recovery, first, 2).saved == 1);
            {
                Session writer;
                Project p;
                CHECK(writer.open(temp.bind(13), Source::Recovery, p) == Error::None && p == first);
                p.layers.back().rgba[0] = 34;
                CHECK(p == second && contents(temp.path / saved_name) == main);
                CHECK(contents(temp.path / recovery_name) == candidate);
                CHECK(writer.publish(freeze(writer, p, 3, 13), Destination::Saved) == Error::None);
            }
            CHECK(!restored(temp, Source::Saved, second, 3).recovery);
            CHECK(!fs::exists(temp.path / recovery_name));
        }
    }
}

void interval_replay() {
    for (auto interval : {0u, 2u, 4u, 8u}) {
        Temp temp;
        const auto baseline = sample();
        initial(temp, baseline, 0);
        auto edit = [](Project& p, unsigned t) { p.layers[1].rgba[t] = 250; };
        interrupt([&] {
            Session writer;
            Project p;
            CHECK(writer.open(temp.bind(), Source::Saved, p) == Error::None);
            unsigned last = 0;
            for (unsigned t = 1; t <= 7; ++t) {
                edit(p, t);
                if (!checkpoint_due(writer.status(), t, t - last, interval)) continue;
                CHECK(writer.publish(freeze(writer, p, t), Destination::Recovery) == Error::None);
                CHECK(!checkpoint_due(writer.status(), t, interval, interval));
                last = t;
            }
            ::_exit(71);
        });
        const auto count = interval ? (7u / interval) * interval : 0;
        const auto state = restored(temp, Source::Saved, baseline, 0);
        CHECK(state.recovery_pending == (count != 0));
        if (count) {
            Project expected = baseline;
            for (unsigned t = 1; t <= count; ++t) edit(expected, t);
            restored(temp, Source::Recovery, expected, count);
        } else CHECK(!fs::exists(temp.path / recovery_name));
        std::cout << "interval_ms=" << interval << " recovered_edits=" << count << "/7\n";
    }
}

void committed_only() {
    Temp temp;
    Project ink{5, 1, 72, 1, 1, 71, {{1, true, 65535, "筆", Buffer(20)}}};
    initial(temp, ink, 0);
    {
        Session writer;
        Project p;
        CHECK(writer.open(temp.bind(), Source::Saved, p) == Error::None);
        Canvas canvas(5, 1);
        const auto copy_ink = [&] {
            for (int x = 0; x < 5; ++x)
                p.layers[0].rgba[4 * static_cast<unsigned>(x) + 3] =
                    static_cast<std::uint8_t>(canvas.alpha(x, 0) / 257);
        };
        Stroke line(canvas, {});
        line.append(Sample{0, 0, 65535, true});
        line.finish();
        copy_ink();
        CHECK(ink != p);
        ink = p;
        auto snapshot = freeze(writer, ink, 1);
        Stroke trial(canvas, {});
        trial.append(Sample{4, 0, 65535, true});
        copy_ink();
        CHECK(p != ink && trial.active());
        CHECK(writer.capture(p, {10, 1, 1}, trial.active(), Structure::Raster, snapshot) == Error::Busy);
        CHECK(writer.publish(snapshot, Destination::Recovery) == Error::None);
        trial.cancel();
        copy_ink();
        CHECK(p == ink && !trial.active());
    }
    restored(temp, Source::Recovery, ink, 1);
}

void replay_operations() {
    const auto catalog = operations();
    std::vector<std::string_view> called;
    const auto run = [&](std::string_view id, Arguments args) {
        const auto it = std::ranges::find(catalog, id, &Operation::id);
        CHECK(it != catalog.end() && it->available && it->version == 1);
        CHECK(!it->purpose_ja.empty() && it->schema.starts_with("{\"in\":") &&
              it->schema.find("\"out\":") != std::string_view::npos &&
              it->schema.find("\"example\":") != std::string_view::npos);
        if (std::ranges::find(called, id) == called.end()) called.push_back(id);
        return invoke(it->id, it->version, args);
    };
    const auto art = revised();
    Buffer encoded;
    CHECK(invoke("project.encode", 0, Encode{art, encoded}) == Error::UnsupportedVersion);
    CHECK(invoke("project.unknown", 1, Encode{art, encoded}) == Error::Unsupported);
    CHECK(invoke("project.save", 1, Encode{art, encoded}) == Error::InvalidRequest && encoded.empty());
    CHECK(run("project.encode", Encode{art, encoded}) == Error::None && encoded == save(art));
    Project decoded;
    CHECK(run("project.decode", Decode{encoded, decoded}) == Error::None && decoded == art);
    std::optional<LayerId> id = 5;
    CHECK(run("project.next_layer_id", NextLayer{decoded, id}) == Error::None && id == art.next_layer_id());
    CHECK(operation_types().find(std::to_string(default_byte_limit)) != std::string_view::npos);
    CHECK(operation_types().find(std::to_string(max_bytes)) != std::string_view::npos);

    // Independent named C++ operations supply the byte-for-byte reference.
    Temp direct;
    Buffer checkpoint;
    {
        Session writer;
        CHECK(writer.open(direct.bind(), Source::Empty, decoded) == Error::None);
        const auto edit = freeze(writer, art, 2);
        CHECK(writer.publish(edit, Destination::Recovery) == Error::None);
        checkpoint = contents(direct.path / recovery_name);
        CHECK(writer.publish(edit, Destination::Saved) == Error::None);
    }
    for (unsigned replay = 0; replay < 2; ++replay) {
        Temp temp;
        Snapshot edit;
        {
            Session writer;
            CHECK(run("project.begin", Open{writer, temp.bind(), decoded}) == Error::None);
            Status state;
            CHECK(run("project.status", Inspect{writer, state}) == Error::None && state == writer.status());
            bool answer = false;
            CHECK(run("project.dirty", Dirty{state, 2, answer}) == Error::None && answer);
            answer = false;
            CHECK(run("project.checkpoint_due", Due{state, 2, 2000, 2000, answer}) == Error::None && answer);
            const Target target{10, 2, 7};
            for (auto kind : {Structure::Pages, Structure::Cels, Structure::Text, Structure::Masks,
                              Structure::Other, static_cast<Structure>(99)}) {
                CHECK(run("project.capture", Capture{writer, decoded, target, false, kind, edit}) ==
                      Error::Unsupported);
                CHECK(writer.capture(decoded, target, false, kind, edit) == Error::Unsupported);
            }
            CHECK(run("project.capture", Capture{writer, decoded, target, false, Structure::Raster,
                                                 edit}) == Error::None);
            CHECK(run("project.checkpoint", Publish{writer, edit}) == Error::None);
            CHECK(contents(temp.path / recovery_name) == checkpoint);
            CHECK(run("project.checkpoint", Publish{writer, edit}) == Error::None);
            CHECK(writer.status().dirty(2) && !fs::exists(temp.path / saved_name));
        }
        {
            Session resume;
            Project p;
            CHECK(run("project.recover", Open{resume, temp.bind(11), p}) == Error::None && p == art);
            CHECK(run("project.save", Publish{resume, edit}) == Error::Stale);
            CHECK(run("project.capture", Capture{resume, p, {11, 2, 7}, false, Structure::Raster,
                                                 edit}) == Error::None);
            CHECK(run("project.save", Publish{resume, edit}) == Error::None);
            auto reject_any_io = [](Phase, auto, auto) { return false; };
            CHECK(run("project.save", Publish{resume, edit, observe(reject_any_io)}) == Error::None);
            CHECK(!resume.status().dirty(2) && !fs::exists(temp.path / recovery_name));
            CHECK(contents(temp.path / saved_name) == contents(direct.path / saved_name));
        }
        Session reader;
        Project p;
        CHECK(run("project.reopen", Open{reader, temp.bind(12, Access::Read), p}) == Error::None && p == art);
    }
    CHECK(called.size() == catalog.size());
    std::cout << "called definitions=" << called.size() << "/" << catalog.size() << '\n';
}

void recovery_boundaries() {
    Temp temp, alternative;
    const auto p = sample();
    const auto updated = revised();
    initial(temp, p);
    initial(alternative, updated);
    const auto primary = temp.path / saved_name;
    const auto checkpoint = temp.path / recovery_name;
    const auto original = contents(primary);
    {
        Session writer;
        Project out;
        CHECK(writer.open(temp.bind(), Source::Saved, out) == Error::None);
        CHECK(writer.publish(freeze(writer, updated, 2), Destination::Recovery) == Error::None);
    }
    const auto candidate = contents(checkpoint);
    // Independent SHA-256 over the complete 192-byte primary of this fixture.
    constexpr std::array<std::uint8_t, 32> expected{
        0x85,0x33,0x8d,0xbc,0xb9,0xb5,0x24,0x3c,0xe1,0x7f,0x64,0x08,0x18,0x5e,0x47,0x65,
        0xee,0x3a,0x28,0x05,0x54,0x48,0xb6,0xa1,0x17,0x54,0x80,0xaf,0x26,0x00,0x35,0x67
    };
    CHECK(candidate.size() == 192 && std::equal(expected.begin(), expected.end(), candidate.begin() + 24));
    auto broken = candidate;
    broken[broken.size() - 5] ^= 1;
    fixture(checkpoint, broken);
    CHECK(restored(temp, Source::Saved, p, 1).recovery_error == Error::ChecksumMismatch);
    Session failed;
    auto output = previous();
    CHECK(failed.open(temp.bind(), Source::Recovery, output) == Error::ChecksumMismatch);
    CHECK(output == previous() && contents(primary) == original);
    broken = candidate;
    std::fill_n(broken.begin() + 24, 32, 0);
    fixture(checkpoint, broken);
    CHECK(failed.open(temp.bind(), Source::Recovery, output) == Error::UnsupportedVersion);
    CHECK(output == previous() && contents(primary) == original);
    fixture(checkpoint, candidate);
    // Truncated, missing and unrelated primaries must not silently adopt a
    // checkpoint. A detached candidate can be saved to another authorized slot.
    for (const auto& other : {Buffer{}, Buffer{1, 2, 3}, contents(alternative.path / saved_name)}) {
        if (other.empty()) fs::remove(primary);
        else fixture(primary, other);
        Session resume;
        CHECK(resume.open(temp.bind(), Source::Recovery, output) == Error::None && output == updated);
        CHECK(resume.status().detached && resume.status().dirty(2));
        Snapshot edit;
        CHECK(resume.capture(output, {10, 3, 7}, false, Structure::Raster, edit) == Error::Denied);
        Temp copy;
        initial(copy, output, 2);
        restored(copy, Source::Saved, updated, 2);
        CHECK(contents(checkpoint) == candidate);
        if (other.empty()) CHECK(!fs::exists(primary));
        else CHECK(contents(primary) == other);
    }
    fixture(primary, original);
    interrupt([&] {
        Session writer;
        Project recovered;
        CHECK(writer.open(temp.bind(), Source::Recovery, recovered) == Error::None);
        auto stop = [](Phase step, auto, auto) {
            if (step == Phase::Replaced) ::_exit(71);
            return true;
        };
        (void)writer.publish(freeze(writer, recovered, 2), Destination::Saved, observe(stop));
    });
    CHECK(contents(checkpoint) == candidate);
    const auto state = restored(temp, Source::Saved, updated, 2);
    CHECK(!state.recovery_pending && !state.recovery && state.recovery_error == Error::Stale);
    CHECK(failed.open(temp.bind(), Source::Recovery, output) == Error::Stale);
}

void file_failures() {
    Temp temp;
    const auto p = sample();
    const auto updated = revised();
    initial(temp, p);
    const auto primary = temp.path / saved_name;
    const auto before = contents(primary);
    auto out = previous();
    Session writer;
    CHECK(writer.open(temp.bind(0), Source::Saved, out) == Error::InvalidRequest);
    CHECK(writer.open(temp.bind(10, Access::Replace, 0), Source::Saved, out) == Error::InvalidProjectId);
    CHECK(writer.open(temp.bind(10, Access::Replace, 999), Source::Saved, out) == Error::InvalidProjectId);
    CHECK(writer.open(temp.bind(10, Access::Create), Source::Empty, out) == Error::Stale);
    auto small = temp.bind();
    small.byte_limit = save(p).size() - 1;
    CHECK(writer.open(small, Source::Saved, out) == Error::LimitExceeded);
    CHECK(out == previous() && contents(primary) == before);
    for (std::size_t i = 0; i < before.size(); ++i) {
        fixture(primary, {before.begin(), before.begin() + static_cast<std::ptrdiff_t>(i)});
        CHECK(writer.open(temp.bind(), Source::Saved, out) != Error::None && out == previous());
    }
    auto bad = before;
    for (auto& byte : bad) for (unsigned bit = 0; bit < 8; ++bit) {
        const auto mask = static_cast<std::uint8_t>(1u << bit);
        byte ^= mask;
        fixture(primary, bad);
        CHECK(writer.open(temp.bind(), Source::Saved, out) != Error::None && out == previous());
        byte ^= mask;
    }
    std::cout << "file prefixes=" << before.size() << " file bit changes=" << 8 * before.size() << '\n';
    fixture(primary, before);
    fs::rename(primary, temp.path / "other");
    fs::create_symlink("other", primary);
    CHECK(writer.open(temp.bind(), Source::Saved, out) == Error::Denied);
    fs::remove(primary);
    fs::rename(temp.path / "other", primary);
    CHECK(writer.open(temp.bind(), Source::Saved, out) == Error::None && out == p);
    Snapshot rejected;
    CHECK(writer.capture(updated, {11, 2, 7}, false, Structure::Raster, rejected) == Error::Stale);
    CHECK(writer.capture(updated, {10, 2, 9}, false, Structure::Raster, rejected) == Error::Stale);
    CHECK(writer.capture(previous(), {10, 2, 12}, false, Structure::Raster, rejected) == Error::InvalidProjectId);
    CHECK(writer.publish(freeze(writer, updated, 1), Destination::Saved) == Error::Stale);
    const auto next = freeze(writer, updated, 2);
    for (auto phase : {Phase::Writing, Phase::Verified}) {
        auto cancel = [phase](Phase step, auto, auto) { return step != phase; };
        CHECK(writer.publish(next, Destination::Saved, observe(cancel)) == Error::Cancelled);
        CHECK(contents(primary) == before && writer.status().saved == 1);
    }
    auto lose_stage = [&](Phase step, auto, auto) {
        if (step == Phase::Verified)
            for (const auto& entry : fs::directory_iterator(temp.path))
                if (entry.path().extension() == ".tmp") fs::remove(entry.path());
        return true;
    };
    CHECK(writer.publish(next, Destination::Saved, observe(lose_stage)) == Error::Missing);
    CHECK(contents(primary) == before && writer.status().saved == 1);
    CHECK(writer.publish(next, Destination::Saved) == Error::None);
    CHECK(!writer.status().dirty(2));
}

void legacy_conflict() {
    // Different eight-byte planes with the same CRC-32, generated from
    // synthetic bytes. A comparison of the trailing CRC alone would pass.
    auto a = sample(), b = a;
    a.layers[1].rgba = {0x39, 0x62, 0x3f, 0x0e, 0x8b, 0x3c, 0x66, 0x68};
    b.layers[1].rgba = {0x9d, 0xde, 0x9b, 0x91, 0x95, 0x42, 0xf0, 0xcc};
    const auto first = save(a), second = save(b);
    CHECK(first != second && std::equal(first.end() - 4, first.end(), second.end() - 4));
    for (bool legacy : {true, false}) {
        Temp source, replacement;
        if (legacy) {
            fixture(source.path / saved_name, first);
            fixture(replacement.path / saved_name, second);
        } else {
            initial(source, a, 0);
            initial(replacement, b, 0);
        }
        const auto original = contents(source.path / saved_name);
        const auto alternate = contents(replacement.path / saved_name);
        Project p;
        {
            Session writer;
            CHECK(writer.open(source.bind(), Source::Saved, p) == Error::None && p == a);
            auto changed = freeze(writer, revised(), 1);
            fixture(source.path / saved_name, alternate);
            CHECK(writer.publish(changed, Destination::Saved) == Error::Stale);
            CHECK(writer.publish(changed, Destination::Recovery) == Error::Stale);
            CHECK(contents(source.path / saved_name) == alternate && !fs::exists(source.path / recovery_name));
            fixture(source.path / saved_name, original);
            CHECK(writer.publish(changed, Destination::Recovery) == Error::None);
        }
        const auto candidate = contents(source.path / recovery_name);
        {
            Session checked;
            CHECK(checked.open(source.bind(11), Source::Recovery, p) == Error::None && p == revised());
            CHECK(!checked.status().detached);
            auto proposed = freeze(checked, p, 1, 11);
            fixture(source.path / saved_name, alternate);
            CHECK(checked.publish(proposed, Destination::Saved) == Error::Stale);
        }
        Session resumed;
        CHECK(resumed.open(source.bind(12), Source::Recovery, p) == Error::None && p == revised());
        CHECK(resumed.status().detached);
        CHECK(contents(source.path / saved_name) == alternate && contents(source.path / recovery_name) == candidate);
    }
}

void file_allocation_failures() {
    Temp temp;
    const auto binding = temp.bind();
    const auto p = sample();
    initial(temp, p);
    const auto before = contents(temp.path / saved_name);
    const auto old = previous();
    Project out = old;
    Session writer;
    const auto inject = [&](auto call, auto verify) {
        for (std::size_t i = 1; i <= 64; ++i) {
            const auto live = live_allocations;
            fail_after = i;
            const auto error = call();
            fail_after = 0;
            if (error == Error::None) return i - 1;
            CHECK(error == Error::OutOfMemory && live == live_allocations);
            CHECK(contents(temp.path / saved_name) == before);
            verify();
        }
        return std::size_t{0};
    };
    const auto reads = inject([&] { return writer.open(binding, Source::Saved, out); },
                              [&] { CHECK(out == old); });
    CHECK(reads && out == p);
    auto edit = freeze(writer, p, 1);
    const auto updated = revised();
    const auto captures = inject([&] {
        return writer.capture(updated, {10, 2, 7}, false, Structure::Raster, edit);
    }, [&] { CHECK(edit.target().revision == 1); });
    CHECK(captures && edit.target().revision == 2);
    CHECK(writer.publish(edit, Destination::Recovery) == Error::None);
    const auto recovery = contents(temp.path / recovery_name);
    const auto status = writer.status();
    const auto writes = inject([&] { return writer.publish(edit, Destination::Saved); }, [&] {
        CHECK(writer.status() == status && contents(temp.path / recovery_name) == recovery);
    });
    CHECK(writes && writer.status().saved == 2 && !writer.status().recovery);
    std::cout << "file allocation failures: open=" << reads << " capture=" << captures
              << " publish=" << writes << '\n';
}

void large_file(std::uint32_t w, std::uint32_t h, std::size_t layers, std::size_t limit) {
    using Clock = std::chrono::steady_clock;
    const auto ms = [](auto duration) { return std::chrono::duration<double, std::milli>(duration).count(); };
    Temp temp;
    auto binding = temp.bind(10, Access::Replace, 29);
    binding.byte_limit = limit;
    auto p = corners(w, h, layers);
    const auto start = Clock::now();
    {
        Session writer;
        CHECK(writer.open(binding, Source::Empty, p) == Error::None);
        CHECK(writer.publish(freeze(writer, p, 0), Destination::Saved) == Error::None);
    }
    const auto saved = Clock::now();
    p = {};
    binding.document = 11;
    {
        Session writer;
        const auto read_start = Clock::now();
        CHECK(writer.open(binding, Source::Saved, p) == Error::None);
        const auto opened = Clock::now();
        CHECK(p == corners(w, h, layers));
        p.layers[1].rgba[7] = 43;
        const auto reedit = Clock::now();
        auto edit = freeze(writer, p, 1, 11);
        p = {}; // keep only the snapshot while checking the previous file
        CHECK(writer.publish(edit, Destination::Saved) == Error::None);
        const auto updated = Clock::now();
        std::cout << "file " << w << 'x' << h << " layers=" << layers
                  << " bytes=" << fs::file_size(temp.path / saved_name)
                  << " save_ms=" << ms(saved - start) << " read_ms=" << ms(opened - read_start)
                  << " update_ms=" << ms(updated - reedit) << '\n';
    }
    binding.document = 12;
    Session reader;
    CHECK(reader.open(binding, Source::Saved, p) == Error::None && reader.status().saved == 1);
    CHECK(p.layers[1].rgba[7] == 43);
    p.layers[1].rgba[7] = 0;
    CHECK(p == corners(w, h, layers));
}

#ifdef PROJECT_IO_FAULTS
void io_faults() {
    for (const auto destination : {Destination::Saved, Destination::Recovery}) {
        Temp temp;
        initial(temp, sample());
        auto after = revised();
        {
            Session writer;
            Project p;
            CHECK(writer.open(temp.bind(), Source::Saved, p) == Error::None);
            CHECK(writer.publish(freeze(writer, after, 2), Destination::Recovery) == Error::None);
            after.layers[2].rgba[1] ^= 0xff;
            const auto next = freeze(writer, after, 3);
            const auto before = writer.status();
            const auto main = contents(temp.path / saved_name);
            const auto checkpoint = contents(temp.path / recovery_name);
            for (int fault : {0, 1, 2}) {
                if (fault == 0) fail_write = 2;
                if (fault == 1) fail_sync = 1;
                if (fault == 2) fail_rename = 1;
                CHECK(writer.publish(next, destination) == (fault == 0 ? Error::NoSpace : Error::Io));
                CHECK(writer.status() == before && contents(temp.path / saved_name) == main);
                CHECK(contents(temp.path / recovery_name) == checkpoint);
            }
            fail_sync = 2;
            CHECK(writer.publish(next, destination) == Error::Uncertain);
            CHECK(writer.status().uncertain && writer.status().dirty(3));
            CHECK(writer.publish(next, destination) == Error::Uncertain);
        }
        if (destination == Destination::Saved) restored(temp, Source::Saved, after, 3);
        else {
            restored(temp, Source::Saved, sample(), 1);
            restored(temp, Source::Recovery, after, 3);
        }
    }
    Temp temp;
    initial(temp, sample());
    {
        Session writer;
        Project out;
        CHECK(writer.open(temp.bind(), Source::Saved, out) == Error::None);
        lose_ack = true;
        CHECK(writer.publish(freeze(writer, revised(), 2), Destination::Saved) == Error::Uncertain);
        CHECK(writer.status().uncertain && writer.status().dirty(2));
    }
    {
        Session retry;
        Project out;
        CHECK(retry.open(temp.bind(11), Source::Saved, out) == Error::None && out == revised());
        fail_sync = 1;
        CHECK(retry.publish(freeze(retry, out, 2, 11), Destination::Saved) == Error::Uncertain);
    }
    restored(temp, Source::Saved, revised(), 2);
    std::cout << "injected I/O failures=10\n";
}
#endif
