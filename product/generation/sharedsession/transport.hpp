// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <chrono>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>

namespace slopigment::studio::sharedsession {
using Clock = std::chrono::steady_clock;
struct Budget {
    std::stop_token stop;
    Clock::time_point end;
    bool expired() const { return stop.stop_requested() || Clock::now() >= end; }
};
inline constexpr std::size_t id_size = 32;
bool valid_id(std::string_view);
std::string random_id();

// One authenticated local peer and one bounded request per connection.
// Only the native adapters know about handles, pipe names and permissions.
class Stream {
public:
    virtual ~Stream() = default;
    virtual bool read(std::span<char>, Budget) = 0;
    virtual bool write(std::span<const char>, Budget) = 0;
    virtual bool alive() const = 0;
};
class Listener {
public:
    virtual ~Listener() = default;
    virtual std::unique_ptr<Stream> next(std::stop_token) = 0;
};
std::unique_ptr<Listener> listen_local(std::string_view id);
std::unique_ptr<Stream> connect_local(std::string_view id, Budget);
bool send_frame(Stream&, std::string_view, Budget);
std::string read_frame(Stream&, Budget);
} // namespace slopigment::studio::sharedsession
