// SPDX-License-Identifier: Apache-2.0
#include "product/slpj/fixture.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

namespace slopigment::studio::slpj::test {
namespace fs = std::filesystem;

namespace {
struct Scratch {
    fs::path path;
    explicit Scratch(const fs::path& root) {
        for (int i = 0; i < 32; ++i) {
            path = root / ("slpj-test-" + std::to_string(i));
            if (fs::create_directory(path)) return;
        }
        throw std::runtime_error("no test directory available");
    }
    ~Scratch() {
        std::error_code error;
        fs::remove(path / project::saved_name, error);
        fs::remove(path / project::recovery_name, error);
        fs::remove(path, error);
    }
};

Buffer read_back(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    CHECK(in);
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

void fixture(const fs::path& path, Bytes bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    CHECK(out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())));
    out.close();
    CHECK(out);
}

// A v2 checkpoint can coexist with its original, byte-exact, v1 baseline.
void upgrade(const fs::path& directory) {
    using namespace project;
    const auto main = directory / saved_name;
    const Project legacy{2, 1, 150, 9, 13, 71, {{9, true, 32123, "墨", {0,0,0,7, 0,0,0,0}}}};
    Buffer bytes;
    CHECK(project::encode(legacy, bytes) == Error::None);
    fixture(main, bytes);
    Opened active;
    CHECK(open_file({directory, 16, 71, Access::Replace}, Source::Saved, active) == Error::None);
    const auto& doc = active.session->document();
    CHECK(doc.target() == Target{16, 0, 9} && doc.layers().canvas(9).alpha(0,0) == 7 * 257);
    stroke(*active.session, 1, 0, 12345);
    const auto native = saved(doc);
    Snapshot next;
    CHECK(capture(*active.storage, *doc.snapshot(), next) == Error::None);
    CHECK(active.storage->publish(next, Destination::Recovery) == Error::None);
    active.storage.reset();
    {
        project::Session reader;
        Project old;
        CHECK(reader.open({directory, 17, 0}, Source::Saved, old) == Error::None);
        CHECK(old == legacy && reader.status().recovery_pending);
    }
    CHECK(open_file({directory, 18, 71, Access::Replace}, Source::Recovery, active) == Error::None);
    CHECK(read_back(main) == bytes && !active.storage->status().detached);
    const auto& resumed = active.session->document();
    CHECK(saved(resumed) == native && resumed.layers().last_layer_id() == 13);
    CHECK(capture(*active.storage, *resumed.snapshot(), next) == Error::None);
    CHECK(active.storage->publish(next, Destination::Saved) == Error::None);
    active.storage.reset();
    CHECK(open_file({directory, 19, 0}, Source::Saved, active) == Error::None);
    CHECK(saved(active.session->document()) == native && !fs::exists(directory / recovery_name));
}
} // namespace

