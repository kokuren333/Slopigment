// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/sharedsession/tools.hpp"
#include "product/gui/probe.hpp"
#include "product/workbench/module.hpp"
#include "test_support.hpp"
#include <chrono>
#include <future>

namespace exercise {
using namespace slopigment::studio;
using namespace gui;
using namespace gui::probe;
using namespace std::chrono_literals;
namespace live = slopigment::studio::sharedsession;
using live::Json;
using live::Object;

struct Studio {
    std::string copied;
    int provider_calls{};
    Services services(bool simulate);
    App app;
    const core::Document& doc() const { return app.session().document(); }

    explicit Studio(bool simulate=false) : app(services(simulate)) { app.paint(true); }
    void push(Id button);
    void menu();
    void allow();
    void revoke();
    void review();
    void stroke();
    void action(std::string_view name);
    Json status();
    Json invoke(std::string_view name, const Json& args = Object{});
    template<class F> auto pump(F operation, bool visible=true) {
        auto job = std::async(std::launch::async,std::move(operation));
        while (job.wait_for(1ms)!=std::future_status::ready) (void)app.poll(visible);
        return job.get();
    }
};
int run_studio(bool workflow=false);
#ifdef STUDIO_WORKFLOW_TEST
void workflow_action(Studio&,std::string_view);
#endif
} // namespace exercise
