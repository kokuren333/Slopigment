// SPDX-License-Identifier: Apache-2.0
constexpr bool file_support = true;
using Buffer = std::vector<std::uint8_t>;

struct Descriptor {
    int fd{-1};
    explicit Descriptor(int value) noexcept : fd(value) {}
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    ~Descriptor() { if (fd >= 0) ::close(fd); }
};

Error io_error() noexcept {
    switch (errno) {
    case ENOENT: return Error::Missing;
    case ENOSPC: case EDQUOT: return Error::NoSpace;
    case EFBIG: return Error::LimitExceeded;
    case EROFS: case EACCES: case EPERM: case ELOOP: return Error::Denied;
    default: return Error::Io;
    }
}

bool sync_file(int fd) noexcept {
    while (::fsync(fd) != 0) if (errno != EINTR) return false;
    return true;
}

Error transfer(int fd, std::span<std::uint8_t> bytes) noexcept {
    while (!bytes.empty()) {
        const auto n = ::read(fd, bytes.data(), bytes.size());
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return io_error();
        if (!n) return Error::Truncated;
        bytes = bytes.subspan(static_cast<std::size_t>(n));
    }
    return Error::None;
}

Error append(int fd, Bytes bytes) noexcept {
    while (!bytes.empty()) {
        const auto n = ::write(fd, bytes.data(), bytes.size());
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return n < 0 ? io_error() : Error::Io;
        bytes = bytes.subspan(static_cast<std::size_t>(n));
    }
    return Error::None;
}

