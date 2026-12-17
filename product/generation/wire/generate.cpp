// SPDX-License-Identifier: Apache-2.0
#include "product/generation/wire/wire.hpp"
#include "product/generation/imagewire/wire.hpp"

namespace slopigment::studio::creative {
namespace {
using generation::Reply;
using generation::wire::Artwork;

// Check sizes before arithmetic, encoding, or even looking up the executable.
// The worker owns no selection state. It cannot expand the approved crop.
bool append(Artwork& art, const gui::RgbaImage& image, std::size_t& remaining) {
    const int w = image.width, h = image.height;
    if (w <= 0 || h <= 0 || w > color::Surface::max_side || h > color::Surface::max_side ||
        std::size_t(w) > remaining / h || image.rgba.size() != std::size_t(w)*h*4)
        return false;
    remaining -= std::size_t(w)*h;
    art.images.push_back(&image);
    return true;
}

Reply dispatch(const Job& job, std::stop_token stop, const std::filesystem::path* supplied,
               std::chrono::milliseconds timeout) {
    if (stop.stop_requested()) return {{}, "画像生成を中止しました。"};
    const auto [l,t,r,b] = job.request.region;
    if (job.width <= 0 || job.height <= 0 || job.width > color::Surface::max_side ||
        job.height > color::Surface::max_side || l < 0 || t < 0 || r <= l || b <= t ||
        r > job.width || b > job.height)
        return {{}, "原稿の寸法と画像生成の対象範囲を確認してください。"};
    if (job.references.size() > 3)
        return {{}, "参照画像は3枚まで指定できます。"};

    Artwork art;
    if (job.independent_background && (job.mode != Mode::Background || job.context))
        return {{}, "背景と原稿画像の指定を確認してください。"};
    switch (job.mode) {
    case Mode::Canvas:
        if (job.context) return {{}, "白紙からの生成には原稿を添付できません。"};
        art.directions = "Create a new image on a blank canvas. No original artwork is attached. ";
        break;
    case Mode::Background:
        if (job.independent_background) {
            art.directions = "Generate only a background layer. No original artwork is attached. "
                "Fill the frame behind the existing subject without drawing the subject. ";
            break;
        }
        art.directions = "Image 1 is the original visible crop. Generate only the background layer "
            "behind the existing subject. Match the framing, perspective and lighting. "
            "Fill behind the subject without drawing the subject again. ";
        break;
    case Mode::Retouch:
        art.directions = "Image 1 is the original selected crop. Retouch only the requested detail "
            "in this crop. Return the complete edited crop with the same framing, preserving "
            "unaffected details, style and edges. ";
        break;
    default:
        return {{}, "この操作は画像生成の対象外です。"};
    }

    std::size_t remaining = gui::png_pixel_limit;
    if (job.mode != Mode::Canvas && !job.independent_background &&
        (!job.context || job.context->width != r-l || job.context->height != b-t ||
         !append(art,*job.context,remaining)))
        return {{}, "対象範囲と同じ大きさの承認済み原稿画像が必要です。"};
    for (const auto& reference : job.references)
        if (!append(art,reference,remaining))
            return {{}, "参照画像の寸法、画素数とデータを確認してください。"};
    if (!job.references.empty()) {
        art.directions += job.context ? "The remaining images" : "The attached images";
        art.directions += " are visual references in the artist's order. ";
    }
    // Only the approved output shape, never position, document ID or revision.
    art.directions += "Target frame: " + std::to_string(r-l) + " x " + std::to_string(b-t) + " px. ";
    return generation::wire::run(job.request,stop,supplied,timeout,&art);
}
} // namespace

generation::Reply wire::with_executable(const Job& job, std::stop_token stop,
                                        const std::filesystem::path& exe,
                                        std::chrono::milliseconds timeout) {
    return dispatch(job,stop,&exe,timeout);
}

generation::Reply generate(const Job& job, std::stop_token stop) {
    return dispatch(job,stop,nullptr,std::chrono::minutes(5));
}
} // namespace slopigment::studio::creative
