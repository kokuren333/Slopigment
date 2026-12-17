// SPDX-License-Identifier: Apache-2.0
// Host-side file service. No platform types cross the Session boundary.
#include "modules/project/wire.hpp"
#include <bit>
#include <cerrno>
#include <cstdio>
#include <new>
#include <stdexcept>
#include <utility>
#if defined(SLOPIGMENT_POSIX_STORAGE)
#include "platform/storage/module.cpp.headers.inc"
#endif

namespace slopigment::studio::project {
using namespace wire;
namespace file_service {
#if defined(SLOPIGMENT_POSIX_STORAGE)
#include "platform/storage/module.cpp.posix.inc"
#else
constexpr bool file_support = false;
#endif
} // namespace file_service
using namespace file_service;

bool wire::storage_available() noexcept { return file_support; }

struct Session::File {
    Status status;
    std::size_t limit{};

    Error writable(std::uint64_t revision, LayerId last_layer_id) const noexcept {
        if (status.uncertain) return Error::Uncertain;
        if (status.access == Access::Read || status.detached) return Error::Denied;
        if (status.recovery_pending) return Error::RecoveryPending;
        if (revision < status.saved.value_or(0) || revision < status.recovery.value_or(0))
            return Error::Stale;
#if defined(SLOPIGMENT_POSIX_STORAGE)
        if (last_layer_id < std::max(saved.last_layer_id, recovery.last_layer_id))
            return Error::InvalidLayer;
#else
        (void)last_layer_id;
#endif
        return Error::None;
    }

#if defined(SLOPIGMENT_POSIX_STORAGE)
    Descriptor directory{-1};
    Record saved, recovery;
    Buffer legacy;

    Error load(Source source, Project* output, Buffer* raw) {
        const bool resume = source == Source::Recovery;
        Buffer bytes, payload;
        Project selected;
        // Read the selected record first so a read-only host can discover its ID.
        for (const bool candidate : {resume, !resume}) {
            auto& record = candidate ? recovery : saved;
            auto& error = candidate ? status.recovery_error : status.saved_error;
            error = read_record(directory.fd, candidate, status.project_id, limit, bytes, record,
                                output && candidate == resume && source != Source::Empty ? &selected : nullptr);
            if (source == Source::Empty) {
                if (error != Error::Missing) return error == Error::None ? Error::Stale : error;
            } else if (candidate == resume) {
                if (error != Error::None) return error;
                if (raw) {
                    // read_record already validated the entire payload. Both
                    // versions store the project ID at the same offset.
                    const auto offset = record.legacy ? 0 : prefix_size;
                    auto id = Bytes{bytes}.subspan(offset + 40);
                    read(id, status.project_id);
                    if (record.legacy && status.access != Access::Read) {
                        payload = bytes; // keep the writer's exact conflict baseline
                    } else {
                        bytes.erase(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(offset));
                        payload.swap(bytes);
                    }
                } else {
                    status.project_id = selected.project_id;
                }
            }
            if (record.legacy && status.access != Access::Read) legacy.swap(bytes);
        }
        if (saved.stamp) status.saved = saved.stamp->revision;
        if (recovery.stamp) {
            if (saved.related == recovery.stamp) {
                // A crash may have occurred after publishing the main but before
                // removing the old checkpoint. Never resurrect it automatically.
                if (resume) return Error::Stale;
                status.recovery_error = Error::Stale;
            } else {
                status.recovery = recovery.stamp->revision;
                status.detached = resume && (recovery.related != saved.stamp ||
                    recovery.last_layer_id < saved.last_layer_id ||
                    (!saved.stamp && status.saved_error != Error::Missing));
            }
        }
        status.recovery_pending = !resume && (status.recovery.has_value() ||
            (status.recovery_error != Error::Missing && status.recovery_error != Error::Stale));
        if (source != Source::Empty) {
            if (raw) raw->swap(payload);
            else *output = std::move(selected);
        }
        return Error::None;
    }

