// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/panels/api.hpp"

namespace slopigment::studio::dockui::provider {

// A host grant is separate from untrusted operation arguments. Its lifetime
// ends on a change of page, target, comparison, selection or reviewed job.
struct Grant {
    Target target{};
    std::uint64_t epoch{};
    integration::RequestId request{};
    aiworkspace::Command command{};
    bool operator==(const Grant&) const = default;
};

// Embed the host's existing, explicitly opened editor. It remains the sole
// owner of confirmation, comparison and adoption. This bridge has no I/O.
class Bridge final : public dockui::Panel {
public:
    explicit Bridge(aiworkspace::Panel& editor) : editor_(editor) {}
    Bridge(const Bridge&) = delete;
    Bridge& operator=(const Bridge&) = delete;
    gui::Text title() const override { return u8"AI　相談と加筆"; }
    View render(const Context&,const Tools&,surface::Rect,int dpi) override;
    Result route(Context&,Tools&,const Input&) override;
    [[nodiscard]] std::string operations_json() const;
    [[nodiscard]] Result apply(Context&,std::string_view json,Grant permission = {});
    // The host consumes each detached handoff once. The worker never sees
    // the panel, live session or controls. Deliver replies via editor.receive.
    [[nodiscard]] std::optional<aiworkspace::Submission> take_submission(const Context&);
    [[nodiscard]] integration::RequestId take_stop();

private:
    struct Press { std::uint32_t pointer; surface::Id id; Origin origin; };
    aiworkspace::Panel& editor_;
    surface::Rect bounds_{};
    Target target_{};
    std::uint64_t epoch_{};
    std::optional<Press> press_;
    std::optional<aiworkspace::Submission> submission_;
    integration::RequestId stop_{};
    bool available_{};
    void cancel_press();
    Verdict check(const Context&) const;
    Result finish(Context&,aiworkspace::Update);
};
} // namespace slopigment::studio::dockui::provider
