// SPDX-License-Identifier: Apache-2.0
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0a00
#include "platform/codex/process.hpp"
#include "platform/codex/npm.hpp"
#include <windows.h>
#include <objbase.h>
#include <sddl.h>
#include <array>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace slopigment::studio::codex::native {
namespace {
std::wstring variable(const wchar_t* name) {
    const auto n = GetEnvironmentVariableW(name,nullptr,0);
    if (!n) return {};
    std::wstring value(n,0);
    const auto got = GetEnvironmentVariableW(name,value.data(),n);
    if (!got || got >= n) return {};
    value.resize(got);
    return value;
}

// Append a fixed option using the C runtime's argv quoting rules.
void argument(std::wstring& command, std::wstring_view value) {
    if (!command.empty()) command += L' ';
    command += L'"';
    std::size_t slashes = 0;
    for (auto c : value) {
        if (c == L'\\') { ++slashes; continue; }
        command.append(c == L'"' ? slashes*2+1 : slashes,L'\\');
        command += c;
        slashes = 0;
    }
    command.append(slashes*2,L'\\');
    command += L'"';
}

struct Handle {
    HANDLE h{};
    Handle() = default;
    explicit Handle(HANDLE value) : h(value) {}
    Handle(const Handle&) = delete;
    ~Handle() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};

struct Inheritance {
    std::vector<unsigned char> bytes;
    LPPROC_THREAD_ATTRIBUTE_LIST list{};
    Inheritance() {
        SIZE_T size{};
        InitializeProcThreadAttributeList(nullptr,1,0,&size);
        bytes.resize(size);
        list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(bytes.data());
        if (!InitializeProcThreadAttributeList(list,1,0,&size)) throw Error::Local;
    }
    ~Inheritance() { DeleteProcThreadAttributeList(list); }
};

class Child final : public Process {
    Handle process_, job_, input_, output_;
public:
    Child(const fs::path& exe, const Arguments& args, const fs::path& cwd, Budget budget)
        : Process(budget) {
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        Handle source, sink, silent(CreateFileW(L"NUL",GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
                                                &sa,OPEN_EXISTING,0,nullptr));
        // Small default stdout pipes repeatedly stall multi-MiB image replies
        // between polls. Buffer bursts without increasing the idle polling rate.
        constexpr DWORD output_capacity = 256 * 1024;
        if (silent.h == INVALID_HANDLE_VALUE ||
            !CreatePipe(&source.h,&input_.h,&sa,0) || !CreatePipe(&output_.h,&sink.h,&sa,output_capacity) ||
            !SetHandleInformation(input_.h,HANDLE_FLAG_INHERIT,0) ||
            !SetHandleInformation(output_.h,HANDLE_FLAG_INHERIT,0)) throw Error::Local;
        Inheritance inherited;
        HANDLE handles[]{source.h,sink.h,silent.h};
        if (!UpdateProcThreadAttribute(inherited.list,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                       handles,sizeof(handles),nullptr,nullptr)) throw Error::Local;
        STARTUPINFOEXW si{};
        si.lpAttributeList = inherited.list;
        auto& info = si.StartupInfo;
        info.cb = sizeof(si);
        info.dwFlags = STARTF_USESTDHANDLES;
        info.hStdInput = source.h;
        info.hStdOutput = sink.h;
        info.hStdError = silent.h;
        std::wstring command;
        argument(command,exe.native());
        for (const auto& a : args) {
            // The Studio MCP override can contain a non-ASCII package path.
            const int n = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,a.c_str(),-1,nullptr,0);
            if (!n) throw Error::Local;
            std::wstring wide(n,0);
            if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,a.c_str(),-1,wide.data(),n))
                throw Error::Local;
            wide.pop_back();
            argument(command,wide);
        }

        // Supply the login location and OS essentials only. The child cannot
        // inherit arbitrary credentials or unrelated open document handles.
        std::wstring env;
        for (auto name : {L"APPDATA",L"CODEX_HOME",L"LOCALAPPDATA",L"PATH",L"SystemRoot",
                          L"TEMP",L"TMP",L"USERPROFILE",L"windir"}) {
            const std::wstring_view key(name);
            auto v = key == L"TEMP" || key == L"TMP" ? cwd.native() :
                     key == L"PATH" ? variable(L"SystemRoot")+L"\\System32" : variable(name);
            if (!v.empty()) { env += name; env += L'='; env += v; env += L'\0'; }
        }
        env += L'\0';
        job_.h = CreateJobObjectW(nullptr,nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job_.h || !SetInformationJobObject(job_.h,JobObjectExtendedLimitInformation,
                                                 &limits,sizeof(limits))) throw Error::Local;
        PROCESS_INFORMATION pi{};
        const DWORD flags = CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT |
                            EXTENDED_STARTUPINFO_PRESENT;
        if (!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,TRUE,flags,env.data(),
                            cwd.c_str(),&info,&pi)) throw Error::Local;
        process_.h = pi.hProcess;
        Handle thread(pi.hThread);
        if (!AssignProcessToJobObject(job_.h,process_.h) || ResumeThread(thread.h) == DWORD(-1)) {
            TerminateProcess(process_.h,1);
            throw Error::Local;
        }
    }
    ~Child() override {
        TerminateJobObject(job_.h,1);
        WaitForSingleObject(process_.h,1000);
    }
    void write(std::string_view text) override {
        // Anonymous pipe writes can block if the peer stops reading. Only
        // guard the write itself. A stopped read must still allow interrupt.
        std::jthread watchdog([job=job_.h,budget=budget_](std::stop_token done) {
            std::mutex mutex;
            std::unique_lock lock(mutex);
            std::condition_variable_any wake;
            while (!done.stop_requested()) {
                if (budget.stop.stop_requested() || Clock::now() >= budget.until) {
                    TerminateJobObject(job,1);
                    return;
                }
                wake.wait_for(lock,done,std::chrono::milliseconds(15),[]{return false;});
            }
        });
        while (!text.empty()) {
            budget_.check();
            DWORD n{};
            if (!WriteFile(input_.h,text.data(),DWORD(text.size()),&n,nullptr) || !n) {
                budget_.check();
                throw Error::Unavailable;
            }
            text.remove_prefix(n);
        }
    }
    void close_input() override { CloseHandle(std::exchange(input_.h,nullptr)); }
    std::size_t read(std::span<char> buffer) override {
        // There is a single reader. Read only available bytes so a stop can
        // wake the worker without destroying the server or losing half a line.
        for (;;) {
            budget_.check();
            DWORD bytes{}, n{};
            if (!PeekNamedPipe(output_.h,nullptr,0,nullptr,&bytes,nullptr)) {
                if (GetLastError() == ERROR_BROKEN_PIPE) return 0;
                throw Error::Unavailable;
            }
            if (!bytes) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            if (!ReadFile(output_.h,buffer.data(),std::min(bytes,DWORD(buffer.size())),&n,nullptr))
                throw Error::Unavailable;
            return n;
        }
    }
    int wait() override {
        DWORD code{};
        while (WaitForSingleObject(process_.h,20) == WAIT_TIMEOUT) budget_.check();
        budget_.check();
        if (!GetExitCodeProcess(process_.h,&code)) throw Error::Local;
        return int(code);
    }
};

