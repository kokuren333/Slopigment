// SPDX-License-Identifier: Apache-2.0
#include "product/gui/gui.hpp"
#include "product/gui/export.hpp"
#include "product/generation/colorproject/commands.hpp"
#ifdef SLOPIGMENT_LAYERIO
#include "product/generation/api.hpp"
#include "product/generation/layerio/layers.hpp"
#endif
#include "product/workbench/module.hpp"
#ifdef SLOP_PANEL_host
#include "product/panels/host/host.hpp"
#include "product/presets/module.hpp"
#endif
#include "modules/psd/module.hpp"
#include <algorithm>
#include <chrono>
#include <random>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::gui {
namespace {
#ifdef SLOP_PANEL_host
static_assert(presets::max_colors == dockui::palette_limit);
bool preset_file(const Path& path) {
    auto ext = path.extension().u8string();
    for (auto& c : ext) if (c >= u8'A' && c <= u8'Z') c += u8'a'-u8'A';
    return ext == u8".slpreset";
}
#endif

bool extension(const Path& path, Format format) {
    auto ext = path.extension().u8string();
    for (auto& c : ext) if (c >= u8'A' && c <= u8'Z') c += u8'a'-u8'A';
    return ((format == Format::Slpj || format == Format::Open) && ext == u8".slpj") ||
           ((format == Format::Png || format == Format::Open) && ext == u8".png") ||
           ((format == Format::Psd || format == Format::Open) && ext == u8".psd");
}

std::uint64_t project_id_for(Target target) {
    std::random_device random;
    std::uniform_int_distribution<std::uint64_t> id(1,UINT64_MAX);
    const auto value = id(random);
    return value != target.document ? value : (value == 1 ? 2 : 1);
}

// The PSD bridge needs dense planes. Expand detached tiles only on the
// worker and release the sparse copy before converting the planes to RGBA.
bridge::Snapshot expand(core::RasterSnapshot source) {
    const auto& layers = source.layers();
    const int w = layers.width(), h = layers.height();
    bridge::Snapshot snapshot{w,h,source.source(),{}};
    snapshot.layers.reserve(layers.layer_count()-1);
    for (std::size_t i=1; i<layers.layer_count(); ++i) {
        const auto l = layers.layer_at(i);
        auto name = std::string(layers.name(l.id));
        if (name.empty()) name = "Layer "+std::to_string(l.id);
        snapshot.layers.push_back({l.id,std::move(name),l.opacity,l.visible,source.locked(l.id),{}});
        auto& plane = snapshot.layers.back().pixels;
        plane.resize(std::size_t(w)*h);
        layers.canvas(l.id).visit_tiles([&](int col,int row,const Canvas::Tile& tile) {
            constexpr int side = Canvas::side;
            const int x=col*side, y=row*side;
            for (int v=0; v<std::min(side,h-y); ++v)
                std::copy_n(tile.data()+v*side,std::min(side,w-x),plane.data()+std::size_t(y+v)*w+x);
        });
    }
    return snapshot;
}

std::vector<std::uint8_t> encode_layers(bridge::Snapshot snapshot, bool keep_ids) {
    auto planes = bridge::to_planes(snapshot);
    snapshot = {};
    const auto n = planes.layers.size();
    std::vector<Text> names(n);
    std::vector<std::vector<psd::Rgba8>> pixels(n);
    std::vector<psd::Layer> layers;
    layers.reserve(n);
    for (std::size_t i=0; i<n; ++i) {
        auto& p = planes.layers[i];
        names[i] = utf8(p.name);
        pixels[i].reserve(p.pixels.size());
        for (auto color : p.pixels) pixels[i].push_back({color.r,color.g,color.b,color.a});
        std::vector<bridge::Rgba8>().swap(p.pixels);
        layers.push_back({names[i],0,0,planes.width,planes.height,pixels[i],p.visible,(p.opacity+128)/257});
        if (keep_ids) layers.back().id = p.id;
    }
    return psd::write_psd({planes.width,planes.height,layers});
}

bool save_png(const projectui::Files& files, const Path& path, projectui::Version expected, const GrayImage& src) {
    const auto bytes = encode_png(src.gray,src.width,src.height);
    const auto saved = read_png(bytes);
    return saved.width == src.width && saved.height == src.height && saved.gray == src.gray &&
           files.write(path,expected,bytes,{});
}

#ifdef SLOPIGMENT_LAYERIO
bool save_color(const projectui::Files& files, const Path& path, projectui::Version expected,
                layerio::Frozen source) {
    // Validate both the merged image and the hidden planes. The file service
    // compares the staged bytes to these verified bytes before publication.
    if (source.output==layerio::Output::Psd) {
        const auto frame = std::move(source).expand();
        const auto data = frame.encode();
        return !expected && frame.matches(psd::read_psd(data)) && files.write(path,{},data,{});
    }
    const auto image = std::move(source).flatten();
    const auto data = encode_linear_rgba_png(image);
    const auto saved = read_linear_rgba_png(data);
    return saved.width==image.width && saved.height==image.height && saved.pixels==image.pixels &&
           files.write(path,expected,data,{});
}
#endif

bool save_psd(const projectui::Files& files, const Path& path, projectui::Bytes data, int w, int h,
              std::size_t count, const psd::ImportedPsd* source = nullptr) {
    const auto saved = psd::read_psd(data);
    return saved.can_rewrite() && saved.width()==w && saved.height()==h &&
        saved.layers().size()==count && (!source ||
        (saved.merged_image()==source->merged_image() &&
         std::ranges::equal(saved.layers(),source->layers()) &&
         !psd::compare_previews(saved,*source).different)) && files.write(path,{},data,{});
}

bool save_copy(const projectui::Files& files, const Path& path, const Opened& src) {
    if (!src.psd) return save_png(files,path,{},src.png);
    if (!src.writable()) return false;
    const auto layers = src.psd->layers();
    std::vector<psd::Layer> views;
    for (const auto& l : layers) {
        views.push_back({l.name,l.x,l.y,l.width,l.height,l.pixels,l.visible,l.opacity});
        views.back().id = l.file_id.value_or(0);
    }
    return save_psd(files,path,psd::write_psd({src.width(),src.height(),views,src.psd->merged_image()}),
                    src.width(),src.height(),views.size(),&*src.psd);
}
} // namespace

