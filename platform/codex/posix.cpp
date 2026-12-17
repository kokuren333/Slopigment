// SPDX-License-Identifier: Apache-2.0
#include "platform/codex/process.hpp"
#include "platform/codex/npm.hpp"
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <pthread.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include <thread>
#include <utility>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace slopigment::studio::codex::native {
namespace {
bool runnable(const fs::path& file) {
    std::error_code ec;
    return fs::is_regular_file(file,ec) && access(file.c_str(),X_OK) == 0;
}

struct Descriptor {
    int fd{-1};
    void reset() { if (fd >= 0) close(std::exchange(fd,-1)); }
    ~Descriptor() { reset(); }
};

void channel(Descriptor& reader, Descriptor& writer) {
    int fds[2]{};
    if (pipe(fds)) throw Error::Local;
    reader.fd = fds[0];
    writer.fd = fds[1];
    for (auto* end : {&reader,&writer}) {
        // A graphical launcher may start with one or more stdio fds closed.
        if (end->fd <= STDERR_FILENO) {
            const auto fd = fcntl(end->fd,F_DUPFD_CLOEXEC,3);
            if (fd < 0) throw Error::Local;
            end->reset();
            end->fd = fd;
        } else if (fcntl(end->fd,F_SETFD,FD_CLOEXEC)) throw Error::Local;
    }
}

// An early CLI exit must not terminate the drawing application. Block only
// this worker's SIGPIPE and consume only a signal caused by its own write.
struct PipeSignal {
    sigset_t blocked{}, previous{};
    PipeSignal() {
        sigemptyset(&blocked);
        sigaddset(&blocked,SIGPIPE);
        if (pthread_sigmask(SIG_BLOCK,&blocked,&previous)) throw Error::Local;
    }
    ~PipeSignal() {
        if (!sigismember(&previous,SIGPIPE)) {
            sigset_t pending{};
            if (!sigpending(&pending) && sigismember(&pending,SIGPIPE)) {
                int ignored{};
                sigwait(&blocked,&ignored);
            }
        }
        pthread_sigmask(SIG_SETMASK,&previous,nullptr);
    }
};

class Child final : public Process {
    Descriptor input_, output_;
    pid_t pid_{-1};

