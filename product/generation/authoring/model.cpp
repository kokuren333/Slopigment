// SPDX-License-Identifier: Apache-2.0
#include "product/generation/authoring/model.hpp"
#include "product/generation/livepaint/ink.hpp"
#include "product/aiworkspace/protocol.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <utility>

namespace slopigment::studio::authoring {
const Backend* linked_backend() {
    static const Backend backend{creative::decode_reference,creative::thumbnail,creative::validate,
        {creative::paint,creative::generate,creative::place},creative::preview_pixel,creative::accept};
    return &backend;
}

namespace {
bool valid_image(const RgbaImage& image, int side) {
    return image.width>0 && image.height>0 && image.width<=side && image.height<=side &&
           image.rgba.size()==std::size_t(image.width)*image.height*4;
}
RgbaImage miniature(const Backend& backend, const RgbaImage& image) {
    auto result=backend.thumbnail(image,thumbnail_side);
    if (!valid_image(result,thumbnail_side)) throw Error{u8"縮小画像を作れません。"};
    return result;
}
std::uint64_t request_id() {
    static std::atomic<std::uint64_t> last{};
    auto prior=last.load();
    while (prior!=UINT64_MAX) if (last.compare_exchange_weak(prior,prior+1)) return prior+1;
    throw Error{u8"依頼数の上限です。"};
}
} // namespace

FileResult read_reference(const Backend& backend, const std::filesystem::path& path,
                          std::stop_token stop) try {
    namespace fs=std::filesystem;
    if (stop.stop_requested()) return {};
    auto ext=path.extension().u8string();
    for (auto& c:ext) if (c>=u8'A' && c<=u8'Z') c+=u8'a'-u8'A';
    if (ext!=u8".png" && ext!=u8".jpg" && ext!=u8".jpeg")
        return {{},u8"参考画像は PNG または JPEG を選んでください。"};
    if (path.native().find(fs::path::value_type{})!=fs::path::string_type::npos ||
        !fs::is_regular_file(fs::symlink_status(path)))
        return {{},u8"通常の画像ファイルを選んでください。リンクは開けません。"};
    const auto size=fs::file_size(path);
    if (!size || size>file_limit) return {{},u8"空の画像、または 16 MiB を超える画像は添付できません。"};
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    std::ifstream input(path,std::ios::binary);
    input.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(size));
    if (!input || input.peek()!=std::char_traits<char>::eof() || input.bad())
        return {{},u8"画像を最後まで読み込めません。ファイルを確認してください。"};
    if (stop.stop_requested()) return {};
    auto image=backend.decode(bytes);
    if (!valid_image(image,4096)) return {{},u8"参考画像は各辺 4096 px 以下にしてください。"};
    if (stop.stop_requested()) return {};
    auto small=miniature(backend,image);
    return {{std::move(image),std::move(small)},{}};
} catch (...) {
    return {{},u8"画像を開けません。形式・破損・サイズを確認してください。"};
}

bool contains(Bounds visible, Bounds b) {
    return !b.empty() && b.left>=visible.left && b.top>=visible.top &&
           b.right<=visible.right && b.bottom<=visible.bottom;
}

void State::reset(bool keep_references) {
    stop.request_stop();
    flow.discard();
    collecting.reset();
    scope={};
    catalog=request=offset=0;
    if (!keep_references) references.clear();
    images.clear();
    context_thumb={};
    displayed=comparing=false;
}

