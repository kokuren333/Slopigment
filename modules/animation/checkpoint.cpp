// SPDX-License-Identifier: Apache-2.0
#include "modules/animation/checkpoint.hpp"
#include "modules/core/checkpoint.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <random>
#include <set>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::animation {
namespace {
constexpr std::array<std::uint8_t, 8> magic{'S','L','A','N',1,0,0,0};
constexpr std::size_t max_tracks = 1024, max_records = 1024 * 1024, max_asset = 4096;
constexpr auto make_crc_table() {
    std::array<std::uint32_t, 256> table{};
    for (unsigned i = 0; i < table.size(); ++i) {
        auto c = std::uint32_t(i);
        for (unsigned bit=0; bit<8; ++bit) c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0u);
        table[i] = c;
    }
    return table;
}
constexpr auto crc_table = make_crc_table();
std::uint32_t crc(std::span<const std::uint8_t> bytes) {
    std::uint32_t state = ~std::uint32_t{0};
    for (auto b : bytes) state = (state >> 8) ^ crc_table[(state ^ b) & 255];
    return ~state;
}
[[noreturn]] void invalid(const char* message) { throw std::invalid_argument(message); }
struct Writer {
    std::vector<std::uint8_t> bytes;
    void check(std::size_t n) const {
        if (n > TimelineCheckpoint::max_bytes - bytes.size()) throw std::length_error("SLAN byte limit");
    }
    void put(std::uint64_t value, unsigned n) {
        check(n);
        for (unsigned i=0; i<n; ++i) bytes.push_back(static_cast<std::uint8_t>(value >> (8*i)));
    }
    void add(std::span<const std::uint8_t> source) {
        check(source.size());
        bytes.insert(bytes.end(), source.begin(), source.end());
    }
};
struct Reader {
    std::span<const std::uint8_t> bytes;
    auto take(std::size_t n) {
        if (n > bytes.size()) invalid("truncated SLAN");
        auto result=bytes.first(n); bytes=bytes.subspan(n); return result;
    }
    std::uint64_t get(unsigned n) {
        auto field=take(n); std::uint64_t value{};
        for (unsigned i=0; i<n; ++i) value |= std::uint64_t(field[i]) << (8*i);
        return value;
    }
    std::uint32_t u32() { return static_cast<std::uint32_t>(get(4)); }
};
struct Stage {
    std::filesystem::path dir;
    explicit Stage(const std::filesystem::path& parent) {
        std::random_device random;
        for (unsigned i=0; i<16; ++i) {
            auto candidate=parent / (".slan-stage-"+std::to_string(random())+"-"+std::to_string(random()));
            if (std::filesystem::create_directory(candidate)) { dir=std::move(candidate); return; }
        }
        throw std::runtime_error("could not reserve SLAN staging directory");
    }
    ~Stage() {
        std::error_code ec;
        std::filesystem::remove(dir / "pending", ec);
        std::filesystem::remove(dir, ec);
    }
};
void check_path(const std::filesystem::path& path) {
    if (path.extension() != ".slan") invalid("expected .slan path");
}
void require(Verdict status) { if (status != Verdict::Ready) invalid("invalid timeline record"); }
}

std::vector<std::uint8_t> TimelineCheckpoint::encode(const Timeline& timeline) {
    if (timeline.drawing()) throw std::logic_error("cannot checkpoint a drawing timeline");
    if (timeline.cels_.size() > max_cels || timeline.tracks_.size() > max_tracks ||
        timeline.references_.size() > max_records) throw std::length_error("SLAN record limit");
    if (timeline.revision_ == std::numeric_limits<std::uint64_t>::max()) invalid("SLAN revision exhausted");
    Writer out;
    out.add(magic); out.put(timeline.id_,8); out.put(timeline.revision_,8);
    out.put(timeline.width_,4); out.put(timeline.height_,4); out.put(timeline.frames_,4);
    out.put(timeline.rate_.numerator,4); out.put(timeline.rate_.denominator,4);
    out.put(timeline.cels_.size(),4); out.put(timeline.tracks_.size(),4);
    out.put(timeline.references_.size(),4);
    for (const auto& [id, cel] : timeline.cels_) {
        const auto& doc=*cel.document;
        const auto capacity=doc.color_capacity();
        const auto raster=core::checkpoint::encode(doc, capacity);
        out.put(id,8); out.put(doc.target().document,8);
        out.put(cel.locked,1); out.put(capacity == core::ColorCapacity::A4Dense,1);
        out.put(raster.size(),4); out.add(raster);
    }
    std::size_t exposures=0;
    for (const auto& [id, track] : timeline.tracks_) {
        if (track.exposures.size() > max_records - exposures) throw std::length_error("SLAN exposure limit");
        exposures+=track.exposures.size();
        out.put(id,8); out.put(static_cast<unsigned>(track.role),1); out.put(track.exposures.size(),4);
        for (const auto& [start, exposure] : track.exposures) {
            out.put(start,4); out.put(exposure.frames.end,4); out.put(exposure.cel,8);
        }
    }
    for (const auto& ref : timeline.references_) {
        out.put(ref.frames.begin,4); out.put(ref.frames.end,4);
        out.put(static_cast<unsigned>(ref.kind),1); out.put(ref.asset.size(),4);
        out.add({reinterpret_cast<const std::uint8_t*>(ref.asset.data()),ref.asset.size()});
    }
    out.put(crc(out.bytes),4);
    return std::move(out.bytes);
}