std::vector<std::uint8_t> encode_psd(bridge::Snapshot snapshot) {
    return encode_layers(std::move(snapshot),false);
}

bool publish_file(const Path& destination, bool replace_png,
                  const std::function<bool(const Path&)>& encode) {
    if (replace_png && !extension(destination,Format::Png)) return false;
    return projectui::publish(destination,replace_png ? projectui::inspect(destination) : projectui::Version{},encode);
}

void App::request_file(Format format, bool close, bool save_as) {
    if (blocked() || press_ || doc().drawing() || (workbench_ && workbench_->inking())) return;
    if (saving() || reading()) {
        notify(u8"ファイル操作の完了後にもう一度お試しください");
        return;
    }
    if (ai_->preview_id() || workspace().comparing()) {
        notify(u8"保存前に提案を採用、却下、または原画に戻してください");
        return;
    }
    format_ = format;
    if (format == Format::Open) opening_ = doc().target();
    expected_.reset();
    save_close_ = close;
    copying_ = bool(opened_);
    if (format == Format::Slpj && !save_as && !project_.path.empty()) {
        try {
            expected_ = services_.files.version(project_.path);
            if (expected_) save_to(project_.path);
            else save_failed(u8"保存先がありません。別名で保存してください");
        } catch (...) { save_failed(u8"保存先を確認できませんでした"); }
    } else picker_ = format;
}

void App::save_failed(View message) {
    writing_ = {};
    pending_path_.clear();
    save_close_ = copying_ = false;
    if (opened_) { inspection_note_ = message; overlay_changed_ = true; }
    notify(Text(message));
    chrome_ = true;
    complete_request();
}