    // Serialize cooperating writers with a directory lease. Also check the
    // current pair before committing, including exact bytes for unversioned v1.
    Error recheck(std::uint64_t revision, Bytes payload) const {
        for (const bool candidate : {false, true}) {
            const auto& expected = candidate ? recovery : saved;
            Descriptor input(::openat(directory.fd, candidate ? recovery_name : saved_name, read_flags));
            if (input.fd < 0) {
                if (errno != ENOENT) return io_error();
                if (expected.stamp) return Error::Stale;
                continue;
            }
            if (!expected.stamp) return Error::Stale;
            Bytes compare = expected.legacy ? Bytes{legacy} : Bytes{};
            if (expected.stamp->revision == revision) {
                if (expected.legacy && !std::ranges::equal(compare, payload)) return Error::Stale;
                compare = payload;
            }
            Digest hash;
            const auto e = verify_file(input.fd, limit, expected.legacy, {}, compare, &hash);
            if (e != Error::None) return e == Error::ChecksumMismatch ? Error::Stale : e;
            if (hash != expected.stamp->hash) return Error::Stale;
        }
        return Error::None;
    }

    Error confirm_directory() noexcept {
        if (sync_file(directory.fd)) return Error::None;
        status.uncertain = true;
        return Error::Uncertain;
    }