    void ready(int fd, short event) {
        pollfd io{fd,event,0};
        for (;;) {
            budget_.check();
            const auto result = poll(&io,1,20);
            if (result > 0) return;
            if (result < 0 && errno != EINTR) throw Error::Local;
        }
    }
public:
    Child(const fs::path& exe, const Arguments& args, const fs::path& dir, Budget budget)
        : Process(budget) {
        // No shell, inherited agent settings, API keys or workspace paths.
        // The CLI itself manages login in its usual home.
        Arguments env{"PATH=/usr/bin:/bin","LANG=C.UTF-8","TMPDIR="+dir.string()};
        for (auto name : {"HOME","CODEX_HOME"})
            if (const char* v = std::getenv(name)) env.push_back(std::string(name)+"="+v);
        std::vector<char*> vars, argv{const_cast<char*>(exe.c_str())};
        for (auto& value : env) vars.push_back(value.data());
        vars.push_back(nullptr);
        for (auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
        argv.push_back(nullptr);

        Descriptor source, sink;
        channel(source,input_);
        channel(output_,sink);
        if (fcntl(input_.fd,F_SETFL,O_NONBLOCK) || fcntl(output_.fd,F_SETFL,O_NONBLOCK))
            throw Error::Local;
        posix_spawn_file_actions_t actions;
        posix_spawnattr_t attr;
        if (posix_spawn_file_actions_init(&actions)) throw Error::Local;
        if (posix_spawnattr_init(&attr)) {
            posix_spawn_file_actions_destroy(&actions);
            throw Error::Local;
        }
        short flags = POSIX_SPAWN_SETPGROUP;
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
        flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
        pid_t pid{};
        const bool bad = posix_spawnattr_setflags(&attr,flags) || posix_spawnattr_setpgroup(&attr,0)
            || posix_spawn_file_actions_addchdir_np(&actions,dir.c_str())
            || posix_spawn_file_actions_adddup2(&actions,source.fd,STDIN_FILENO)
            || posix_spawn_file_actions_adddup2(&actions,sink.fd,STDOUT_FILENO)
            || posix_spawn_file_actions_addopen(&actions,STDERR_FILENO,"/dev/null",O_WRONLY,0)
#ifndef POSIX_SPAWN_CLOEXEC_DEFAULT
            || posix_spawn_file_actions_addclosefrom_np(&actions,3)
#endif
            || posix_spawn(&pid,exe.c_str(),&actions,&attr,argv.data(),vars.data());
        posix_spawnattr_destroy(&attr);
        posix_spawn_file_actions_destroy(&actions);
        if (bad) throw Error::Local;
        pid_ = pid;
    }

    ~Child() override {
        if (pid_ <= 0) return;
        kill(-pid_,SIGKILL);
        while (waitpid(pid_,nullptr,0) < 0 && errno == EINTR) {}
    }
    void write(std::string_view data) override {
        PipeSignal guard;
        while (!data.empty()) {
            ready(input_.fd,POLLOUT);
            const auto n = ::write(input_.fd,data.data(),data.size());
            if (n > 0) data.remove_prefix(std::size_t(n));
            else if (!n || (errno != EINTR && errno != EAGAIN)) throw Error::Unavailable;
        }
    }
    void close_input() override { input_.reset(); }
    std::size_t read(std::span<char> buffer) override {
        for (;;) {
            ready(output_.fd,POLLIN);
            const auto n = ::read(output_.fd,buffer.data(),buffer.size());
            if (n >= 0) return std::size_t(n);
            if (errno != EINTR && errno != EAGAIN) throw Error::Unavailable;
        }
    }
    int wait() override {
        for (;;) {
            budget_.check();
            siginfo_t info{};
            const auto n = waitid(P_PID,id_t(pid_),&info,WEXITED|WNOHANG|WNOWAIT);
            if (!n && info.si_pid == pid_) {
                // Terminate any remaining helpers before reaping the leader
                // so this process-group ID cannot have been reused.
                kill(-pid_,SIGKILL);
                int status{};
                while (waitpid(pid_,&status,0) < 0) if (errno != EINTR) throw Error::Local;
                pid_ = -1;
                return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            }
            if (n < 0 && errno != EINTR) throw Error::Local;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
};
} // namespace

fs::path executable() {
    const char* raw = std::getenv("PATH");
    if (!raw) return {};
    std::string_view paths(raw);
    for (;;) {
        const auto end = paths.find(':');
        const fs::path dir(paths.substr(0,end));
        if (dir.is_absolute() && runnable(dir/"codex")) {
            std::error_code ec;
            const auto file = fs::canonical(dir/"codex",ec);
            if (!ec && file.filename() == "codex.js") {
                // npm's symlink points at the JS launcher. Select its native
                // dependency directly, including the hoisted package layout.
#ifdef __aarch64__
                constexpr bool arm = true;
#else
                constexpr bool arm = false;
#endif
#ifdef __APPLE__
                const auto pkg = arm ? "codex-darwin-arm64" : "codex-darwin-x64";
                const auto triple = arm ? "aarch64-apple-darwin" : "x86_64-apple-darwin";
#else
                const auto pkg = arm ? "codex-linux-arm64" : "codex-linux-x64";
                const auto triple = arm ? "aarch64-unknown-linux-musl" : "x86_64-unknown-linux-musl";
#endif
                const auto exe = npm_binary(file.parent_path().parent_path(),pkg,triple,"codex");
                if (!exe.empty() && runnable(exe)) return exe;
            } else if (!ec) {
                // Do not run shell wrappers found in PATH.
                std::ifstream in(file,std::ios::binary);
                if (in && in.peek() != '#') return file;
            }
        }
        if (end == paths.npos) return {};
        paths.remove_prefix(end+1);
    }
}

fs::path packaged_assistant() {
#ifdef __APPLE__
    std::uint32_t size{};
    _NSGetExecutablePath(nullptr,&size);
    std::vector<char> path(size);
    if (!size || _NSGetExecutablePath(path.data(),&size)) return {};
    const auto host = fs::canonical(path.data());
#else
    const auto host = fs::canonical("/proc/self/exe");
#endif
    const auto file = host.parent_path()/"slopigment_assistant";
    if (!fs::is_regular_file(fs::symlink_status(file)) || !runnable(file)) return {};
    std::ifstream in(file,std::ios::binary);
    if (!in || in.peek()=='#' || in.eof()) return {};
    return file;
}

fs::path config_path() {
    if (const auto* v=std::getenv("CODEX_HOME"); v && *v) return fs::path(v)/"config.toml";
    if (const auto* v=std::getenv("HOME"); v && *v) return fs::path(v)/".codex"/"config.toml";
    return {};
}
fs::path sharing_runtime() {
    const auto* dir = std::getenv("XDG_RUNTIME_DIR");
#ifdef __APPLE__
    if (!dir || !*dir) dir = std::getenv("TMPDIR");
#endif
    // The shared-session listener checked this directory. With no explicit
    // runtime directory both processes use the same protected HOME fallback.
    return dir ? dir : "";
}

fs::path scratch() {
    auto name = (fs::temp_directory_path()/"slopigment-XXXXXX").string();
    if (!fs::path(name).is_absolute() || !mkdtemp(name.data())) throw Error::Local;
    return name;
}

std::unique_ptr<Process> start(const fs::path& exe, const Arguments& args, const fs::path& cwd, Budget budget) {
    budget.check();
    return std::make_unique<Child>(exe,args,cwd,budget);
}
} // namespace slopigment::studio::codex::native
