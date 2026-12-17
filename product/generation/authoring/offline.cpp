// SPDX-License-Identifier: Apache-2.0
// This translation unit is linked into creative_ui only. No provider process.
#include "product/generation/authoring/offline.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <chrono>

namespace slopigment::studio::offline {
using namespace std::chrono_literals;
using namespace creative;
Probe log;
namespace {
void check_thread(bool writer) {
    if ((std::this_thread::get_id()==log.writer)!=writer) log.wrong_thread=true;
}
gui::RgbaImage decode(std::span<const std::uint8_t> bytes) {
    check_thread(false);
    ++log.decode;
    const auto until=std::chrono::steady_clock::now()+4s;
    while (log.hold_file && std::chrono::steady_clock::now()<until) std::this_thread::sleep_for(1ms);
    if (log.fault==Fault::Decode) throw std::runtime_error("private-file-error");
    return gui::read_rgba_png(bytes);
}
gui::RgbaImage thumb(const gui::RgbaImage& image,int side) {
    if (log.fault==Fault::Thumbnail) return {};
    if (image.width<=side && image.height<=side) return image;
    const int longest=std::max(image.width,image.height);
    gui::RgbaImage small{std::max(1,side*image.width/longest),std::max(1,side*image.height/longest),{}};
    for (int j=0;j<small.height;++j) for (int i=0;i<small.width;++i) {
        const auto at=(std::size_t(j*image.height/small.height)*image.width+i*image.width/small.width)*4;
        small.rgba.insert(small.rgba.end(),image.rgba.begin()+at,image.rgba.begin()+at+4);
    }
    return small;
}
void validate_job(const Job& job) {
    check_thread(true);
    ++log.checked;
    const auto b=job.request.region;
    CHECK(!b.empty() && b.left>=0 && b.top>=0 && b.right<=job.width && b.bottom<=job.height);
    CHECK(job.references.size()<=3);
    if (job.context) CHECK(job.context->width==b.right-b.left && job.context->height==b.bottom-b.top);
    if (log.fault==Fault::Validate) throw std::invalid_argument("private-model-error");
    log.confirmed=job;
}
generation::Reply run(const Job& job,std::stop_token stop,bool paint) {
    check_thread(false);
    if (++log.active!=1) log.wrong_thread=true;
    struct Done { ~Done() { --log.active; } } done;
    log.sent=job;
    if (paint) ++log.paint;
    else ++log.generate;
    CHECK((job.mode==Mode::Paint)==paint);
    const auto until=std::chrono::steady_clock::now()+5s;
    while (log.hold && std::chrono::steady_clock::now()<until) {
        if (stop.stop_requested()) { ++log.stop; break; }
        std::this_thread::sleep_for(1ms);
    }
    if (log.fault==Fault::Throw) throw 5;
    if (log.fault==Fault::Provider) return {{},"private-provider-error"};
    // Return pixels even after a stop to exercise the real cancellation barrier.
    return {{1,1,{32,119,237,std::uint8_t(log.fault==Fault::Transparent ? 0 : 255)}},{}};
}
Proposal place_job(const Job& job,gui::RgbaImage pixel) {
    check_thread(false);
    ++log.place;
    auto t=job.request.target;
    if (log.fault==Fault::Target) ++t.revision;
    const auto b=job.request.region;
    gui::RgbaImage image{b.right-b.left,b.bottom-b.top,{}};
    image.rgba.resize(std::size_t(image.width)*image.height*4);
    for (std::size_t off=0;off<image.rgba.size();off+=4)
        std::copy_n(pixel.rgba.data(),4,image.rgba.data()+off);
    return {{t,b.left,b.top,std::move(image)},job.mode,b};
}
color::Rgba16 preview(const core::Document& doc,const Proposal& proposal,int x,int y) {
    check_thread(true);
    ++log.previewed;
    if (log.fault==Fault::Preview) throw std::runtime_error("private-preview-error");
    const auto& layer=proposal.layer;
    CHECK(x>=layer.x && y>=layer.y && x<proposal.region.right && y<proposal.region.bottom);
    const auto* p=layer.image.rgba.data()+(std::size_t(y-layer.y)*layer.image.width+x-layer.x)*4;
    auto pixel=color::from_srgb8({p[0],p[1],p[2],p[3]});
    if (proposal.mode!=Mode::Background)
        return color::source_over(pixel,generation::composite(doc,x,y));
    for (std::size_t i=1;i<doc.layers().layer_count();++i) {
        const auto row=doc.layers().layer_at(i);
        if (row.visible && row.opacity)
            pixel=color::source_over(color::mix_swatches({},generation::layer_pixel(doc,row.id,x,y),row.opacity),pixel);
    }
    return pixel;
}
core::Result insert(integration::Session& session,const Proposal& proposal) {
    check_thread(true);
    ++log.adopted;
    // The independent branch's real RGBA writer only inserts above the stack.
    // Do not pretend it can insert below ink. Test that order in the preview.
    if (log.fault==Fault::Adopt || proposal.mode==Mode::Background) return {Verdict::Invalid};
    return generation::accept(session,proposal.layer);
}
} // namespace

std::shared_ptr<const authoring::Backend> backend() {
    return std::make_shared<const authoring::Backend>(authoring::Backend{decode,thumb,validate_job,{
        [](const Job& job,std::stop_token stop){ return run(job,stop,true); },
        [](const Job& job,std::stop_token stop){ return run(job,stop,false); },place_job},preview,insert});
}
} // namespace slopigment::studio::offline