    Error commit(std::uint64_t revision, LayerId last_layer_id, Bytes payload, bool candidate, Progress progress) {
        if (const auto e = writable(revision, last_layer_id); e != Error::None) return e;
        if (candidate && status.saved == revision) return Error::Stale;
        if ((candidate ? status.recovery : status.saved) == revision) {
            // Reconfirm durability on an exact retry after a lost acknowledgement.
            if (auto e = recheck(revision, payload); e != Error::None) return e;
            return confirm_directory();
        }
        if (!candidate && saved.stamp && status.access != Access::Replace) return Error::Denied;

        const auto base = status;
        Record next{Stamp{revision}, candidate ? saved.stamp : recovery.stamp, false, last_layer_id};
        const auto header = prefix(next, candidate, payload);
        const int dir = directory.fd;
        Staging stage{dir};
        if (auto e = stage.prepare(header, payload, progress); e != Error::None) return e;
        if (auto e = stage.verify(header, payload, &next.stamp->hash); e != Error::None) return e;
        const auto total = header.size() + payload.size();
        if (progress.proceed && !progress.proceed(progress.context, Phase::Verified, total, total))
            return Error::Cancelled;
        // A newer publication may have finished while the host was notified.
        if (status != base) return Error::Stale;
        if (auto e = recheck(revision, payload); e != Error::None) return e;
        if (progress.proceed) {
            if (auto e = stage.verify(header, payload); e != Error::None) return e;
        }
        if (::renameat(dir, stage.name, dir, candidate ? recovery_name : saved_name) != 0) {
            const auto e = io_error();
            if (stage.owns_name()) return e;
            status.uncertain = true;
            return Error::Uncertain;
        }
        stage.owned = false;
        if (progress.proceed) progress.proceed(progress.context, Phase::Replaced, total, total);
        // No allocating operations after replacement. An unconfirmed commit
        // must not be retried against the previous in-memory status.
        if (auto e = confirm_directory(); e != Error::None) return e;
        if (candidate) {
            recovery = next;
            status.recovery = revision;
            status.recovery_error = Error::None;
        } else {
            saved = next;
            status.saved = revision;
            status.saved_error = Error::None;
            Buffer{}.swap(legacy);
            if (recovery.stamp) {
                status.recovery.reset();
                if (::unlinkat(dir, recovery_name, 0) == 0) {
                    recovery = {};
                    status.recovery_error = sync_file(dir) ? Error::Missing : Error::Io;
                } else {
                    status.recovery_error = Error::Stale;
                }
            }
        }
        return Error::None;
    }
#endif
};

Error Session::start(const Binding& binding, Source source, Project* output,
                     std::vector<std::uint8_t>* raw) noexcept try {
#if defined(SLOPIGMENT_POSIX_STORAGE)
    if (file_) return Error::Busy;
    if (binding.directory.empty() || binding.directory.native().find('\0') != std::string::npos ||
        !binding.document || source > Source::Recovery || source < Source::Empty ||
        binding.access < Access::Read || binding.access > Access::Replace)
        return Error::InvalidRequest;
    if (!binding.project_id && binding.access != Access::Read) return Error::InvalidProjectId;
    if (source == Source::Empty && binding.access == Access::Read) return Error::Denied;
    if (binding.access == Access::Create && source != Source::Empty) return Error::Denied;
    auto next = std::make_shared<File>();
    next->directory.fd = ::open(binding.directory.c_str(), read_flags | O_DIRECTORY);
    if (next->directory.fd < 0) return io_error();
    const auto lock = binding.access == Access::Read ? LOCK_SH : LOCK_EX;
    if (::flock(next->directory.fd, lock | LOCK_NB) != 0)
        return errno == EWOULDBLOCK ? Error::Busy : io_error();
    next->status.document = binding.document;
    next->status.project_id = binding.project_id;
    next->limit = std::min(binding.byte_limit, max_bytes);
    next->status.access = binding.access;
    if (auto e = next->load(source, output, raw); e != Error::None) return e;
    file_ = std::move(next);
    return Error::None;
#else
    (void)binding; (void)source; (void)output; (void)raw;
    return Error::Unsupported;
#endif
} catch (const std::bad_alloc&) {
    return Error::OutOfMemory;
} catch (const std::length_error&) {
    return Error::LimitExceeded;
}

Status Session::status() const noexcept {
    return file_ ? file_->status : Status{};
}

Error Session::check_capture(Target target, LayerId last_issued, std::size_t& budget) const noexcept {
    if (!file_support) return Error::Unsupported;
    if (!file_ || file_->status.document != target.document) return Error::Stale;
    if (!target.layer || target.layer > last_issued) return Error::InvalidLayer;
    if (auto e = file_->writable(target.revision, last_issued); e != Error::None) return e;
    budget = std::min(budget, file_->limit);
    return Error::None;
}

Error Session::capture(const Project& project, Target target, bool drawing, Structure structures,
                       Snapshot& output) const noexcept {
    if (!file_support) return Error::Unsupported;
    if (!file_ || file_->status.document != target.document) return Error::Stale;
    if (drawing) return Error::Busy;
    if (structures != Structure::Raster) return Error::Unsupported;
    if (target.layer != project.selected_id) return Error::Stale;
    if (project.project_id != file_->status.project_id) return Error::InvalidProjectId;
    if (auto e = file_->writable(target.revision, project.last_layer_id); e != Error::None) return e;
    if (auto e = encode(project, output.bytes_, file_->limit); e != Error::None) return e;
    output.target_ = target;
    output.last_layer_id_ = project.last_layer_id;
    output.writer_ = file_;
    return Error::None;
}

Error Session::capture_native(std::vector<std::uint8_t>&& payload, Target target,
                              Snapshot& output) const noexcept {
    if (!file_support) return Error::Unsupported;
    if (!file_ || file_->status.document != target.document) return Error::Stale;
    Index index;
    if (auto e = inspect_native(payload, index, file_->limit, max_bytes); e != Error::None) return e;
    if (target.layer != index.selected_id) return Error::Stale;
    if (index.project_id != file_->status.project_id || index.project_id == target.document)
        return Error::InvalidProjectId;
    if (auto e = file_->writable(target.revision, index.last_layer_id); e != Error::None) return e;
    output.bytes_ = std::move(payload);
    output.target_ = target;
    output.last_layer_id_ = index.last_layer_id;
    output.writer_ = file_;
    return Error::None;
}

Error Session::publish(const Snapshot& snapshot, Destination destination, Progress progress) noexcept try {
#if defined(SLOPIGMENT_POSIX_STORAGE)
    if (!file_ || snapshot.writer_.lock() != file_ || snapshot.target_.document != file_->status.document)
        return Error::Stale;
    if (destination != Destination::Saved && destination != Destination::Recovery)
        return Error::InvalidRequest;
    return file_->commit(snapshot.target_.revision, snapshot.last_layer_id_, snapshot.bytes_,
                         destination == Destination::Recovery, progress);
#else
    (void)snapshot; (void)destination; (void)progress;
    return Error::Unsupported;
#endif
} catch (const std::bad_alloc&) {
    return Error::OutOfMemory;
} catch (const std::length_error&) {
    return Error::LimitExceeded;
}

} // namespace slopigment::studio::project
