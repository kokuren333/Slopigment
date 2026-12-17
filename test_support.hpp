// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdexcept>
#include <string>

// Keep all checks active with NDEBUG in Release builds.
#define CHECK(...) do { if (!(__VA_ARGS__)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #__VA_ARGS__); } while (false)

template<class Operation>
bool rejects(Operation operation) {
    try { operation(); }
    catch (const std::invalid_argument&) { return true; }
    return false;
}