void recovery(const char* executable) {
    using namespace project;
    project::Session probe;
    Buffer unused;
    if (probe.open_payload({}, Source::Saved, unused) == Error::Unsupported) {
        std::cout << "host file service unavailable, memory checks only\n";
        return;
    }
    Scratch temp(fs::absolute(executable).parent_path());
    const auto main = temp.path / saved_name;
    const auto candidate = temp.path / recovery_name;
    Buffer baseline, edit;
    Snapshot old;
    {
        project::Session writer;
        Buffer untouched{123};
        const auto e = writer.open_payload({temp.path, 10, 71, Access::Replace}, Source::Empty, untouched);
        CHECK(e == Error::None && untouched == Buffer{123});
        integration::Session s(10, 65, 2);
        stroke(s, 0, 0, 1);
        const auto& doc = s.document();
        const auto original = doc.snapshot();
        baseline = saved(doc);
        stroke(s, 64, 1, 12345);
        edit = saved(doc);
        CHECK(capture(writer, *original, old) == Error::None);
        auto corrupt = baseline;
        corrupt.back() ^= 4;
        const auto target = old.target();
        CHECK(writer.capture_native(std::move(corrupt), target, old) == Error::ChecksumMismatch);
        CHECK(writer.capture_native(saved(*original, 72), target, old) == Error::InvalidProjectId);
        CHECK(writer.capture_native(Buffer(baseline), {10, 1, 8}, old) == Error::Stale);
        CHECK(capture(writer, *original, old, {}, Structure::Pages) == Error::Unsupported);
        CHECK(old.target() == target);
        CHECK(writer.publish(old, Destination::Saved) == Error::None);
        const auto saved_file = read_back(main);
        CHECK(saved_file.size() == baseline.size() + 64);
        CHECK(std::equal(baseline.begin(), baseline.end(), saved_file.begin() + 64));
        Snapshot next;
        CHECK(capture(writer, *doc.snapshot(), next) == Error::None);
        CHECK(writer.publish(next, Destination::Recovery) == Error::None);
        CHECK(writer.publish(old, Destination::Saved) == Error::Stale);
        const auto cancel = [](void*, Phase step, std::size_t, std::size_t) noexcept {
            return step != Phase::Verified;
        };
        CHECK(writer.publish(next, Destination::Saved, {cancel}) == Error::Cancelled);
        CHECK(read_back(main) == saved_file && fs::exists(candidate));
    }
    {
        // A caller expecting full RGBA8 must not receive an empty surrogate.
        project::Session reader;
        Project v1;
        v1.project_id = 77;
        CHECK(reader.open({temp.path, 11, 0}, Source::Saved, v1) == Error::UnsupportedVersion);
        CHECK(v1.project_id == 77 && !reader.status().document);
    }
    {
        Opened saved_copy;
        CHECK(open_file({temp.path, 12, 71, Access::Replace}, Source::Saved, saved_copy) == Error::None);
        CHECK(saved_copy.storage->status().recovery_pending);
        const auto& doc = saved_copy.session->document();
        CHECK(saved(doc) == baseline && doc.target() == Target{12, 1, 1});
        Snapshot blocked;
        CHECK(capture(*saved_copy.storage, *doc.snapshot(), blocked) == Error::RecoveryPending);
        CHECK(saved_copy.storage->publish(old, Destination::Saved) == Error::Stale);
    }
    {
        const auto unchanged = read_back(main);
        Opened resumed;
        CHECK(open_file({temp.path, 13, 71, Access::Replace}, Source::Recovery, resumed) == Error::None);
        auto& s = *resumed.session;
        const auto& doc = s.document();
        CHECK(doc.target() == Target{13, 2, 1} && doc.undo_depth() == 0 && saved(doc) == edit);
        CHECK(read_back(main) == unchanged && fs::exists(candidate));
        stroke(s, 32, 1, 333);
        CHECK(s.undo().committed && saved(doc) == edit && s.redo().committed);
        edit = saved(doc);
        Snapshot final;
        CHECK(capture(*resumed.storage, *doc.snapshot(), final) == Error::None);
        CHECK(resumed.storage->publish(final, Destination::Saved) == Error::None);
        CHECK(!fs::exists(candidate) && !resumed.storage->status().dirty(5));
    }
    Opened live;
    CHECK(open_file({temp.path, 14, 0}, Source::Saved, live) == Error::None);
    CHECK(live.project_id == 71 && live.session->document().target().revision == 5);
    CHECK(saved(live.session->document()) == edit);
    live.storage.reset();
    {
        project::Session bound;
        Buffer payload;
        CHECK(bound.open_payload({temp.path, 15, 71, Access::Replace, edit.size()},
                                 Source::Saved, payload) == Error::None && payload == edit);
        auto budget = project::max_bytes;
        CHECK(bound.check_capture({15, 4, 1}, 1, budget) == Error::Stale);
        CHECK(bound.check_capture({15, 5, 1}, 1, budget) == Error::None && budget == edit.size());
        CHECK(bound.check_capture({15, 5, 2}, 1, budget) == Error::InvalidLayer);
        Snapshot stale;
        CHECK(capture(bound, *live.session->document().snapshot(), stale) == Error::Stale);
    }
    auto broken = read_back(main);
    broken.back() ^= 1;
    fixture(main, broken);
    const auto* original = live.session.get();
    CHECK(open_file({temp.path, 15, 71}, Source::Saved, live) == Error::ChecksumMismatch);
    CHECK(live.session.get() == original && !live.storage && saved(original->document()) == edit);
    fixture(main, unhex(SLPJ_V1));
    CHECK(open_file({temp.path, 15, 0}, Source::Saved, live) == Error::Unsupported);
    CHECK(live.session.get() == original && read_back(main) == unhex(SLPJ_V1));
    fixture(main, baseline); // plain .slpj without an envelope
    CHECK(open_file({temp.path, 15, 71, Access::Replace}, Source::Saved, live) == Error::None);
    CHECK(live.session->document().target() == Target{15, 0, 1} && saved(live.session->document()) == baseline);
    live.storage.reset();
    upgrade(temp.path);
#ifdef SLPJ_V3
    // A real mixed payload must retain the recovery interlock and revision
    // checks used for the ink format. Never publish an unverified candidate.
    constexpr auto id = 0x2011223344556677ULL;
    const auto initial = unhex(SLPJ_V3);
    fixture(main,initial);
    CHECK(open_file({temp.path,31,id,Access::Replace},Source::Saved,live)==Error::None);
    stroke(*live.session,64,1,37211);
    const auto changed = saved(live.session->document(),id);
    CHECK(changed!=initial && changed[4]==3);
    std::optional<core::RasterSnapshot> copy;
    CHECK(freeze(live.session->document(),copy)==Error::None);
    Snapshot next;
    CHECK(capture(*live.storage,*copy,next)==Error::None);
    CHECK(live.storage->publish(next,Destination::Recovery)==Error::None);
    live.storage.reset();
    CHECK(read_back(main)==initial);
    CHECK(open_file({temp.path,32,id,Access::Replace},Source::Saved,live)==Error::None);
    CHECK(live.storage->status().recovery_pending && saved(live.session->document(),id)==initial);
    CHECK(freeze(live.session->document(),copy)==Error::None);
    CHECK(capture(*live.storage,*copy,next)==Error::RecoveryPending);
    live.storage.reset();
    CHECK(open_file({temp.path,33,id,Access::Replace},Source::Recovery,live)==Error::None);
    CHECK(read_back(main)==initial && live.session->document().target()==Target{33,1,7});
    CHECK(saved(live.session->document(),id)==changed);
    CHECK(freeze(live.session->document(),copy)==Error::None);
    CHECK(capture(*live.storage,*copy,next)==Error::None);
    CHECK(live.storage->publish(next,Destination::Saved)==Error::None);
    live.storage.reset();
    CHECK(!fs::exists(candidate));
    CHECK(open_file({temp.path,34,0},Source::Saved,live)==Error::None);
    CHECK(saved(live.session->document(),id)==changed && !live.session->document().undo_depth());
#endif
    std::cout << "native save, cancel, checkpoint, recovery, reopen, raw import and v1 upgrade passed\n";
}
} // namespace slopigment::studio::slpj::test
