// SPDX-License-Identifier: Apache-2.0
#include "modules/project/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <new>
#include <string_view>
#include <utility>
#include "test.cpp.headers.inc"
// Optional Linux link-time faults. The ordinary CTest executable uses the
// real calls throughout. No fault switches or alternate I/O are in the library.
#ifdef PROJECT_IO_FAULTS
namespace {
int fail_sync{}, fail_rename{}, fail_write{};
bool lose_ack{};
}
extern "C" int __real_fsync(int);
extern "C" int __wrap_fsync(int fd) {
    if (fail_sync && !--fail_sync) { errno = EIO; return -1; }
    return __real_fsync(fd);
}
extern "C" int __real_renameat(int, const char*, int, const char*);
extern "C" int __wrap_renameat(int from, const char* old_name, int to, const char* new_name) {
    if (fail_rename && !--fail_rename) { errno = EIO; return -1; }
    const auto result = __real_renameat(from, old_name, to, new_name);
    if (result == 0 && std::exchange(lose_ack, false)) { errno = EIO; return -1; }
    return result;
}
extern "C" ssize_t __real_write(int, const void*, std::size_t);
extern "C" ssize_t __wrap_write(int fd, const void* bytes, std::size_t count) {
    if (fail_write && !--fail_write) { errno = ENOSPC; return -1; }
    return __real_write(fd, bytes, count);
}
#endif

#include "modules/project/test_support_project.hpp"
namespace slopigment::studio::project {
namespace {
#include "test.cpp.posix.inc"
}
}
int main(int argc, char** argv) try {
    using namespace slopigment::studio::project;
    test_root = std::filesystem::absolute(argv[0]).parent_path();
    if (argc == 2 && std::string_view(argv[1]) == "--large") {
        large_file(1920, 1080, 2, default_byte_limit);
        large_file(4096, 4096, 4, default_byte_limit);
        large_file(4096, 4096, 8, max_bytes);
        return 0;
    }
    CHECK(argc == 1);
    writer_handoff();
    reversed_saves();
    interrupted_publication();
    checkpoint_resume();
    interval_replay();
    committed_only();
    replay_operations();
    recovery_boundaries();
    file_failures();
    legacy_conflict();
    file_allocation_failures();
#ifdef PROJECT_IO_FAULTS
    io_faults();
#endif
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