// SHA-256 for links between complete records. A final partial block is
// consumed only in finish(), after any number of aligned file chunks.
using Digest = std::array<std::uint8_t, 32>;
class RecordHash {
    static constexpr std::uint32_t k[] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    std::array<std::uint32_t, 8> state{0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                                       0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    std::uint64_t length{};
    void compress(Bytes block) noexcept {
        std::uint32_t words[64];
        for (std::size_t i = 0; i < 16; ++i) {
            const auto* p = block.data() + 4 * i;
            words[i] = (std::uint32_t{p[0]} << 24) | (std::uint32_t{p[1]} << 16) |
                       (std::uint32_t{p[2]} << 8) | p[3];
        }
        auto [a,b,c,d,e,f,g,h] = state;
        for (std::size_t i = 0; i < 64; ++i) {
            if (i >= 16) {
                const auto x = words[i - 15], y = words[i - 2];
                words[i] = words[i - 16] + (std::rotr(x, 7) ^ std::rotr(x, 18) ^ (x >> 3)) +
                           words[i - 7] + (std::rotr(y, 17) ^ std::rotr(y, 19) ^ (y >> 10));
            }
            const auto choose = (e & f) ^ (~e & g);
            const auto majority = (a & b) ^ (b & c) ^ (c & a);
            const auto t = h + (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) +
                           choose + k[i] + words[i];
            const auto sum = (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) + majority;
            h = g; g = f; f = e; e = d + t; d = c; c = b; b = a;
            a = t + sum;
        }
        const std::array add{a,b,c,d,e,f,g,h};
        for (std::size_t i = 0; i < state.size(); ++i) state[i] += add[i];
    }
public:
    template<std::size_t N> void add(const std::array<std::uint8_t, N>& chunk) noexcept {
        static_assert(N % 64 == 0);
        for (std::size_t i = 0; i < N; i += 64) compress(Bytes{chunk}.subspan(i, 64));
        length += N;
    }
    Digest finish(Bytes input) noexcept {
        const auto bits = 8 * (length + input.size());
        while (input.size() >= 64) {
            compress(input.first(64));
            input = input.subspan(64);
        }
        std::array<std::uint8_t, 64> last{};
        std::copy(input.begin(), input.end(), last.begin());
        last[input.size()] = 0x80;
        if (input.size() >= 56) {
            compress(last);
            last.fill(0);
        }
        for (unsigned i = 0; i < 8; ++i) last[63 - i] = static_cast<std::uint8_t>(bits >> (8 * i));
        compress(last);
        Digest result;
        for (std::size_t i = 0; i < result.size(); ++i)
            result[i] = static_cast<std::uint8_t>(state[i / 4] >> (24 - 8 * (i % 4)));
        return result;
    }
};

// A checkpoint references its parent. A main identifies the exact checkpoint
// it retired, so a crash between rename and unlink cannot revive the latter.
constexpr std::array<std::uint8_t, 4> file_magic{'S', 'L', 'P', 'F'};
constexpr std::size_t prefix_size = 64;
struct Stamp {
    std::uint64_t revision{};
    Digest hash{};
    bool operator==(const Stamp&) const = default;
};
struct Record {
    std::optional<Stamp> stamp, related;
    bool legacy{};
    LayerId last_layer_id{};
};

std::uint32_t payload_crc(Bytes bytes) {
    auto tail = bytes.last(checksum_bytes);
    std::uint32_t crc{};
    read(tail, crc);
    return crc;
}

Buffer prefix(const Record& record, bool recovery, Bytes payload) {
    Buffer bytes;
    bytes.reserve(prefix_size);
    bytes.insert(bytes.end(), file_magic.begin(), file_magic.end());
    write(bytes, std::uint16_t{1});
    write(bytes, static_cast<std::uint8_t>(recovery));
    write(bytes, static_cast<std::uint8_t>(record.related.has_value()));
    const auto related = record.related.value_or(Stamp{});
    write(bytes, record.stamp->revision);
    write(bytes, related.revision);
    bytes.insert(bytes.end(), related.hash.begin(), related.hash.end());
    write(bytes, payload_crc(payload));
    write(bytes, checksum(bytes));
    return bytes;
}

Error unpack(Bytes& bytes, bool recovery, Record& record) {
    if (bytes.size() < magic.size()) return Error::Truncated;
    if (!recovery && std::equal(magic.begin(), magic.end(), bytes.begin())) {
        record = {Stamp{}, {}, true};
        return Error::None;
    }
    if (!std::equal(file_magic.begin(), file_magic.end(), bytes.begin())) return Error::BadMagic;
    if (bytes.size() < prefix_size + checksum_bytes) return Error::Truncated;
    const auto original = bytes.first(prefix_size - checksum_bytes);
    bytes = bytes.subspan(file_magic.size());
    std::uint16_t version{};
    std::uint8_t role{}, linked{};
    Stamp stamp, related;
    std::uint32_t crc{}, body_crc{};
    read(bytes, version);
    read(bytes, role);
    read(bytes, linked);
    read(bytes, stamp.revision);
    read(bytes, related.revision);
    std::copy_n(bytes.begin(), related.hash.size(), related.hash.begin());
    bytes = bytes.subspan(related.hash.size());
    read(bytes, body_crc);
    read(bytes, crc);
    if (version != 1 || role != recovery || linked > 1 ||
        (linked && (stamp.revision < related.revision ||
                    (stamp.revision == related.revision && recovery) || related.hash == Digest{})) ||
        (!linked && related != Stamp{})) return Error::UnsupportedVersion;
    if (crc != checksum(original) || body_crc != payload_crc(bytes))
        return Error::ChecksumMismatch;
    record = {stamp, linked ? std::optional{related} : std::nullopt, false};
    return Error::None;
}

constexpr int read_flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
Error length_of(int fd, std::size_t limit, std::size_t& length) {
    struct stat info{};
    if (::fstat(fd, &info) != 0) return io_error();
    if (!S_ISREG(info.st_mode) || info.st_nlink != 1) return Error::Denied;
    if (info.st_size < 0 || static_cast<std::uint64_t>(info.st_size) > limit + prefix_size)
        return Error::LimitExceeded;
    length = static_cast<std::size_t>(info.st_size);
    return Error::None;
}

Error check_end(int fd) {
    std::uint8_t extra;
    ssize_t n;
    do { n = ::read(fd, &extra, 1); } while (n < 0 && errno == EINTR);
    return n == 0 ? Error::None : n < 0 ? io_error() : Error::TrailingData;
}

Error read_record(int dir, bool recovery, std::uint64_t project_id, std::size_t limit,
                  Buffer& buffer, Record& record, Project* output = nullptr) {
    Descriptor input(::openat(dir, recovery ? recovery_name : saved_name, read_flags));
    if (input.fd < 0) return io_error();
    std::size_t length{};
    if (auto e = length_of(input.fd, limit, length); e != Error::None) return e;
    buffer.resize(length);
    if (auto e = transfer(input.fd, buffer); e != Error::None) return e;
    if (auto e = check_end(input.fd); e != Error::None) return e;
    Bytes bytes = buffer;
    Record parsed;
    if (auto e = unpack(bytes, recovery, parsed); e != Error::None) return e;
    Project project;
    if (auto e = parse(bytes, project, limit, output != nullptr); e != Error::None) return e;
    if (project_id && project.project_id != project_id) return Error::InvalidProjectId;
    parsed.stamp->hash = RecordHash{}.finish(buffer);
    parsed.last_layer_id = project.last_layer_id;
    if (output) *output = std::move(project);
    record = parsed;
    return Error::None;
}

// Read back a staged record or recheck an already validated on-disk record.
// Optional byte comparisons are in addition to the complete record hash.
Error verify_file(int fd, std::size_t limit, bool legacy, Bytes header, Bytes payload, Digest* hash) {
    std::size_t remaining{};
    if (auto e = length_of(fd, limit, remaining); e != Error::None) return e;
    RecordHash stream;
    if (!legacy) {
        std::array<std::uint8_t, prefix_size> actual;
        if (remaining < actual.size()) return Error::ChecksumMismatch;
        if (auto e = transfer(fd, actual); e != Error::None) return e;
        if (!header.empty() && !std::ranges::equal(header, actual)) return Error::ChecksumMismatch;
        if (hash) stream.add(actual);
        remaining -= actual.size();
    }
    if (!payload.empty() && payload.size() != remaining) return Error::ChecksumMismatch;
    std::array<std::uint8_t, 32768> scratch;
    for (;;) {
        auto part = std::span{scratch}.first(std::min(scratch.size(), remaining));
        if (auto e = transfer(fd, part); e != Error::None) return e;
        if (!payload.empty()) {
            if (!std::equal(part.begin(), part.end(), payload.begin())) return Error::ChecksumMismatch;
            payload = payload.subspan(part.size());
        }
        remaining -= part.size();
        if (!remaining) {
            if (hash) *hash = stream.finish(part);
            return check_end(fd);
        }
        if (hash) stream.add(scratch);
    }
}

// Exclusive creation, never truncate a leftover from a previous interruption.
struct Staging {
    int dir;
    char name[64]{};
    bool owned{};
    struct stat original{};
    bool owns_name() const {
        struct stat current{};
        return owned && ::fstatat(dir, name, &current, AT_SYMLINK_NOFOLLOW) == 0 &&
               current.st_dev == original.st_dev && current.st_ino == original.st_ino;
    }
    ~Staging() { if (owns_name()) ::unlinkat(dir, name, 0); }

