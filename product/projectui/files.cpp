// SPDX-License-Identifier: Apache-2.0
#include "product/projectui/files.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::projectui {
namespace fs = std::filesystem;
namespace {
struct Staging {
    Path dir, file;
    ~Staging() {
        std::error_code ec;
        fs::remove(file,ec);
        fs::remove(dir,ec);
    }
};

bool matches(const Path& path, Bytes bytes) {
    std::ifstream in(path,std::ios::binary);
    std::array<std::uint8_t,16384> block;
    while (!bytes.empty()) {
        const auto n = std::min(block.size(),bytes.size());
        if (!in.read(reinterpret_cast<char*>(block.data()),std::streamsize(n)) ||
            !std::equal(bytes.begin(),bytes.begin()+n,block.begin())) return false;
        bytes = bytes.subspan(n);
    }
    return in.peek()==std::char_traits<char>::eof() && !in.bad();
}
}

Version inspect(const Path& file) {
    if (file.empty() || file.native().find(Path::value_type{}) != Path::string_type::npos)
        throw std::invalid_argument("file name");
    const auto state = fs::symlink_status(file);
    if (state.type()==fs::file_type::not_found) return {};
    if (!fs::is_regular_file(state)) throw std::invalid_argument("file type");
    return Stamp{fs::file_size(file),fs::last_write_time(file)};
}

Buffer read_file(const Path& file, std::size_t limit) {
    const auto before = inspect(file);
    if (!before || !before->size || before->size > limit) throw std::length_error("file size");
    Buffer data(static_cast<std::size_t>(before->size));
    std::ifstream stream(file,std::ios::binary);
    stream.read(reinterpret_cast<char*>(data.data()),std::streamsize(data.size()));
    if (!stream || stream.peek()!=std::char_traits<char>::eof() || stream.bad() || before!=inspect(file))
        throw std::runtime_error("incomplete or changed input");
    return data;
}

bool publish(const Path& destination, Version expected, const Encoder& encode, Bytes previous) {
    // An exclusive staging directory in the destination's parent keeps the
    // final operation on one volume. Never delete a destination to retry.
    if ((!expected && !previous.empty()) || expected!=inspect(destination)) return false;
    for (int i=0; i<32; ++i) {
        auto dir = destination.parent_path()/(".slopigment-save-"+std::to_string(i));
        auto file = dir/"output";
        if (!fs::create_directory(dir)) continue;
        Staging stage{std::move(dir),std::move(file)};
        if (!encode(stage.file) || !fs::is_regular_file(fs::symlink_status(stage.file)) ||
            !fs::file_size(stage.file) || expected!=inspect(destination)) return false;
        std::error_code error;
        if (expected) {
            if (!previous.empty() && (!matches(destination,previous) || expected!=inspect(destination)))
                return false;
            fs::rename(stage.file,destination,error);
        } else fs::create_hard_link(stage.file,destination,error); // atomic no-clobber
        return !error;
    }
    return false;
}

bool write_file(const Path& path, Version expected, Bytes data, Bytes previous) {
    return !data.empty() && publish(path,expected,[&](const Path& file) {
        std::ofstream stream(file,std::ios::binary);
        stream.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()));
        stream.close();
        return stream && matches(file,data);
    },previous);
}
} // namespace slopigment::studio::projectui
