// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/authoring/model.hpp"
#include <atomic>
#include <thread>

namespace slopigment::studio::offline {
enum class Fault { None, Validate, Decode, Thumbnail, Provider, Throw, Target, Transparent, Preview, Adopt };
struct Probe {
    std::thread::id writer{std::this_thread::get_id()};
    std::atomic<int> paint{},generate{},place{},stop{},decode{},active{};
    std::atomic<bool> hold{},hold_file{},wrong_thread{};
    std::atomic<Fault> fault{};
    int checked{},previewed{},adopted{};
    creative::Job confirmed, sent;
    int calls() const { return paint+generate; }
};
extern Probe log;
std::shared_ptr<const authoring::Backend> backend();
} // namespace slopigment::studio::offline
