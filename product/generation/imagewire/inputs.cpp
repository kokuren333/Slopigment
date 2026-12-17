// SPDX-License-Identifier: Apache-2.0
#include "product/generation/imagewire/inputs.hpp"
#include <array>
#include <bit>
#include <fstream>

namespace slopigment::studio::generation::wire {
namespace {
using assistant::Array;
using assistant::Object;
namespace fs = std::filesystem;

// SHA-256 of the actual PNG, including its framing. The record hasher in
// platform/storage is private to the POSIX storage adapter.
std::string digest(std::span<const std::uint8_t> bytes, Budget budget) {
    constexpr std::uint32_t k[] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    std::array<std::uint32_t,8> state{0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                                      0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    const std::uint64_t bits = bytes.size()*8ULL;
    const auto padded = (bytes.size()+9+63)/64*64;
    for (std::size_t offset = 0; offset < padded; offset += 64) {
        if (!(offset % 65536)) budget.check();
        std::uint32_t w[64]{};
        for (unsigned i = 0; i < 64; ++i) {
            const auto at = offset+i;
            const auto byte = at < bytes.size() ? bytes[at] : at == bytes.size() ? 128 :
                at < padded-8 ? 0 : std::uint8_t(bits >> (8*(padded-at-1)));
            w[i/4] = (w[i/4]<<8) | byte;
        }
        for (unsigned i = 16; i < 64; ++i) {
            const auto x = w[i-15], y = w[i-2];
            w[i] = w[i-16] + (std::rotr(x,7)^std::rotr(x,18)^(x>>3)) + w[i-7]
                   + (std::rotr(y,17)^std::rotr(y,19)^(y>>10));
        }
        auto [a,b,c,d,e,f,g,h] = state;
        for (unsigned i = 0; i < 64; ++i) {
            const auto t = h + (std::rotr(e,6)^std::rotr(e,11)^std::rotr(e,25))
                + ((e&f)^(~e&g)) + k[i] + w[i];
            const auto u = (std::rotr(a,2)^std::rotr(a,13)^std::rotr(a,22)) + ((a&b)^(a&c)^(b&c));
            h = g; g = f; f = e; e = d+t; d = c; c = b; b = a; a = t+u;
        }
        const std::array delta{a,b,c,d,e,f,g,h};
        for (unsigned i = 0; i < 8; ++i) state[i] += delta[i];
    }
    std::string hex;
    for (auto word : state)
        for (int shift = 28; shift >= 0; shift -= 4)
            hex += "0123456789abcdef"[(word>>shift)&15];
    return hex;
}
} // namespace

void Inputs::prepare(const Artwork& art, const codex::rpc::Scratch& scratch, Budget budget) {
    if (art.images.empty()) return;
    if (art.images.size() > 4) throw Failure::Input;
    // Write in a new private directory. Moving a finished file into the
    // worker's cwd avoids opening a name the child could have pre-created.
    codex::rpc::Scratch staging;
    std::size_t remaining = gui::png_byte_limit;
    for (const auto* image : art.images) {
        budget.check();
        if (!image) throw Failure::Input;
        const auto name = "input-" + std::to_string(files_.size()+1) + ".png";
        const auto file = scratch.dir/name;
        if (fs::exists(fs::symlink_status(file))) throw Failure::Input;
        const auto png = gui::encode_rgba_png(*image);
        if (png.size() > remaining) throw Failure::Input;
        remaining -= png.size();
        const auto path = file.u8string();
        files_.push_back({name,{path.begin(),path.end()},digest(png,budget),png.size()});
        budget.check();
        staging.put(name.c_str(),png);
        fs::rename(staging.dir/name,file);
    }
}

Array Inputs::content(std::string_view prompt) const {
    Array result{Object{{"type","text"},{"text",prompt},{"text_elements",Array{}}}};
    for (const auto& file : files_)
        result.emplace_back(Object{{"type","localImage"},{"path",file.name},{"detail","original"}});
    return result;
}

void Inputs::check_message(const Json& item, std::string_view prompt) const {
    const auto& parts = item.at("content").list();
    if (parts.size() != files_.size()+1) throw Failure::Input;
    const auto& text = parts.front();
    if (text.at("type") != "text" || text.at("text") != prompt ||
        text.obj().size() != 2u+text.has("text_elements") ||
        (text.has("text_elements") && !text.at("text_elements").list().empty()))
        throw Failure::Input;
    for (std::size_t i = 0; i < files_.size(); ++i) {
        const auto& image = parts[i+1];
        if (image.at("type") != "localImage" || !files_[i].matches(image.at("path")) ||
            image.obj().size() != 2u+image.has("detail") ||
            (image.has("detail") && image.at("detail") != "original")) throw Failure::Input;
    }
}

void Inputs::check_origin(const Json& item, codex::rpc::ItemSource source) const {
    using codex::rpc::ItemSource;
    const auto* origin = item.find("inputImages");
    if (!origin) return; // Older items omit this field. Always require the actual user message.
    const auto& images = origin->list();
    if (images.empty() && (source == ItemSource::Started || source == ItemSource::Snapshot)) return;
    if (item.at("type") != "imageGeneration" || images.size() != files_.size()) throw Failure::Input;
    for (std::size_t i = 0; i < images.size(); ++i) {
        const auto& ref = images[i];
        if (!files_[i].matches(ref.at("path")) || ref.obj().size() != 1u+ref.has("sha256") ||
            (ref.has("sha256") && ref.at("sha256") != files_[i].sha256)) throw Failure::Input;
    }
}

void Inputs::check_files(const codex::rpc::Scratch& scratch, Budget budget) const {
    // Only after the single-use child has exited. A missing, substituted,
    // linked or changed input invalidates the result. Never open an echo.
    for (const auto& file : files_) {
        budget.check();
        const auto path = scratch.dir/file.name;
        if (!fs::is_regular_file(fs::symlink_status(path)) || fs::hard_link_count(path) != 1 ||
            fs::file_size(path) != file.size) throw Failure::Input;
        std::vector<std::uint8_t> bytes(file.size);
        std::ifstream stream(path,std::ios::binary);
        if (!stream.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size())) ||
            stream.peek() != std::char_traits<char>::eof() || digest(bytes,budget) != file.sha256)
            throw Failure::Input;
    }
}
} // namespace slopigment::studio::generation::wire
