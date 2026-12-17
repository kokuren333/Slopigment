// SPDX-License-Identifier: Apache-2.0
#include <cstdlib>
#include <new>

// Test-local, single-threaded fault injection. The codec has no test hooks.
namespace slopigment::studio::slpj::test {
std::size_t fail_at{};
std::size_t live_allocations{};
}
using namespace slopigment::studio::slpj::test;

void* operator new(std::size_t size) {
    if (fail_at && !--fail_at) throw std::bad_alloc{};
    if (void* p = std::malloc(size ? size : 1)) {
        ++live_allocations;
        return p;
    }
    throw std::bad_alloc{};
}
void operator delete(void* p) noexcept {
    if (p) --live_allocations;
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