void State::begin(Draft draft, const core::Document& doc, creative::Scope grant, Bounds visible,
                  const aiprompt::Model& model, std::string_view effort, std::uint64_t revision) {
    if (busy() || !backend.available() || !grant.connection || !grant.may_propose ||
        doc.check(grant.target)!=Verdict::Ready || !revision || !aiworkspace::usable(model) ||
        !model.accepts_images || std::ranges::find(model.efforts,effort)==model.efforts.end())
        throw Error{u8"接続・提案の許可・モデル・選択層を確認してください。"};
    const auto text=aiworkspace::checked_text(draft.prompt,aiprompt::PromptEditor::max_text_bytes);
    if (!text || *text!=draft.prompt) throw Error{u8"依頼文を確認してください。"};
    const Bounds page{0,0,doc.layers().width(),doc.layers().height()};
    const auto area=draft.rectangle.value_or(page);
    if (draft.mode==Mode::Retouch && (!draft.rectangle || !draft.include_composite))
        throw Error{u8"範囲修正では矩形を指定し、「合成を添付」を選んでください。"};
    if (draft.mode==Mode::Canvas && (draft.rectangle || draft.include_composite))
        throw Error{u8"全体作画では原稿画像を送らず、原稿全体に配置します。"};
    if (draft.mode==Mode::Background && draft.include_composite && draft.rectangle)
        throw Error{u8"原稿画像を参考にする背景は「原稿全体」で指定してください。"};
    if (!contains(page,area) || ((draft.rectangle || draft.include_composite) && !contains(visible,area)))
        throw Error{u8"範囲が表示外です。全体表示にするか、画面内で指定し直してください。"};
    const int w=area.right-area.left,h=area.bottom-area.top;
    const auto pixels=std::size_t(w)*h;
    if (pixels>gui::png_pixel_limit || references.size()>3 ||
        doc.layers().layer_count()>64u*1024u*1024u/pixels)
        throw Error{u8"処理上限です。範囲または層の数を減らしてください。"};
    // Check the actual transport budgets before copying attachments for consent.
    auto remaining=gui::png_pixel_limit;
    const auto account=[&](int width,int height) {
        const auto n=std::size_t(width)*height;
        if (width>4096 || height>4096 || n>remaining ||
            (draft.mode==Mode::Paint && n>8u*1024*1024))
            throw Error{u8"添付画像の上限です。範囲または参考画像の寸法・枚数を減らしてください。"};
        remaining-=n;
    };
    if (draft.include_composite) account(w,h);
    for (const auto& ref:references) account(ref.image.width,ref.image.height);
    creative::Job job{{grant.target,area,std::move(draft.prompt),model.id,std::string(effort),
                       draft.mode==Mode::Paint},draft.mode,page.right,page.bottom,{},{}};
    job.independent_background=draft.mode==Mode::Background && !draft.include_composite;
    if (draft.include_composite)
        job.context=RgbaImage{w,h,std::vector<std::uint8_t>(pixels*4)};
    for (const auto& ref:references) job.references.push_back(ref.image);
    scope=grant;
    catalog=revision;
    offset=0;
    collecting=std::move(job);
}

// Capture on the document's owner, in bounded turns. Never sample outside the
// requested half-open rectangle, even at display scales below one.
bool State::collect(const core::Document& doc, Bounds visible) {
    using namespace std::chrono;
    auto& job=collecting.value();
    const auto b=job.request.region;
    if (doc.check(scope.target)!=Verdict::Ready || (job.context && !contains(visible,b)))
        throw Error{u8"対象または表示範囲が変わりました。確認をやり直してください。"};
    if (job.context) {
        auto& image=*job.context;
        const auto until=steady_clock::now()+milliseconds(5);
        const bool gray=!generation::has_color(doc);
        while (offset<image.rgba.size()) {
            const int x=b.left+int(offset/4%image.width),y=b.top+int(offset/4/image.width);
            const auto color=generation::composite(doc,x,y);
            const auto rgb=livepaint::display_rgb(color,gray || livepaint::ink_only(doc,color,x,y));
            image.rgba[offset++]=std::uint8_t(rgb>>16);
            image.rgba[offset++]=std::uint8_t(rgb>>8);
            image.rgba[offset++]=std::uint8_t(rgb);
            image.rgba[offset++]=255;
            if (offset%1024==0 && steady_clock::now()>=until) return false;
        }
        context_thumb=miniature(backend,image);
    }
    if (!flow.prepare(std::move(job),scope,backend.validate))
        throw Error{u8"この条件で作画できません。"};
    collecting.reset();
    return true;
}

bool State::send(creative::Scope now) {
    if (worker.valid() || !displayed || !flow.confirmation()) return false;
    auto ticket=flow.approve(now);
    if (!ticket) return false;
    stop=std::stop_source{};
    request=request_id();
    worker=std::async(std::launch::async,[sent=std::move(*ticket),token=stop.get_token(),
                                          calls=backend.worker]() mutable {
        auto response=creative::execute(sent,token,calls);
        return Completion{std::move(sent),std::move(response)};
    });
    references.clear();
    context_thumb={};
    images.clear();
    displayed=false;
    return true;
}

bool State::receive(creative::Scope now) {
    auto result=worker.get();
    return !stop.stop_requested() && flow.receive(result.ticket,now,std::move(result.response));
}
} // namespace slopigment::studio::authoring
