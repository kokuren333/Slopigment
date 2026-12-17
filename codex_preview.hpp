// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/aiworkspace/protocol.hpp"
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace assistant_cli {
namespace aw = slopigment::studio::aiworkspace;
struct Model {
    std::wstring name;
    std::vector<std::wstring> efforts;
    bool accepts_images{};
};
// Explicit, synchronous CLI reads. Call from a worker, never at startup.
std::vector<Model> available();
aw::prompt::Catalog catalog(std::uint64_t revision);

// Low-level adapter. Keep the original submit/poll interface for hosts that
// already call it on a worker. Successful consultation leaves Edit empty.
struct Job {
    struct Process {
        virtual ~Process() = default; // release or stop an outstanding request
        virtual int poll(std::wstring&, aw::api::Edit&) = 0;
    };
    using Start = std::function<std::unique_ptr<Process>(
        const aw::api::Request&, const std::wstring&, const std::wstring&,
        int, const std::wstring&, bool)>;
    std::unique_ptr<Process> process;
    unsigned long long start{};
    std::filesystem::path dir;
    slopigment::studio::Target target{};
    int x0{}, y0{}, width{}, height{};
    std::wstring advice, instruction;
    bool line = false;
    bool submit(const slopigment::studio::integration::Request&, const std::wstring&, const std::wstring&, int);
    int poll(slopigment::studio::integration::Edit&);
    void stop();
    ~Job();
    Job();
    explicit Job(Start);
    Job(const Job&) = delete;
    Job& operator=(const Job&) = delete;
private:
    Start launch_;
};

// One explicit handoff at a time. Poll until completion even after cancel.
// Destruction stops and joins the worker before host graphics shutdown.
class Worker {
public:
    using Submit = std::function<std::optional<aw::Reply>(aw::Submission,std::stop_token)>;
private:
    struct Run;
    std::unique_ptr<Run> run_;
    Submit submit_;
public:
    Worker();
    explicit Worker(Submit);
    ~Worker();
    [[nodiscard]] bool launch(aw::Submission);
    [[nodiscard]] bool cancel(aw::api::RequestId);
    [[nodiscard]] int poll(aw::Reply&); // 0 = pending, 1 = reply, -1 = failed/stopped
};
} // namespace assistant_cli