std::unique_ptr<Timeline> TimelineCheckpoint::decode(std::span<const std::uint8_t> bytes,
    std::uint64_t fresh_timeline,std::uint64_t first_document,core::HistoryLimits limits,
    core::ColorCapacity allowed_capacity) {
    if (bytes.size() > max_bytes) throw std::length_error("SLAN byte limit");
    if (bytes.size() < magic.size()+4) invalid("truncated SLAN");
    Reader checksum{bytes.last(4)};
    bytes=bytes.first(bytes.size()-4);
    if (checksum.u32()!=crc(bytes)) invalid("SLAN checksum mismatch");
    Reader in{bytes};
    if (!std::ranges::equal(in.take(magic.size()),magic)) invalid("not SLAN v1");
    const auto old_id=in.get(8), revision=in.get(8);
    if (!old_id || !fresh_timeline || fresh_timeline==old_id || !first_document ||
        revision==std::numeric_limits<std::uint64_t>::max()) invalid("SLAN identity");
    const auto width=in.u32(), height=in.u32(), frames=in.u32();
    if (width>std::uint32_t(std::numeric_limits<int>::max()) ||
        height>std::uint32_t(std::numeric_limits<int>::max())) invalid("SLAN dimensions");
    const Rate rate{in.u32(),in.u32()};
    const auto cel_count=in.u32(),track_count=in.u32(),ref_count=in.u32();
    if (cel_count>max_cels || track_count>max_tracks || ref_count>max_records ||
        (cel_count && first_document>std::numeric_limits<std::uint64_t>::max()-(cel_count-1)))
        invalid("SLAN record counts");
    auto timeline=std::make_unique<Timeline>(fresh_timeline,static_cast<int>(width),static_cast<int>(height),frames,rate);
    std::set<std::uint64_t> old_document_ids;
    std::vector<CelId> locks;
    for (std::uint32_t i=0;i<cel_count;++i) {
        const auto id=in.get(8),old_document=in.get(8);
        const auto flags=in.get(1), dense=in.get(1); const auto size=in.u32();
        if (!id || !old_document || timeline->cels_.contains(id) ||
            !old_document_ids.insert(old_document).second || flags>1 || dense>1 ||
            (dense && allowed_capacity != core::ColorCapacity::A4Dense) ||
            (old_document>=first_document && old_document-first_document<cel_count))
            invalid("SLAN cel identity/capacity");
        auto doc=core::checkpoint::decode(in.take(size),first_document+i,limits,
            dense ? core::ColorCapacity::A4Dense : core::ColorCapacity::Standard);
        if (doc->layers().width()!=static_cast<int>(width) ||
            doc->layers().height()!=static_cast<int>(height)) invalid("SLAN cel dimensions");
        timeline->cels_.emplace(id,Timeline::Cel{std::move(doc),false});
        if (flags) locks.push_back(id);
    }
    std::size_t exposures=0;
    for (std::uint32_t i=0;i<track_count;++i) {
        const auto id=in.get(8); const auto role=in.get(1); const auto n=in.u32();
        if (role>2 || n>max_records-exposures) invalid("SLAN track");
        exposures+=n; require(timeline->add_track(timeline->revision_,id,static_cast<TrackRole>(role)));
        for (std::uint32_t j=0;j<n;++j) {
            const Range range{in.u32(),in.u32()};
            require(timeline->expose(timeline->revision_,id,range,in.get(8)));
        }
    }
    for (std::uint32_t i=0;i<ref_count;++i) {
        const Range range{in.u32(),in.u32()};
        const auto kind=in.get(1); const auto size=in.u32();
        if (kind>2 || size>max_asset) invalid("SLAN reference");
        const auto name=in.take(size);
        require(timeline->add_reference(timeline->revision_,{range,static_cast<ReferenceKind>(kind),
            {reinterpret_cast<const char*>(name.data()),name.size()}}));
    }
    if (!in.bytes.empty()) invalid("SLAN trailing data");
    for (auto id:locks) timeline->cels_.at(id).locked=true;
    timeline->revision_=revision;
    return timeline;
}

void TimelineCheckpoint::save(const Timeline& timeline,const std::filesystem::path& path) {
    check_path(path);
    const auto bytes=encode(timeline);
    Stage stage(path.parent_path());
    const auto pending=stage.dir/"pending";
    std::ofstream file;
    file.exceptions(std::ios::failbit|std::ios::badbit);
    file.open(pending,std::ios::binary|std::ios::trunc);
    file.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    file.close();
    std::filesystem::rename(pending,path);
}

std::unique_ptr<Timeline> TimelineCheckpoint::open(const std::filesystem::path& path,
    std::uint64_t fresh_timeline,std::uint64_t first_document,core::HistoryLimits limits,
    core::ColorCapacity allowed_capacity) {
    check_path(path);
    std::ifstream file(path,std::ios::binary|std::ios::ate);
    if (!file) throw std::ios::failure("cannot open SLAN");
    const auto n=file.tellg();
    if (n<0) throw std::ios::failure("cannot read SLAN length");
    if (static_cast<std::uint64_t>(n)>max_bytes) throw std::length_error("SLAN byte limit");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(n));
    file.seekg(0);
    if ((!bytes.empty() && !file.read(reinterpret_cast<char*>(bytes.data()),n)) ||
        file.peek()!=std::char_traits<char>::eof() || file.bad()) throw std::ios::failure("cannot read complete SLAN");
    return decode(bytes,fresh_timeline,first_document,limits,allowed_capacity);
}
}
