// SPDX-License-Identifier: Apache-2.0
#include "product/gui/draw.hpp"
#include <chrono>
#include <utility>

namespace slopigment::studio::gui {
namespace {
namespace gen = generation;
using Job = gen::ui::Result;

// Keep decoding (inside the service), fitting and alpha validation off the
// event thread. Only detached values cross this boundary in either direction.
Job run_image(gen::ui::Generate service, api::RequestId id, gen::Request request,
              int width, int height, std::stop_token stop) {
    const auto failed = [id](std::string message) {
        return Job{id,{},std::move(message)};
    };
    if (stop.stop_requested()) return {};
    auto reply = service(request,stop);
    if (stop.stop_requested()) return {};
    // Even a well-formed callback error can repeat input or a local path.
    if (!reply.error.empty())
        return failed("このモデルでの画像生成に失敗しました。自動再送はしません");
    auto placed = gen::fit(request,std::move(reply.image),width,height);
    bool ink = false, alpha = false;
    const auto& data = placed.image.rgba;
    for (std::size_t i=3; i<data.size() && !(ink && alpha); i+=4) {
        alpha |= data[i] < 255;
        ink |= data[i] != 0;
    }
    if (!ink) return failed("配置後の画像は全透明です。追加できません");
    if (request.transparent && !alpha)
        return failed("指定した透過背景を確認できません。画像を破棄しました");
    return {id,std::move(placed),{},alpha};
}
} // namespace

Services simulated_generation() {
    Services services;
    services.images_only = true;
    services.offers = [](std::uint64_t revision) {
        return aiprompt::Catalog{std::string(aw::destination),revision,{
            {aiprompt::Path::CodexDirect,"local-sample","模擬図形",aiprompt::Usage::Quota,
                false,{"low","high"},"low",{},"模擬処理"},
            {aiprompt::Path::CodexDirect,"local-test","模擬色票",aiprompt::Usage::Quota,
                false,{"low"},"low",{},"模擬処理"}}};
    };
    services.generate = [](const generation::Request& q,std::stop_token stop) {
        // Deliberately independent of the text and the document. A small
        // geometric swatch makes placement, filtering and alpha visible.
        RgbaImage image{96,64,{}};
        image.rgba.reserve(96*64*4);
        const bool circles = q.model=="local-sample";
        for (int y=0;y<image.height;++y) {
            if (stop.stop_requested()) return generation::Reply{};
            for (int x=0;x<image.width;++x) {
                const int dx=x-48, dy=y-32;
                const bool inside = circles ? dx*dx+dy*dy<28*28 : x>=8 && x<88 && y>=8 && y<56;
                const bool accent = x<48;
                if (inside) image.rgba.insert(image.rgba.end(),{
                    std::uint8_t(accent?228:32),108,std::uint8_t(accent?48:192),255});
                else image.rgba.insert(image.rgba.end(),{245,245,245,std::uint8_t(q.transparent?0:255)});
            }
        }
        return generation::Reply{std::move(image),{}};
    };
    return services;
}

void App::launch_image() {
    const auto* review = ai_->image_review();
    if (!review || !running() || !ai_->image_current() || !services_.generate ||
        image_worker_.valid() || !workbench_ || workbench_->captured()) {
        ai_->image_failure(u8"配置先と模擬処理の状態を確認してください");
        notify(u8"画像生成を開始できませんでした");
        return;
    }
    try {
        image_stop_ = std::stop_source{};
        image_worker_ = std::async(std::launch::async,run_image,services_.generate,
            review->id,review->request,layers().width(),layers().height(),image_stop_.get_token());
    } catch (...) {
        ai_->image_failure(u8"画像生成の準備に失敗しました。自動再送はしません");
        notify(u8"画像生成を開始できませんでした");
        return;
    }
    notify(u8"画像生成中　F8 で確認・中止　原稿を変更すると結果を破棄します");
}

void App::poll_image() {
    using namespace std::chrono;
    // A click in flight must finish on the page where it began. The outer
    // poll also defers delivery through dry pen contacts and active strokes.
    if (press_ || doc().drawing() || (workbench_ && workbench_->inking())) return;
    if (ai_->image_review() && !ai_->image_current()) {
        if (image_worker_.valid()) {
            ai_->image_.stopping = true;
            image_stop_.request_stop();
        }
        const auto why = u8"原稿・選択層・モデルが変わったため、古い画像の依頼を破棄しました";
        ai_->image_failure(why);
        image_preview_ = {};
        ai_notice(why);
    }
    if (!image_worker_.valid() || image_worker_.wait_for(seconds(0)) != std::future_status::ready) return;
    Job job;
    try { job = image_worker_.get(); }
    catch (...) {
        job.error = "画像生成または PNG の確認に失敗しました。自動再送はしません";
    }
    if (image_stop_.stop_requested()) {
        // The old worker has drained. Never use its result or failure to
        // update a newly opened review, even for an identical instruction.
        ai_->image_.stopping = false;
        if (ai_->active() && ai_->image_mode() && !ai_->selecting()) {
            ai_->controls();
            refresh_ai();
        }
        return;
    }
    const auto* review = ai_->image_review();
    if (!review || !running()) return;
    if (!job.error.empty() || review->id != job.id || job.placement.target != review->request.target) {
        auto reason = job.error.empty() ? Text(u8"依頼と生成画像が一致しません") : utf8(job.error);
        ai_->image_failure(reason);
        ai_notice(std::move(reason));
        return;
    }
    ai_->image_.candidate = std::move(job.placement);
    ai_->image_.has_alpha = job.transparent;
    ai_->page_ = aw::Page::Result;
    if (ai_->active()) ai_->layout();
    ai_notice(u8"生成画像が届きました　F8 で配置と透過を確認");
}
} // namespace slopigment::studio::gui
