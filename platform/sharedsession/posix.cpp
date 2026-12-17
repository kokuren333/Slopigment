// SPDX-License-Identifier: Apache-2.0
#include "product/generation/sharedsession/transport.hpp"
#include <array>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace slopigment::studio::sharedsession {
namespace {
using namespace std::chrono_literals;
struct Fd {
    int n;
    explicit Fd(int fd = -1) : n(fd) {}
    ~Fd() { if (n >= 0) ::close(n); }
    Fd(Fd&& from) noexcept : n(std::exchange(from.n,-1)) {}
    Fd& operator=(Fd&& from) noexcept { std::swap(n,from.n); return *this; }
    explicit operator bool() const { return n >= 0; }
};

bool owned(int fd, bool folder, bool home = false) {
    struct stat st{};
    if (::fstat(fd,&st) || st.st_uid != ::geteuid()) return false;
    if (folder) return S_ISDIR(st.st_mode) && !(st.st_mode & (home ? 0022 : 0077));
    return S_ISFIFO(st.st_mode) && st.st_nlink == 1 && (st.st_mode & 0777) == 0600;
}

constexpr int directory = O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW;
constexpr int pipe_flags = O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
Fd runtime() {
    // Never put a listener in a shared temporary directory. HOME is only
    // the parent of a new 0700 directory and must not be writable by others.
    if (::geteuid() != ::getuid()) return Fd{};
    const char* path = std::getenv("XDG_RUNTIME_DIR");
    bool home = false;
#ifdef __APPLE__
    if (!path || !*path) path = std::getenv("TMPDIR");
#endif
    if (!path || !*path) { path = std::getenv("HOME"); home = true; }
    if (!path || *path != '/') return Fd{};
    std::string name(path);
    while (name.size() > 1 && name.back() == '/') name.pop_back();
    Fd base(::open(name.c_str(),directory));
    if (!base || !owned(base.n,true,home)) return Fd{};
    return base;
}

bool make_fifo(int dir, const char* name) {
#ifdef __APPLE__
    // Some Darwin SDKs lack mkfifoat. Use the already-open private
    // directory, never a process-wide chdir or an ambient relative path.
    std::array<char,PATH_MAX> path{};
    struct stat held{}, entry{};
    if (::fcntl(dir,F_GETPATH,path.data()) < 0 || path.front()!='/' ||
        ::fstat(dir,&held) || ::lstat(path.data(),&entry) ||
        held.st_dev!=entry.st_dev || held.st_ino!=entry.st_ino) return false;
    return ::mkfifo((std::string(path.data())+"/"+name).c_str(),0600)==0;
#else
    return ::mkfifoat(dir,name,0600)==0;
#endif
}

Fd pipe_at(int dir, const char* name, int direction) {
    struct stat st{};
    if (::fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW) || !S_ISFIFO(st.st_mode)) return Fd{};
    Fd fd(::openat(dir,name,direction | pipe_flags));
    struct stat opened{};
    if (!fd || !owned(fd.n,false) || ::fstat(fd.n,&opened) ||
        opened.st_dev!=st.st_dev || opened.st_ino!=st.st_ino) return Fd{};
    return fd;
}

// Only the session directory opened for this handshake can be removed.
// The last client may have to finish cleanup after a concurrent revoke.
void remove_empty(int base, const std::string& name, int dir) {
    struct stat held{}, entry{};
    if (!::fstat(dir,&held) && !::fstatat(base,name.c_str(),&entry,AT_SYMLINK_NOFOLLOW) &&
        held.st_dev==entry.st_dev && held.st_ino==entry.st_ino)
        ::unlinkat(base,name.c_str(),AT_REMOVEDIR);
}

bool ready(int fd, short events, Budget budget) {
    while (!budget.expired()) {
        pollfd item{fd,events,0};
        const int n = ::poll(&item,1,10);
        if (n > 0) return (item.revents & events) != 0;
        if (n < 0 && errno != EINTR) return false;
    }
    return false;
}

// A peer may disappear at any write. Block SIGPIPE on this thread only,
// consuming only a newly generated signal and preserving the caller's mask.
ssize_t write_pipe(int fd, const char* data, std::size_t size) {
    sigset_t set, old, pending;
    ::sigemptyset(&set);
    ::sigaddset(&set,SIGPIPE);
    if (::pthread_sigmask(SIG_BLOCK,&set,&old)) { errno = EIO; return -1; }
    const bool had = ::sigpending(&pending) || ::sigismember(&pending,SIGPIPE);
    const auto n = ::write(fd,data,size);
    const int error = errno;
    if (n < 0 && error == EPIPE && !had && !::sigpending(&pending) && ::sigismember(&pending,SIGPIPE)) {
        int signal{};
        (void)::sigwait(&set,&signal);
    }
    ::pthread_sigmask(SIG_SETMASK,&old,nullptr);
    errno = error;
    return n;
}