void App::picked(Path path) {
    if (!picker_) return;
    picker_.reset();
#ifdef SLOPIGMENT_SHAREDSESSION
    if (format_==Format::Reference) { reference_chosen(std::move(path)); return; }
#endif
    if (path.empty()) {
        save_failed(format_ == Format::Open ? u8"読み込みを取り消しました" : u8"保存を取り消しました");
        return;
    }
    try {
#ifdef SLOP_PANEL_host
        if (format_ == Format::Open && preset_file(path)) {
            read_stop_ = std::stop_source{};
            read_preset_ = std::async(std::launch::async,[path,files=services_.files,
                                                         stop=read_stop_.get_token()] {
                if (stop.stop_requested()) return std::optional<presets::Preset>{};
                const auto bytes = files.read(path, presets::max_bytes);
                if (stop.stop_requested() || bytes.size() > presets::max_bytes)
                    return std::optional<presets::Preset>{};
                return presets::parse(std::string(bytes.begin(), bytes.end()));
            });
            show(Page::Reading);
            return;
        }
#endif
        if (format_ == Format::Slpj && !path.has_extension()) path += ".slpj";
        if (!extension(path,format_)) {
            save_failed(format_ == Format::Open ? u8"SLPJ、PNG、PSD または .slpreset を選んでください" :
                        format_ == Format::Slpj ? u8"拡張子 .slpj を指定してください" :
                        format_ == Format::Psd ? u8"拡張子 .psd を指定してください" : u8"拡張子 .png を指定してください");
            return;
        }
        if (format_ == Format::Open) {
            if (extension(path,Format::Slpj)) { read_project(std::move(path)); return; }
            opening_ = doc().target();
            read_stop_ = std::stop_source{};
            read_ = std::async(std::launch::async,[path,files=services_.files,stop=read_stop_.get_token()] {
                auto result = std::make_shared<Opened>();
                if (extension(path,Format::Psd))
                    result->psd = psd::read_psd(files.read(path,psd::default_byte_limit),{},stop);
                else result->png = read_png(files.read(path,png_byte_limit));
                result->editable = compatible(*result);
                return std::shared_ptr<const Opened>(std::move(result));
            });
            show(Page::Reading);
            return;
        }
        expected_ = services_.files.version(path);
        if (expected_) {
            if (copying_ || format_ == Format::Psd) {
                save_failed(u8"既存のファイルは変更しません。新しい名前を選択してください");
                return;
            }
            pending_path_ = std::move(path);
            show(Page::Overwrite);
            return;
        }
        save_to(std::move(path));
    } catch (...) { save_failed(u8"ファイルを確認できませんでした"); }
}