bool exists_file(const fs::path& path) {
    std::error_code ec;
    return fs::is_regular_file(path,ec);
}
} // namespace

fs::path executable() {
    std::vector<fs::path> dirs;
    const auto path = variable(L"PATH");
    std::wstring_view parts(path);
    for (;;) {
        const auto end = parts.find(L';');
        auto part = parts.substr(0,end);
        if (part.size() >= 2 && part.front() == L'"' && part.back() == L'"')
            part = part.substr(1,part.size()-2);
        if (fs::path(part).is_absolute()) dirs.emplace_back(part);
        if (end == parts.npos) break;
        parts.remove_prefix(end+1);
    }
    dirs.emplace_back(variable(L"NPM_CONFIG_PREFIX"));
    dirs.push_back(fs::path(variable(L"APPDATA"))/L"npm");
    SYSTEM_INFO info{};
    GetNativeSystemInfo(&info);
    const bool arm = info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64;
    const auto pkg = arm ? L"codex-win32-arm64" : L"codex-win32-x64";
    const auto host = arm ? L"aarch64-pc-windows-msvc" : L"x86_64-pc-windows-msvc";
    for (const auto& dir : dirs) {
        if (!dir.is_absolute()) continue;
        if (exists_file(dir/L"codex.exe")) return dir/L"codex.exe";
        // Never invoke the npm .cmd or PowerShell shim through an interpreter.
        const auto modules = dir.filename()==L".bin" ? dir.parent_path() : dir/L"node_modules";
        auto exe = npm_binary(modules/L"@openai"/L"codex",pkg,host,L"codex.exe");
        if (!exe.empty()) return exe;
    }
    return {};
}

fs::path packaged_assistant() {
    std::wstring path(32768,0);
    const auto count = GetModuleFileNameW(nullptr,path.data(),DWORD(path.size()));
    if (!count || count>=path.size()) return {};
    path.resize(count);
    const auto file = fs::canonical(path).parent_path()/L"slopigment_assistant.exe";
    const auto attrs = GetFileAttributesW(file.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !exists_file(file)) return {};
    return file;
}

fs::path config_path() {
    auto home=variable(L"CODEX_HOME");
    if (!home.empty()) return fs::path(home)/L"config.toml";
    home=variable(L"USERPROFILE");
    return home.empty() ? fs::path{} : fs::path(home)/L".codex"/L"config.toml";
}
fs::path sharing_runtime() { return {}; } // named pipes

fs::path scratch() {
    GUID guid{};
    wchar_t id[40]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid,id,40)) throw Error::Local;
    const auto dir = fs::temp_directory_path()/(std::wstring(L"Slopigment-")+id);
    PSECURITY_DESCRIPTOR security{};
    if (!dir.is_absolute() || !ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:P(A;OICI;FA;;;OW)(A;OICI;FA;;;SY)",SDDL_REVISION_1,&security,nullptr)) throw Error::Local;
    SECURITY_ATTRIBUTES attrs{sizeof(attrs),security,FALSE};
    const auto created = CreateDirectoryW(dir.c_str(),&attrs);
    LocalFree(security);
    if (!created) throw Error::Local;
    return dir;
}
std::unique_ptr<Process> start(const fs::path& exe, const Arguments& args, const fs::path& cwd, Budget budget) {
    budget.check();
    return std::make_unique<Child>(exe,args,cwd,budget);
}
} // namespace slopigment::studio::codex::native