    Error prepare(Bytes header, Bytes payload, Progress progress) {
        int fd = -1;
        for (unsigned i = 0; i < 128; ++i) {
            std::snprintf(name, sizeof(name), ".slpf-%ld-%u.tmp", static_cast<long>(::getpid()), i);
            fd = ::openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
            if (fd >= 0) break;
            if (errno != EEXIST) return io_error();
        }
        if (fd < 0) return Error::Busy;
        Descriptor file(fd);
        if (::fstat(fd, &original) != 0) return io_error();
        owned = true;
        if (auto e = append(fd, header); e != Error::None) return e;
        const auto total = header.size() + payload.size();
        while (!payload.empty()) {
            if (progress.proceed && !progress.proceed(progress.context, Phase::Writing,
                                                       total - payload.size(), total))
                return Error::Cancelled;
            const auto chunk = payload.first(std::min<std::size_t>(payload.size(), 256 * 1024));
            if (auto e = append(fd, chunk); e != Error::None) return e;
            payload = payload.subspan(chunk.size());
        }
        if (!sync_file(fd)) return io_error();
        if (::close(std::exchange(file.fd, -1)) != 0) return io_error();
        return Error::None;
    }

    // Check all staged bytes against the already validated frozen snapshot.
    Error verify(Bytes header, Bytes payload, Digest* hash = nullptr) const {
        Descriptor file(::openat(dir, name, read_flags));
        if (file.fd < 0) return io_error();
        if (!owns_name()) return Error::Stale;
        return verify_file(file.fd, payload.size(), false, header, payload, hash);
    }
};
