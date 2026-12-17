// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "platform/codex/process.hpp"
#include "platform/codex/turn.hpp"
#include <functional>

namespace slopigment::studio::codex::rpc {
struct Metrics;
struct Scratch {
    std::filesystem::path dir{native::scratch()};
    ~Scratch();
    void put(const char*, std::span<const std::uint8_t>) const;
};

// Only image generation and MCP image results use a larger frame reader.
struct Frames {
    static constexpr std::size_t ordinary_limit = 4*1024*1024;
    std::size_t line_bytes{assistant::max_line};
    std::size_t total_bytes{ordinary_limit};
    Json (*parse_large)(std::string_view, std::size_t& ordinary_bytes){};
};
struct Lines {
    native::Process& child;
    std::string pending{};
    std::size_t total{}, ordinary_bytes{};
    Frames frames{};
    std::optional<std::string> next(Error malformed = Error::Missing);
};

// Internal, single-worker stdio connection. Its launch policy is immutable.
// Never install a generation connection in the Studio service's idle cache.
enum class Purpose { Studio, ImageGeneration, StudioMcp };
struct StudioMcp {
    explicit StudioMcp(std::string_view session);
    const std::string setting;
};
struct Server {
    const Purpose purpose;
    Scratch scratch;
    const std::string version;
    const std::set<std::string> excluded;
    Json inventory(assistant::Object params);
    std::unique_ptr<native::Process> child;
    Lines lines;
    native::Budget budget;
    Error stage{Error::Handshake};
    std::int64_t sequence{};
    std::set<std::string> threads;

    Server(const std::filesystem::path&, native::Budget, Purpose = Purpose::Studio,
           const StudioMcp* = nullptr);
    void begin(native::Budget);
    void close() noexcept;
    std::int64_t send(std::string_view method, assistant::Object params);
    Json read(bool allow_eof = false);
    Json response(std::int64_t id, const std::function<void(Json)>& event);
    Json notification();
    Json request(std::string_view method, assistant::Object params);
    bool initialize();
    bool image_enabled();
    std::string new_thread(const aiprompt::Options&, std::string_view instructions = {});
    void run(Turn&, assistant::Object params, Metrics* = nullptr);
    bool interrupt(Turn&, std::int64_t start_id, Metrics*);
    void unsubscribe(Turn&);
};

aiprompt::Catalog discover(Server&, std::uint64_t revision, unsigned& pages);
} // namespace slopigment::studio::codex::rpc
