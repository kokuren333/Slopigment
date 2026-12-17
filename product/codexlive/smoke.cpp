// SPDX-License-Identifier: Apache-2.0
#include "product/codexlive/synthetic.hpp"
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2 || std::string_view(argv[1]) != "--synthetic-live") {
        std::cerr << "Refused. Requires --synthetic-live\n";
        return 2;
    }
    namespace cli = slopigment::studio::codex;
    try {
        const auto service = cli::local_cli();
        std::size_t models{};
        const int status = cli::synthetic::exercise(service,models);
        const auto e = service->evidence();
        std::cout << "synthetic status=" << status << " error=" << int(service->error())
                  << " stage=" << cli::error_name(service->error()) << " servers=" << e.servers
                  << " models=" << models << " pages=" << e.pages << " threads=" << e.threads
                  << " attempts=" << e.attempts << " consultations=" << e.consultations
                  << " edits=" << e.edits << " usage_reports=" << e.usage_reports
                  << " interrupts=" << e.interrupts << " interrupted=" << e.interrupted;
        if (!status) std::cout << " effort=low usage=reported preview=ok accept=ok undo=ok";
        std::cout << '\n';
        return status;
    } catch (...) {
        std::cerr << "Synthetic test failed\n";
        return 1;
    }
}