struct Channel final : Stream {
    Fd input, output;
    Channel(Fd a, Fd b) : input(std::move(a)),output(std::move(b)) {}
    bool alive() const override {
        pollfd items[]{{input.n,0,0},{output.n,0,0}};
        return ::poll(items,2,0) == 0;
    }
    bool read(std::span<char> data, Budget budget) override {
        while (!data.empty()) {
            if (!ready(input.n,POLLIN,budget)) return false;
            const auto n = ::read(input.n,data.data(),data.size());
            if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
            if (n <= 0) return false;
            data = data.subspan(std::size_t(n));
        }
        return true;
    }
    bool write(std::span<const char> data, Budget budget) override {
        while (!data.empty()) {
            if (!ready(output.n,POLLOUT,budget)) return false;
            const auto n = write_pipe(output.n,data.data(),data.size());
            if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
            if (n <= 0) return false;
            data = data.subspan(std::size_t(n));
        }
        return true;
    }
};

std::string folder(std::string_view id) { return ".slopigment-" + std::string(id); }
constexpr char hello = '+';
struct Port final : Listener {
    Fd base{runtime()}, dir, control, keep;
    std::string name;
    bool created{}, listening{};
    explicit Port(std::string_view id) : name(folder(id)) {
        if (!base || ::mkdirat(base.n,name.c_str(),0700)) return;
        created = true;
        dir = Fd(::openat(base.n,name.c_str(),directory));
        if (!dir || !owned(dir.n,true) || !make_fifo(dir.n,"listen")) return;
        listening = true;
        control = pipe_at(dir.n,"listen",O_RDONLY);
        keep = pipe_at(dir.n,"listen",O_WRONLY);
    }
    ~Port() override {
        if (listening) ::unlinkat(dir.n,"listen",0);
        if (created) remove_empty(base.n,name,dir.n);
    }
    std::unique_ptr<Stream> next(std::stop_token stop) override {
        // A single atomic write, smaller than PIPE_BUF, contains only an
        // opaque rendezvous ID. Artwork never travels on the listening FIFO.
        std::array<char,id_size> bytes{};
        while (ready(control.n,POLLIN,{stop,Clock::time_point::max()})) {
            if (::read(control.n,bytes.data(),bytes.size()) != ssize_t(bytes.size())) continue;
            const std::string key(bytes.data(),bytes.size());
            if (!valid_id(key)) continue;
            auto in = pipe_at(dir.n,(key+".in").c_str(),O_RDONLY);
            auto out = pipe_at(dir.n,(key+".out").c_str(),O_WRONLY);
            if (!in || !out) continue;
            auto peer = std::make_unique<Channel>(std::move(in),std::move(out));
            if (peer->write({&hello,1},{stop,Clock::now()+500ms})) return peer;
        }
        return {};
    }
};

struct Rendezvous {
    Fd base{runtime()}, dir, control;
    std::string name, key{random_id()}, in{key+".in"}, out{key+".out"};
    bool made_in{}, made_out{};
    explicit Rendezvous(std::string_view id) : name(folder(id)) {
        if (!base) return;
        dir = Fd(::openat(base.n,name.c_str(),directory));
        if (!dir || !owned(dir.n,true)) return;
        control = pipe_at(dir.n,"listen",O_WRONLY);
        if (!control) return;
        made_in = make_fifo(dir.n,in.c_str());
        made_out = made_in && make_fifo(dir.n,out.c_str());
    }
    ~Rendezvous() {
        if (made_in) ::unlinkat(dir.n,in.c_str(),0);
        if (made_out) ::unlinkat(dir.n,out.c_str(),0);
        // A revoke can race the handshake. Only an empty directory can go.
        if (made_in) remove_empty(base.n,name,dir.n);
    }
};
} // namespace

std::string random_id() {
    Fd source(::open("/dev/urandom",O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
    std::array<unsigned char,id_size/2> bytes;
    std::size_t used{};
    while (used<bytes.size()) {
        const auto n=::read(source.n,bytes.data()+used,bytes.size()-used);
        if (n<0 && errno==EINTR) continue;
        if (n<=0) throw std::runtime_error("local session ID unavailable");
        used+=std::size_t(n);
    }
    constexpr char hex[] = "0123456789abcdef";
    std::string value;
    for (auto c : bytes) { value += hex[c>>4]; value += hex[c&15]; }
    return value;
}

std::unique_ptr<Listener> listen_local(std::string_view id) {
    if (!valid_id(id)) return {};
    auto port = std::make_unique<Port>(id);
    if (!port->control || !port->keep) return {};
    return port;
}
std::unique_ptr<Stream> connect_local(std::string_view id, Budget budget) {
    if (!valid_id(id) || budget.expired()) return {};
    Rendezvous call(id);
    if (!call.made_out) return {};
    auto input = pipe_at(call.dir.n,call.out.c_str(),O_RDONLY);
    // Keep both ends open until the server acknowledges its own pair.
    auto reader = pipe_at(call.dir.n,call.in.c_str(),O_RDONLY);
    auto writer = pipe_at(call.dir.n,call.out.c_str(),O_WRONLY);
    auto output = pipe_at(call.dir.n,call.in.c_str(),O_WRONLY);
    if (!input || !reader || !writer || !output ||
        write_pipe(call.control.n,call.key.data(),call.key.size()) != ssize_t(call.key.size())) return {};
    auto peer = std::make_unique<Channel>(std::move(input),std::move(output));
    char reply{};
    if (!peer->read({&reply,1},budget) || reply != hello) return {};
    return peer;
}
} // namespace slopigment::studio::sharedsession
