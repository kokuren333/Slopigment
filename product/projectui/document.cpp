// SPDX-License-Identifier: Apache-2.0
#include "product/gui/draw.hpp"
#include "product/gui/export.hpp"
#include "product/generation/colorproject/commands.hpp"
#ifdef SLOPIGMENT_SHAREDSESSION
#include "product/generation/sharedsession/server.hpp"
#endif
#include <algorithm>
#include <chrono>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace slopigment::studio::gui {
namespace {
View read_issue(slpj::Error error) {
    using enum slpj::Error;
    switch (error) {
    case UnsupportedVersion: return u8"この SLPJ の版には対応していません";
    case Unsupported: return u8"色や設定を正確に復元できないため、原稿を開きませんでした";
    case LimitExceeded: return u8"原稿の寸法、層数、または容量が読み込み上限を超えています";
    case OutOfMemory: return u8"原稿を開くためのメモリが不足しています";
    case ChecksumMismatch: return u8"SLPJ の検査値が一致しません。ファイルの破損が疑われます";
    case Truncated: return u8"SLPJ のデータが途中で切れています";
    case BadMagic: return u8"SLPJ のファイルとして認識できません";
    default: return u8"SLPJ の原稿情報または画素データが不正です";
    }
}

std::string_view name(const psd::DecodedLayer& layer) {
    return {reinterpret_cast<const char*>(layer.name.data()),layer.name.size()};
}

// The decoder has checked the layout, colors and metadata. Copy raw alpha,
// never the PSD preview, into the same initialization API as SLPJ.
std::unique_ptr<api::Session> make_import(const Opened& image, std::uint64_t last_document,
                                     api::SessionOptions options, std::stop_token stop) {
    if (!image.editable || image.original || last_document == UINT64_MAX) return {};
    const auto stack = image.psd ? image.psd->layers() : std::span<const psd::DecodedLayer>{};
    const int w = image.width(), h = image.height();
    std::vector<LayerModel::InitialLayer> ink;
    LayerId selected = 0, last = 0;
    for (const auto& layer : stack) {
        ink.push_back({{layer.id,layer.visible,std::uint16_t(layer.opacity*257)},name(layer)});
        last = std::max(last,LayerId(layer.id));
        if (layer.visible && layer.opacity) selected = layer.id;
    }
    if (stack.empty()) {
        ink.push_back({{1}});
        last = 1;
    }
    if (!selected) selected = ink.back().info.id;
    core::RasterSnapshot raster(w,h,ink,selected,last);
    std::size_t tiles = 0;
    constexpr int side = Canvas::side;
    for (std::size_t n=0; n<ink.size(); ++n) {
        for (int y=0; y<h; y+=side) for (int x=0; x<w; x+=side) {
            if (stop.stop_requested()) return {};
            Canvas::Tile tile{};
            bool nonzero = false;
            for (int v=0; v<std::min(side,h-y); ++v)
                for (int u=0; u<std::min(side,w-x); ++u) {
                    const auto i = std::size_t(y+v)*w+x+u;
                    const auto a = stack.empty() ? 65535-image.png.gray[i] : stack[n].pixels[i].a*257;
                    tile[v*side+u] = std::uint16_t(a);
                    nonzero |= a!=0;
                }
            if (nonzero) {
                if (++tiles > slpj::Limits{}.tile_bytes / Canvas::tile_bytes()) return {};
                raster.insert_tile(ink[n].info.id,x/side,y/side,tile);
            }
        }
    }
    return std::make_unique<api::Session>(last_document+1,std::move(raster),options);
}
} // namespace

bool compatible(const Opened& file) {
    const int w = file.width(), h = file.height();
    if (!fits_document(w,h) || !file.writable() || file.original) return false;
    if (!file.psd) return file.png.gray.size() == std::size_t(w)*h;
    if (file.psd->layers().size() > project::max_layers) return false;
    for (const auto& layer : file.psd->layers()) {
        if (layer.x || layer.y || layer.width!=w || layer.height!=h ||
            !LayerModel::valid_name(name(layer)) || name(layer).size()>project::max_name_bytes) return false;
        // Hidden layers and hidden RGB at zero alpha must be lossless too.
        for (auto p : layer.pixels) if (p.r || p.g || p.b) return false;
    }
    return true;
}

Text document_title(const Path& path) try {
    auto value = checked_label(bytes(path.filename().u8string()));
    return value.empty() ? u8"SLPJ 原稿" : value;
} catch (const std::filesystem::filesystem_error&) {
    return u8"SLPJ 原稿";
}

void App::read_project(Path path) {
    opening_ = doc().target();
    read_stop_ = std::stop_source{};
    const api::SessionOptions options{workspace().layout().viewport,workspace().left_handed()};
    const colorproject::Open command{opening_,gui_limits,options};
    load_ = std::async(std::launch::async,[path=std::move(path),files=services_.files,
            command,stop=read_stop_.get_token()]() -> Candidate {
        auto bytes = std::make_shared<projectui::Buffer>(files.read(path,command.limits.file_bytes));
        slpj::Opened file;
        if (stop.stop_requested()) return {};
        if (auto error = command.prepare(*bytes,file); error!=slpj::Error::None)
            return {{},{},read_issue(error)};
        return {std::move(file.session),{file.project_id,path,std::move(bytes)}};
    });
    show(Page::Reading);
}

