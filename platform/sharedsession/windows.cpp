// SPDX-License-Identifier: Apache-2.0
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>
#include "product/generation/sharedsession/transport.hpp"
#include <array>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace slopigment::studio::sharedsession {
namespace {
struct Handle {
    HANDLE value{};
    explicit Handle(HANDLE h = nullptr) : value(h) {}
    Handle(const Handle&) = delete;
    ~Handle() { if (*this) CloseHandle(value); }
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
};
struct Local {
    void* value{};
    ~Local() { if (value) LocalFree(value); }
};

struct User {
    alignas(TOKEN_USER) std::array<unsigned char,sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE> bytes{};
    PSID sid{};
    explicit User(HANDLE process) {
        Handle token;
        DWORD count{};
        if (OpenProcessToken(process,TOKEN_QUERY,&token.value) &&
            GetTokenInformation(token.value,TokenUser,bytes.data(),DWORD(bytes.size()),&count))
            sid = reinterpret_cast<const TOKEN_USER*>(bytes.data())->User.Sid;
    }
};

bool same_user(HANDLE pipe, bool server) {
    ULONG id{};
    if (!(server ? GetNamedPipeClientProcessId(pipe,&id) : GetNamedPipeServerProcessId(pipe,&id))) return false;
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,id));
    if (!process) return false;
    User self(GetCurrentProcess()), peer(process.value);
    return self.sid && peer.sid && EqualSid(peer.sid,self.sid);
}

std::wstring path(std::string_view id) {
    return LR"(\\.\pipe\Slopigment-Studio-)" + std::wstring(id.begin(),id.end());
}

// Every wait is interruptible. Keep the OVERLAPPED storage alive through
// cancellation, including a disconnect racing a partial transfer.
struct Pending {
    Handle event{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    OVERLAPPED data{};
    Pending() { data.hEvent = event.value; }
    bool finish(HANDLE pipe, Budget budget, DWORD& bytes) {
        while (!budget.expired()) {
            const auto rc = WaitForSingleObject(event.value,10);
            if (rc == WAIT_OBJECT_0) return GetOverlappedResult(pipe,&data,&bytes,FALSE) != FALSE;
            if (rc != WAIT_TIMEOUT) break;
        }
        CancelIoEx(pipe,&data);
        GetOverlappedResult(pipe,&data,&bytes,TRUE);
        return false;
    }
};

struct Channel final : Stream {
    HANDLE pipe;
    bool server;
    Channel(HANDLE p, bool host) : pipe(p),server(host) {}
    ~Channel() override {
        if (server) DisconnectNamedPipe(pipe);
        else CloseHandle(pipe);
    }
    bool alive() const override { return PeekNamedPipe(pipe,nullptr,0,nullptr,nullptr,nullptr) != FALSE; }
    template<class T> bool transfer(std::span<T> data, Budget budget) {
        while (!data.empty()) {
            Pending op;
            if (budget.expired() || !op.event) return false;
            DWORD n{};
            BOOL ok;
            if constexpr (std::is_const_v<T>)
                ok = WriteFile(pipe,data.data(),DWORD(data.size()),&n,&op.data);
            else ok = ReadFile(pipe,data.data(),DWORD(data.size()),&n,&op.data);
            if (!ok && (GetLastError() != ERROR_IO_PENDING || !op.finish(pipe,budget,n))) return false;
            if (!n) return false;
            data = data.subspan(n);
        }
        return true;
    }
    bool read(std::span<char> data, Budget b) override { return transfer(data,b); }
    bool write(std::span<const char> data, Budget b) override { return transfer(data,b); }
};

struct Port final : Listener {
    Handle pipe;
    explicit Port(std::string_view id) {
        User user(GetCurrentProcess());
        if (!user.sid) return;
        LPWSTR sid{};
        if (!ConvertSidToStringSidW(user.sid,&sid)) return;
        Local text{sid};
        const std::wstring acl = std::wstring(L"D:P(A;;GA;;;") + sid + L")";
        Local descriptor;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                acl.c_str(),SDDL_REVISION_1,&descriptor.value,nullptr)) return;
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES),descriptor.value,FALSE};
        pipe.value = CreateNamedPipeW(path(id).c_str(),
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            1,65536,65536,0,&security);
    }
    std::unique_ptr<Stream> next(std::stop_token stop) override {
        while (!stop.stop_requested()) {
            Pending op;
            if (!op.event) return {};
            if (!ConnectNamedPipe(pipe.value,&op.data)) {
                const DWORD error = GetLastError();
                DWORD bytes{};
                if (error != ERROR_PIPE_CONNECTED && (error != ERROR_IO_PENDING ||
                    !op.finish(pipe.value,{stop,Clock::time_point::max()},bytes))) {
                    DisconnectNamedPipe(pipe.value);
                    if (error != ERROR_NO_DATA && error != ERROR_IO_PENDING) return {};
                    continue;
                }
            }
            if (same_user(pipe.value,true)) return std::make_unique<Channel>(pipe.value,true);
            DisconnectNamedPipe(pipe.value);
        }
        return {};
    }
};
} // namespace

std::string random_id() {
    std::array<UCHAR,id_size/2> bytes;
    if (BCryptGenRandom(nullptr,bytes.data(),ULONG(bytes.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        throw std::runtime_error("local session ID unavailable");
    constexpr char hex[] = "0123456789abcdef";
    std::string value;
    for (auto c : bytes) { value += hex[c>>4]; value += hex[c&15]; }
    return value;
}

std::unique_ptr<Listener> listen_local(std::string_view id) {
    if (!valid_id(id)) return {};
    auto port = std::make_unique<Port>(id);
    if (!port->pipe) return {};
    return port;
}

std::unique_ptr<Stream> connect_local(std::string_view id, Budget budget) {
    if (!valid_id(id)) return {};
    const auto name = path(id);
    while (!budget.expired()) {
        Handle pipe(CreateFileW(name.c_str(),GENERIC_READ | FILE_WRITE_DATA,0,nullptr,OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,nullptr));
        if (pipe) {
            if (!same_user(pipe.value,false)) return {};
            auto peer = std::make_unique<Channel>(pipe.value,false);
            pipe.value = nullptr;
            return peer;
        }
        if (GetLastError() != ERROR_PIPE_BUSY) return {};
        WaitNamedPipeW(name.c_str(),10);
    }
    return {};
}
} // namespace slopigment::studio::sharedsession