#ifdef SLOP_PANEL_host
void App::poll_preset() {
    if (press_ || read_preset_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    std::optional<presets::Preset> preset;
    try { preset = read_preset_.get(); } catch (...) {}
    if (page_ != Page::Reading || read_stop_.stop_requested()) return;
    dismiss();
    complete_request();
    if (!preset || !dock_ || !on_workbench()) {
        notify(u8"プリセットを読み込めません。形式、版、値の範囲を確認してください");
        return;
    }
    try {
        auto next = dock_->tools();
        if (const auto& brush = preset->brush) {
            next.radius_px = brush->radius_px;
            next.stabilization = brush->stabilization;
            next.pickup = brush->pickup;
            next.deposit = brush->deposit;
            next.wet = brush->wet;
            if (const auto& profile = brush->expression) {
                next.shape = profile->shape;
                next.grain = profile->grain;
                next.deposition = profile->deposition;
                next.pressure_width = profile->pressure_width;
                next.pressure_opacity = profile->pressure_opacity;
            } else {
                // Legacy presets describe a plain round tip, not the previous tool's grain.
                // Pressure assignments were independent user controls before v2.
                next.shape = TipShape::Round;
                next.grain = 0;
                next.deposition = Deposition::Uniform;
                next.pressure_width = workbench_->pressure_width_enabled();
                next.pressure_opacity = workbench_->pressure_enabled();
            }
        }
        if (!preset->colors.empty()) {
            auto colors = std::make_shared<std::vector<std::uint32_t>>();
            colors->reserve(preset->colors.size());
            for (const auto& c : preset->colors)
                colors->push_back((std::uint32_t(c[0]) << 16) |
                                  (std::uint32_t(c[1]) << 8) | std::uint32_t(c[2]));
            next.palette = std::move(colors);
        }
        const auto result = dock_->import_preset(opening_, std::move(next), bool(preset->brush),
                                                 !preset->colors.empty());
        if (result == Verdict::Ready) {
            studio_layout();
            notify(u8"プリセットを適用しました。原稿の画素は変更していません");
        } else notify(u8"プリセットを適用できません。原稿または操作の状態を確認してください");
    } catch (...) { notify(u8"プリセットの表示を完了できませんでした"); }
}
#endif

void App::poll_open() {
    if (press_ || read_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    std::shared_ptr<const Opened> file;
    Text reason;
    try { file = read_.get(); }
    catch (const psd::UnsupportedFormat& error) { reason = error.message(); }
    catch (const RequiresRgba&) {
        reason = u8"この閲覧画面は不透明なグレー PNG 専用です。カラーや透過を含む PNG は開けません";
    }
    catch (...) {}
    if (page_ != Page::Reading || read_stop_.stop_requested()) return;
    if (opened_) {
        if (file && file->changed) opened_ = std::move(file);
        else inspection_note_ = file ? u8"重ねても変化する画素がありません"
                                     : u8"重ね合わせを検証できませんでした。変更を破棄しました";
        show(Page::Inspect,page_index_);
        return;
    }
    dismiss();
    if (!file) {
        save_failed(reason.empty() ? u8"読み込めませんでした。形式、サイズ、破損の有無を確認してください"
                                   : View(reason));
        return;
    }
    // An inspector can show a PSD on a color selection. Applying ink is
    // independently guarded by can_apply_ink(). Do not bind a late read to
    // a different layer if the shared writer changed while the file loaded.
    if (opening_ != doc().target() || doc().drawing()) {
        save_failed(doc().layer_pixels(doc().target().layer).is_color()
            ? u8"選択中のカラー層に切り替わったため読み込みを取り消しました"
            : u8"原稿が変わったため読み込みを取り消しました");
        return;
    }
    opened_ = std::move(file);
    inspection_note_.clear();
    if (opened_->psd && opened_->writable() && opened_->psd->merged_image()==psd::MergedImage::StraightSrgb)
        inspection_note_ = u8"統合プレビューは RGB のみを表示します。透明度は各層の表示で確認できます";
    show(Page::Inspect);
}

void App::save_to(Path path) {
    const int w = layers().width(), h = layers().height();
    saved_target_ = doc().target();
    if (!copying_ && (doc().drawing() || (workbench_ && workbench_->inking()))) {
        save_failed(u8"ペンを離してから書き出してください");
        return;
    }
    try {
        if (copying_) {
            write_ = std::async(std::launch::async,[files=services_.files,path,source=opened_] {
                return save_copy(files,path,*source);
            });
            // Keep the reviewed copy until the new file is verified and
            // published. A failed write can be retried without reapplying ink.
            inspection_note_ = u8"別名で保存して再検証しています";
            overlay_changed_ = true;
        } else if (format_ == Format::Slpj) {
            const colorproject::Save command{saved_target_,project_.id ? project_.id : project_id_for(saved_target_),
                                             gui_limits};
            std::optional<core::RasterSnapshot> raster;
            if (command.freeze(doc(),raster)!=slpj::Error::None) {
                save_failed(u8"原稿の保存準備に失敗しました。容量とレイヤー数を確認してください");
                return;
            }
            auto buffer = std::make_shared<projectui::Buffer>();
            writing_ = {command.project_id,path,buffer};
            write_ = std::async(std::launch::async,[files=services_.files,path,expected=expected_,
                    previous=path==project_.path ? project_.baseline : nullptr,buffer,command,
                    raster=std::move(*raster)]() mutable {
                // Save As may only replace another complete, readable project
                // after confirmation. Compare its exact bytes again at publish.
                if (expected && !previous) {
                    previous = std::make_shared<projectui::Buffer>(files.read(path,gui_limits.file_bytes));
                    slpj::Opened checked;
                    if (slpj::open_next(*previous,0,checked,gui_limits)!=slpj::Error::None) return false;
                }
                if (command.encode(raster,*buffer)!=slpj::Error::None) return false;
                return files.write(path,expected,*buffer,previous ? projectui::Bytes{*previous} : projectui::Bytes{});
            });
            notify(u8"SLPJ に保存しています");
#ifdef SLOPIGMENT_LAYERIO
        } else if (generation::has_color(doc())) {
            // Even an invisible color layer makes the legacy canvas and
            // opaque display readback unsuitable as export sources.
            const auto output = format_==Format::Psd ? layerio::Output::Psd : layerio::Output::Png;
            write_ = std::async(std::launch::async,save_color,services_.files,path,expected_,
                                layerio::capture(doc(),output));
            notify(format_==Format::Psd ? u8"カラー PSD を RGB 8 ビットの層に変換しています" :
                                          u8"白い用紙を除いて透過 PNG を保存しています");
#endif
        } else if (format_ == Format::Psd) {
            const auto count = layers().layer_count()-1;
            if (count > psd_layer_limit(w,h)) throw std::length_error("PSD size");
            auto raster = doc().snapshot();
            if (!raster) { save_failed(u8"ペンを離してから保存してください"); return; }
            write_ = std::async(std::launch::async,[files=services_.files,path,w,h,count,
                    raster=std::move(*raster)]() mutable {
                return save_psd(files,path,encode_layers(expand(std::move(raster)),true),w,h,count);
            });
            notify(u8"PSD を書き出しています");
        } else if (services_.png) {
            std::vector<std::uint32_t> snapshot;
            readback(snapshot);
            write_ = std::async(std::launch::async,[path,w,h,expected=expected_,encode=services_.png,
                    image=std::move(snapshot)] {
                return projectui::publish(path,expected,[&](const Path& file) {
                    return encode(file,image,w,h);
                });
            });
            notify(u8"PNG を書き出しています");
        } else {
            const auto gray = workbench_ ? workbench_->composite() : std::span<const std::uint16_t>(gray_);
            GrayImage image{w,h,{gray.begin(),gray.end()}};
            write_ = std::async(std::launch::async,[files=services_.files,path,expected=expected_,image=std::move(image)] {
                return save_png(files,path,expected,image);
            });
            notify(u8"PNG を書き出しています");
        }
    }
#ifdef SLOPIGMENT_LAYERIO
    catch (const layerio::ExportError& error) { save_failed(utf8(error.what())); return; }
#endif
    catch (...) { save_failed(u8"保存用の容量とレイヤー数を確認してください"); return; }
    chrome_ = true;
    complete_request();
}

void App::poll_save() {
    if (!saving() || write_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    bool ok = false;
    try { ok = write_.get(); }
#ifdef SLOPIGMENT_LAYERIO
    catch (const layerio::ExportError& error) { save_failed(utf8(error.what())); return; }
#endif
    catch (const std::length_error&) {
        save_failed(format_==Format::Slpj ? u8"SLPJ の容量上限を超えました。原稿は変更していません" :
                    format_==Format::Psd ? u8"PSD の容量上限を超えました。寸法と層数を確認してください" :
                                           u8"PNG の容量上限を超えました。寸法を確認してください");
        return;
    }
    catch (...) {}
    if (!ok) {
        save_failed(format_ == Format::Slpj
            ? u8"保存できませんでした。保存先の変更、容量、ファイル名を確認し、別名保存をお試しください"
            : u8"書き出せませんでした。保存先、容量、ファイル名を確認してください");
        return;
    }
    if (copying_) {
        dismiss();
        complete_request();
        notify(u8"開いたファイルを別名で保存しました。原稿は変更していません");
    } else if (format_ == Format::Psd)
        notify(u8"PSD を別名で書き出しました。RGB・透明度・層の不透明度は各 8 ビットです。原稿は変更していません");
    else if (format_ == Format::Png) notify(u8"表示中の層を統合して PNG に書き出しました");
    else if (saved_target_.document == doc().target().document) {
        project_ = std::exchange(writing_,{});
        if (workbench_) workbench_->title(document_title(project_.path));
        if (saved_target_ == doc().target() && !doc().drawing() && (!workbench_ || workbench_->saved(saved_target_))) {
            dirty_ = false;
            notify(u8"SLPJ に保存しました");
            exit_ = save_close_;
        } else notify(u8"前の版を保存しました。現在の変更は未保存です");
    }
    save_close_ = copying_ = false;
    chrome_ = true;
}
} // namespace slopigment::studio::gui