void App::import_image() {
    if (reading() || saving() || !opened_ || !opened_->editable || opened_->original) return;
    opening_ = doc().target();
    read_stop_ = std::stop_source{};
    const api::SessionOptions options{workspace().layout().viewport,workspace().left_handed()};
    try {
        load_ = std::async(std::launch::async,[source=opened_,options,last=opening_.document,
                stop=read_stop_.get_token()]() -> Candidate {
            return {make_import(*source,last,options,stop),{}};
        });
        dismiss();
        show(Page::Reading);
    } catch (...) { save_failed(u8"原稿を準備できませんでした"); }
}

bool App::needs_switch_confirmation() const {
#ifdef SLOPIGMENT_SHAREDSESSION
    // A pending local proposal has no entry in either the history or the
    // saved file. Give it the same protection as an unreviewed F8 result.
    if (creation_busy() || (sharing_ && sharing_->pending())) return true;
#endif
    return unsaved() || ai_->id() || !input_text().empty();
}

void App::poll_project() {
    if (press_ || load_.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    Candidate candidate;
    try { candidate = load_.get(); }
    catch (const std::bad_alloc&) { candidate.issue = read_issue(slpj::Error::OutOfMemory); }
    catch (...) {}
    if (page_!=Page::Reading || read_stop_.stop_requested()) return;
    if (!candidate.session || !fits_document(candidate.session->document().layers().width(),
                                             candidate.session->document().layers().height())) {
        dismiss();
        save_failed(candidate.issue.empty() ? u8"原稿を開けませんでした。ファイルと容量を確認してください"
                                            : candidate.issue);
        return;
    }
    next_ = std::move(candidate);
    if (needs_switch_confirmation()) show(Page::Switch);
    else switch_document();
}

void App::switch_document() {
    // Locals are destroyed in reverse order. Keep both sessions alive until
    // their workbenches, callbacks and review panels have been retired.
    auto candidate = std::exchange(next_,{});
    const bool authorized = page_==Page::Switch || !needs_switch_confirmation();
    if (!candidate.session || colorproject::Open{opening_}.check(&doc(),authorized)!=slpj::Error::None || press_ ||
        (workbench_ && workbench_->captured())) {
        dismiss();
        save_failed(u8"原稿が変わったため読み込みを取り消しました");
        return;
    }
    try {
        auto& fresh = *candidate.session;
        const bool imported = !candidate.project.id;
        fresh.resize(workspace().layout().viewport);
        ux::Workspace ui(fresh);
        auto panel = make_panel(fresh,bool(workbench_));
        const bool have_models = !mcp_ && have_models_ && panel->catalog(ai_->editor().catalog());
        auto wb = workbench_ ? make_workbench(fresh,*panel,imported) : nullptr;
        auto dock = wb ? make_dock(fresh,*wb) : nullptr;
        std::vector<std::uint16_t> gray;
        std::vector<std::uint32_t> pixels;
        Text message = imported ? u8"画像を原稿として開きました。Ctrl+S で SLPJ に保存できます"
                                : u8"SLPJ を開きました";
        if (wb) {
            wb->title(imported ? u8"読み込んだ原稿" : document_title(candidate.project.path));
            wb->notice(message);
        } else {
            const auto& stack = fresh.document().layers();
            const Bounds all{0,0,stack.width(),stack.height()};
            gray.resize(std::size_t(stack.width())*stack.height());
            pixels.resize(gray.size());
            render_pixels(fresh,all,gray,pixels);
        }

        // Do not stop requests or disturb focus/history until every fallible
        // allocation and initialization for the replacement has succeeded.
        static_assert(std::is_nothrow_swappable_v<ux::Workspace> && std::is_nothrow_move_assignable_v<Project>);
        if (colorproject::Open{opening_}.check(&doc(),authorized)!=slpj::Error::None) {
            dismiss();
            save_failed(u8"原稿が変わったため読み込みを取り消しました");
            return;
        }
        dismiss();
        // A sharing grant and its pending proposal belong to this document.
        // Drop the endpoint before installing the new Session, even when both
        // documents have identical dimensions, layer IDs and pixel data.
        retire_assistant();
#ifdef SLOPIGMENT_GENERATION_UI
        // Request IDs and the outstanding worker belong to the window.
        // Never carry the previous prompt, candidate or consent to a new document.
        panel->image_.sequence = ai_->image_.sequence;
        panel->image_.stopping = image_worker_.valid();
#endif
        session_.swap(candidate.session);
        std::swap(ui_,ui);
        ai_.swap(panel);
        workbench_.swap(wb);
        dock_.swap(dock);
        project_ = std::move(candidate.project);
        gray_.swap(gray);
        pixels_.swap(pixels);
        have_models_ = have_models;
        status_ = std::move(message);
        dirty_ = imported;
        focus_ = control(C::Canvas);
        hover_ = 0;
        menu_focus_ = refresh_after_ink_ = false;
        zoom_ = 100;
        pan_x_ = pan_y_ = 0;
        ink_damage_ = {};
        if (workbench_) studio_layout();
        else position_paper();
        redraw();
    } catch (...) {
        dismiss();
        save_failed(u8"原稿を準備できませんでした。元の原稿で続行します");
    }
}
} // namespace slopigment::studio::gui
