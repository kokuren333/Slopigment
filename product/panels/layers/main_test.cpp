// SPDX-License-Identifier: Apache-2.0
#include <exception>
#include <iostream>

#ifdef NDEBUG
#error dock_layers requires assertions in Release
#endif

namespace slopigment::studio::dockui::layers::tests {
void interaction();
void input_checks();
void previews();
void export_psd();
}

int main() {
    using namespace slopigment::studio::dockui::layers::tests;
    try {
        interaction();
        input_checks();
        previews();
#ifdef DOCK_LAYERS_EXPORT_TEST
        export_psd();
#endif
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
