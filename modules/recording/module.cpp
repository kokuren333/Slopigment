// SPDX-License-Identifier: Apache-2.0
#include "modules/recording/module.hpp"

#include <array>
#include <cstring>
#include <deque>
#include <new>
#include <ostream>
#include <type_traits>
#include <utility>

namespace slopigment::studio::recording {
namespace {
auto& payload(Command& command) noexcept { return command.samples; }
auto& payload(Frame& frame) noexcept { return frame.pixels; }

Failure validate(const Command& command, const Settings& settings) noexcept {
    if (command.target.document != settings.source) return Failure::WrongSource;
    if (!command.target.layer) return Failure::InvalidItem;
    if (command.origin != Origin::Human && command.origin != Origin::Assistant &&
        command.origin != Origin::Automation) return Failure::InvalidItem;
    if (command.samples.size() > settings.max_elements) return Failure::TooLarge;
    switch (command.action) {
    case Action::Stroke: {
        const auto& brush = command.brush;
        if (command.samples.empty() || brush.radius < 1 || brush.radius > Canvas::max_radius ||
            brush.spacing < 0 || brush.spacing > brush.radius) return Failure::InvalidItem;
        return Failure::None;
    }
    case Action::Cancel:
    case Action::Undo:
    case Action::Redo:
        return command.samples.empty() ? Failure::None : Failure::InvalidItem;
    }
    return Failure::InvalidItem;
}

Failure validate(const Frame& frame, const Settings& settings) noexcept {
    if (frame.source != settings.source) return Failure::WrongSource;
    const auto area = std::uint64_t{frame.width} * frame.height;
    if (area > settings.max_elements) return Failure::TooLarge;
    if (!area || area != frame.pixels.size()) return Failure::InvalidItem;
    return Failure::None;
}
} // namespace

template<class Item>
void Queue<Item>::observe(Micros now_us) noexcept {
    status_.last_input_us = now_us;
    if (now_us >= status_.last_us) {
        status_.last_us = now_us;
    } else if (status_.regressions != std::numeric_limits<std::uint64_t>::max()) {
        ++status_.regressions;
    }
}

template<class Item>
void Queue<Item>::fail(Failure cause) noexcept {
    status_.state = State::Failed;
    status_.failure = cause;
}

template<class Item>
bool Queue<Item>::start(Micros now_us, Settings settings) noexcept {
    if (status_.state == State::Running || status_.pending) return false;
    entries_.reset();
    data_.reset();
    head_ = 0;
    status_ = {};
    status_.settings = settings;
    status_.start_us = now_us;
    observe(now_us);

    // Bound both arrays before multiplying. Never retain the previous run's storage.
    const auto slots = settings.slots;
    const auto limit = settings.max_elements;
    if (!settings.source || !settings.destination || !slots || !limit ||
        slots > max_bytes / sizeof(Entry) ||
        limit > (max_bytes / slots - sizeof(Entry)) / sizeof(Element)) {
        fail(Failure::InvalidSettings);
        return false;
    }
    try {
        auto entries = std::make_unique<Entry[]>(slots);
        data_ = std::make_unique<Element[]>(slots * limit);
        entries_ = std::move(entries);
    } catch (const std::bad_alloc&) {
        fail(Failure::Allocation);
        return false;
    }
    status_.reserved_bytes = slots * (sizeof(Entry) + limit * sizeof(Element));
    status_.state = State::Running;
    return true;
}

template<class Item>
bool Queue<Item>::stop(Micros now_us) noexcept {
    if (status_.state != State::Running) return false;
    observe(now_us);
    status_.state = State::Stopped;
    return true;
}

template<class Item>
bool Queue<Item>::cancel(Micros now_us) noexcept {
    if (status_.state != State::Running) return false;
    observe(now_us);
    status_.state = State::Cancelled;
    status_.pending = status_.payload_bytes = 0;
    return true;
}

template<class Item>
bool Queue<Item>::fail_output(Micros now_us) noexcept {
    if (!entries_ || status_.state == State::Failed || status_.state == State::Cancelled) return false;
    if (status_.state == State::Running) observe(now_us);
    fail(Failure::Output);
    return true;
}

template<class Item>
void Queue<Item>::drop(std::uint64_t sequence) noexcept {
    if (!status_.dropped) status_.first_dropped = sequence;
    status_.last_dropped = sequence;
    ++status_.dropped;
}

template<class Item>
Push Queue<Item>::push(Micros now_us, Item item, std::uint64_t source_order) noexcept {
    if (status_.state != State::Running) return Push::Inactive;
    observe(now_us);
    const auto& settings = status_.settings;
    if (const auto error = validate(item, settings); error != Failure::None) {
        fail(error);
        return Push::Failed;
    }
    if (status_.accepted == std::numeric_limits<std::uint64_t>::max()) {
        fail(Failure::SequenceExhausted);
        return Push::Failed;
    }

    const auto sequence = status_.accepted + 1;
    const bool full = status_.pending == settings.slots;
    if (full) {
        if constexpr (std::is_same_v<Item, Command>) {
            drop(sequence);
            fail(Failure::CommandOverflow);
            return Push::Failed;
        } else {
            drop(entries_[head_].sequence);
            remove_head();
        }
    }
    const auto slot = (head_ + status_.pending) % settings.slots;
    auto& input = payload(item);
    auto* storage = data_.get() + slot * settings.max_elements;
    // The input may itself be a view of the frame being replaced.
    static_assert(std::is_trivially_copyable_v<Element>);
    if (!input.empty()) std::memmove(storage, input.data(), input.size_bytes());
    input = {storage, input.size()};
    entries_[slot] = {sequence, now_us, status_.elapsed_us(), source_order, item};
    status_.payload_bytes += input.size_bytes();
    ++status_.pending;
    ++status_.accepted;
    return full ? Push::ReplacedOldest : Push::Stored;
}

template<class Item>
const typename Queue<Item>::Entry* Queue<Item>::front(Micros through_us) const noexcept {
    if (!status_.pending || entries_[head_].elapsed_us > through_us) return nullptr;
    return &entries_[head_];
}

template<class Item>
const typename Queue<Item>::Entry* Queue<Item>::at(std::size_t offset) const noexcept {
    if (offset >= status_.pending) return nullptr;
    return &entries_[(head_ + offset) % status_.settings.slots];
}

template<class Item>
void Queue<Item>::remove_head() noexcept {
    status_.payload_bytes -= payload(entries_[head_].item).size_bytes();
    head_ = (head_ + 1) % status_.settings.slots;
    --status_.pending;
}

template<class Item>
bool Queue<Item>::pop() noexcept {
    if (!status_.pending) return false;
    remove_head();
    ++status_.consumed;
    return true;
}

template class Queue<Command>;
template class Queue<Frame>;

namespace {
struct Position {
    std::uint64_t revision{};
    std::size_t undo{}, redo{};
};

// One bounded buffer for both input types. Never serialize native structs,
// padding or addresses. A partial record is outside the confirmed prefix.
struct Writer {
    Status run;
    std::ostream& stream;
    ExportOptions options;
    ExportResult result{};

    bool fail(Failure cause) noexcept {
        result.outcome = Outcome::Failed;
        result.failure = cause;
        return false;
    }

    bool cancelled() noexcept {
        if (!options.cancel.stop_requested()) return false;
        result.outcome = Outcome::Cancelled;
        return true;
    }

    bool begin() noexcept {
        result.dropped = run.dropped;
        if (!run.settings.source || run.state == State::Failed || run.state == State::Cancelled)
            return fail(Failure::Incomplete);
        if (!options.max_frames || !options.max_bytes || options.max_bytes > ExportOptions::byte_limit ||
            options.after_sequence > run.accepted) return fail(Failure::InvalidSettings);
        result.last_sequence = options.after_sequence;
        const auto past = run.accepted - run.pending;
        if (past > options.after_sequence) result.unavailable = past - options.after_sequence;
        if (run.state == State::Running) result.outcome = Outcome::Pending;
        else if (run.dropped || result.unavailable) result.outcome = Outcome::Gaps;
        return !cancelled();
    }

    bool fits(Micros elapsed, std::uint64_t area) noexcept {
        if (cancelled()) return false;
        if (elapsed > options.through_us) {
            result.outcome = Outcome::Pending;
            return false;
        }
        const auto left = options.max_bytes - result.bytes;
        if (result.frames == options.max_frames || left < frame_header_bytes ||
            area > (left - frame_header_bytes) / 4) {
            result.required_bytes = frame_header_bytes + area * 4;
            if (result.required_bytes > ExportOptions::byte_limit) return fail(Failure::TooLarge);
            result.outcome = Outcome::Limit;
            return false;
        }
        return true;
    }

    template<class Entry, class Pixel>
    bool write(const Entry& entry, std::uint32_t width, std::uint32_t height,
               Position position, Pixel pixel) {
        std::array<char, 4096> buffer;
        std::size_t used = 0;
        const auto put = [&](std::uint64_t value, unsigned bytes) {
            for (unsigned i = 0; i < bytes; ++i) {
                buffer[used++] = static_cast<char>(value & 255);
                value >>= 8;
            }
        };
        constexpr bool ink = std::is_same_v<Entry, CommandQueue::Entry>;
        for (char c : {'S', 'L', 'R', '1'}) buffer[used++] = c;
        put(static_cast<unsigned>(ink ? Track::Commands : Track::Screen), 1);
        if constexpr (ink) {
            put(1 + static_cast<unsigned>(entry.item.action), 1);
            put(1 + static_cast<unsigned>(entry.item.origin), 1);
            put(0, 1);
        } else put(0, 3);
        put(width, 4);
        put(height, 4);
        put(run.settings.source, 8);
        put(run.settings.destination, 8);
        put(entry.sequence, 8);
        put(entry.source_order, 8);
        put(entry.input_us, 8);
        put(entry.elapsed_us, 8);
        if constexpr (ink) {
            put(entry.item.stroke_id, 8);
            put(entry.item.target.layer, 8);
        } else {
            put(0, 8);
            put(0, 8);
        }
        put(position.revision, 8);
        put(position.undo, 8);
        put(position.redo, 8);
        put(run.start_us, 8);
        const auto count = static_cast<std::size_t>(width) * height;
        std::size_t i = 0;
        while (i < count) {
            if (cancelled()) return false;
            while (used < buffer.size() && i < count) put(pixel(i++), 4);
            try {
                // ostream::write hides a positive short count. Advance only by
                // what this test sink accepted and never spin on zero progress.
                std::size_t offset = 0;
                while (offset < used) {
                    if (cancelled()) return false;
                    if (!stream.good() || !stream.rdbuf()) return fail(Failure::Output);
                    const auto left = static_cast<std::streamsize>(used - offset);
                    const auto written = stream.rdbuf()->sputn(buffer.data() + offset, left);
                    if (written <= 0 || written > left) return fail(Failure::Output);
                    offset += static_cast<std::size_t>(written);
                }
                if (i == count) stream.flush();
                if (!stream) return fail(Failure::Output);
            } catch (...) {
                return fail(Failure::Output);
            }
            used = 0;
        }
        ++result.frames;
        result.bytes += frame_header_bytes + count * 4;
        result.last_sequence = entry.sequence;
        result.revision = position.revision;
        result.undo = position.undo;
        result.redo = position.redo;
        return true;
    }
};

// Keep the host IDs at the boundary. A LayerModel reconstructed bottom-up
// can have different IDs (e.g. after deleting or reordering a layer).
std::size_t layer_index(const LayerModel& image, LayerId id) {
    for (std::size_t i = 1; i < image.layer_count(); ++i)
        if (image.layer_at(i).id == id) return i;
    return 0;
}

Failure check_seed(const ReplaySeed& seed, std::size_t& tiles) {
    if (!seed.image || !seed.max_edits || seed.max_edits > 4096 ||
        !seed.max_tile_bytes || seed.max_tile_bytes > ReplaySeed::tile_limit)
        return Failure::InvalidSettings;
    const auto& image = *seed.image;
    if (image.layer_count() < 2) return Failure::InvalidSettings;
    if (image.layer_count() > 257 || seed.undo.size() > seed.max_edits ||
        seed.redo.size() > seed.max_edits - seed.undo.size()) return Failure::TooLarge;
    for (std::size_t i = 1; i < image.layer_count(); ++i)
        tiles += image.canvas(image.layer_at(i).id).tile_count();
    for (auto stack : {seed.undo, seed.redo}) {
        for (const auto& item : stack) {
            const auto* alt = item.alternate;
            if (!alt || alt->width() != image.width() || alt->height() != image.height() ||
                !layer_index(image, item.layer) || !layer_index(*alt, item.layer))
                return Failure::History;
            tiles += alt->canvas(item.layer).tile_count();
            if (tiles > seed.max_tile_bytes / Canvas::tile_bytes()) return Failure::TooLarge;
        }
    }
    return tiles > seed.max_tile_bytes / Canvas::tile_bytes() ? Failure::TooLarge : Failure::None;
}

struct Edit {
    std::uint64_t stroke_id;
    LayerId layer;
    Canvas alternate;
};

struct Player {
    ReplaySeed seed;
    LayerModel image;
    std::deque<Edit> undo, redo;
    std::uint64_t revision;
    std::size_t tiles;

    Player(ReplaySeed initial, std::size_t count)
        : seed(initial), image(seed.image->width(), seed.image->height()),
          revision(seed.revision), tiles(count) {
        for (std::size_t i = 1; i < seed.image->layer_count(); ++i) {
            const auto info = seed.image->layer_at(i);
            const auto id = i == 1 ? image.selected_id() : image.create_layer();
            image.set_visible(id, info.visible);
            image.set_opacity(id, info.opacity);
            image.selected_canvas() = seed.image->canvas(info.id);
        }
        const auto copy = [](auto& history, auto entries) {
            for (const auto& e : entries)
                history.push_back({e.stroke_id, e.layer, e.alternate->canvas(e.layer)});
        };
        copy(undo, seed.undo);
        copy(redo, seed.redo);
    }

    Failure apply(const Command& command, const std::stop_token& stop) {
        if (command.target.revision != revision) return Failure::StaleRevision;
        const auto layer = command.target.layer;
        const auto index = layer_index(*seed.image, layer);
        if (!index) return Failure::WrongLayer;
        const auto info = image.layer_at(index);
        image.select_layer(info.id);
        if (command.action == Action::Cancel) return Failure::None;
        if (!info.visible || !info.opacity) return Failure::WrongLayer;
        if (revision == std::numeric_limits<std::uint64_t>::max()) return Failure::SequenceExhausted;
        auto& ink = image.selected_canvas();
        if (command.action == Action::Stroke) {
            for (const auto& edit : redo) tiles -= edit.alternate.tile_count();
            redo.clear();
            if (undo.size() == seed.max_edits) {
                tiles -= undo.front().alternate.tile_count();
                undo.pop_front();
            }
            // 'tiles' includes the pre-stroke image, which becomes the backup.
            // Bound expansion of the working layer and the core's contact backup.
            static_assert(Canvas::tile_bytes() == 64 * 64 * sizeof(std::uint16_t));
            const auto dense = static_cast<std::size_t>((image.width() + 63) / 64) *
                               static_cast<std::size_t>((image.height() + 63) / 64);
            if (tiles + 2 * dense > seed.max_tile_bytes / Canvas::tile_bytes())
                return Failure::TooLarge;
            undo.push_back({command.stroke_id, layer, ink});
            Stroke pen(ink, command.brush);
            Bounds damage;
            for (auto sample : command.samples) {
                if (stop.stop_requested()) return Failure::None; // discard the isolated player
                damage.include(pen.append(sample));
            }
            if (damage.empty()) return Failure::InvalidItem;
            tiles += ink.tile_count();
        } else {
            auto& from = command.action == Action::Undo ? undo : redo;
            auto& to = command.action == Action::Undo ? redo : undo;
            if (from.empty() || from.back().layer != layer ||
                (command.stroke_id && from.back().stroke_id != command.stroke_id))
                return Failure::History;
            std::swap(ink, from.back().alternate);
            to.push_back(std::move(from.back()));
            from.pop_back();
        }
        ++revision;
        return Failure::None;
    }
};
} // namespace

ExportResult export_frames(const FrameQueue& frames, std::ostream& stream, ExportOptions options) noexcept {
    Writer output{frames.status(), stream, options};
    if (!output.begin()) return output.result;
    for (std::size_t i = 0; const auto* entry = frames.at(i); ++i) {
        if (entry->sequence <= options.after_sequence) continue;
        const auto& frame = entry->item;
        if (!output.fits(entry->elapsed_us, frame.pixels.size()) ||
            !output.write(*entry, frame.width, frame.height, {},
                          [&](std::size_t n) { return frame.pixels[n]; })) break;
    }
    return output.result;
}

ExportResult replay(const CommandQueue& commands, ReplaySeed seed, std::ostream& stream,
                    ExportOptions options) noexcept {
    Writer out{commands.status(), stream, options};
    if (!out.begin()) return out.result;
    if (out.run.state != State::Stopped || out.run.consumed || out.run.dropped) {
        out.fail(Failure::Incomplete);
        return out.result;
    }
    if (seed.document != out.run.settings.source) {
        out.fail(Failure::WrongSource);
        return out.result;
    }
    try {
        std::size_t tiles = 0;
        if (const auto error = check_seed(seed, tiles); error != Failure::None) {
            out.fail(error);
            return out.result;
        }
        const auto width = static_cast<std::uint32_t>(seed.image->width());
        const auto height = static_cast<std::uint32_t>(seed.image->height());
        out.result.revision = seed.revision;
        out.result.undo = seed.undo.size();
        out.result.redo = seed.redo.size();
        const auto area = std::uint64_t{width} * height;
        if (const auto* first = commands.at(0); !first ||
            (!options.after_sequence && !out.fits(first->elapsed_us, area)))
            return out.result;
        Player player(seed, tiles);
        // The common single, fully visible black layer needs one tile lookup:
        // over white paper, gray and the layer's alpha are exact complements.
        const auto first_layer = player.image.layer_at(1);
        const bool direct = player.image.layer_count() == 2 && first_layer.visible &&
                            first_layer.opacity == 65535;
        for (std::size_t i = 0; const auto* entry = commands.at(i); ++i) {
            const bool skip = entry->sequence <= options.after_sequence;
            if (out.cancelled() || (!skip && !out.fits(entry->elapsed_us, area)))
                break;
            const auto error = player.apply(entry->item, options.cancel);
            if (out.cancelled()) break;
            if (error != Failure::None) {
                out.fail(error);
                break;
            }
            if (skip) {
                out.result.revision = player.revision;
                out.result.undo = player.undo.size();
                out.result.redo = player.redo.size();
                continue;
            }
            const auto& ink = player.image.selected_canvas();
            const auto pixel = [&](std::size_t n) {
                const auto x = static_cast<int>(n % width), y = static_cast<int>(n / width);
                const auto alpha = ink.alpha(x, y);
                const auto gray = direct ? 65535u - alpha : player.image.sample_gray(x, y);
                return (gray << 16) | alpha;
            };
            if (!out.write(*entry, width, height,
                           {player.revision, player.undo.size(), player.redo.size()}, pixel)) break;
        }
    } catch (const std::bad_alloc&) {
        out.fail(Failure::Allocation);
    }
    return out.result;
}

std::span<const Operation> operations() noexcept {
    static constexpr Operation table[]{
        {"recording.status", "Inspect", "記録状態と通し番号を読む", "{}", Effect::Read},
        {"recording.start", "Start", "対象と出力先を指定して記録を始める",
         R"({"now_us":0,"settings":{"source":7,"destination":11,"slots":2,"max_elements":4}})", Effect::Change},
        {"recording.stop", "Stop", "未読分を残して停止する", R"({"now_us":8})", Effect::Change},
        {"recording.cancel", "CancelRun", "この記録だけ取り消し未読分を破棄する", R"({"now_us":6})", Effect::Change},
        {"recording.fail_output", "OutputFailed", "この記録の出力障害を通知する", R"({"now_us":7})", Effect::Change},
        {"recording.command", "RecordCommand", "確定した一筆、筆の取消、Undo・Redo を記録する",
         R"({"now_us":5,"command":{"target":{"document":7,"revision":0,"layer":1},"origin":"Human","action":"Stroke","samples":[{"x":1,"y":0,"pressure":35000,"contact":true}],"stroke_id":1}})",
         Effect::Change, Track::Commands},
        {"recording.frame", "RecordFrame", "合成画面の一枚を記録する",
         R"({"now_us":5,"frame":{"source":7,"width":2,"height":1,"pixels":[7,9]}})", Effect::Change, Track::Screen},
        {"recording.peek", "Peek", "指定時刻までの未読項目を確認する",
         R"({"offset":0,"through_us":5})", Effect::Read},
        {"recording.pop", "Pop", "先頭の処理完了を通知する", "{}", Effect::Change},
        {"recording.replay", "ReplayTo", "独立した原稿で操作を再生し試験出力する",
         R"({"seed":{"document":7,"revision":0,"image":"blank2x1"},"stream":"test"})", Effect::Stream, Track::Commands},
        {"recording.export_frames", "ExportTo", "画面を件数と容量の範囲で試験出力する",
         R"({"stream":"test","options":{"max_frames":1,"max_bytes":120}})", Effect::Stream, Track::Screen}
    };
    static_assert(std::size(table) == std::variant_size_v<Arguments>);
    return table;
}

std::string_view operation_types_json() noexcept {
    // Compact type dictionary for the typed boundary, not a second dispatcher.
    // Each operation selects its argument object by input_type.
    return R"json({
 "version":1,"bindings":{"cpp":true,"gui":false,"cli":false,"mcp_list":false,"mcp_call":false},
 "device":"synthetic","permission":"host_local_handles_only","history":"isolated_stroke_history",
 "fields":{
  "Request":{"id":"string","version":"u32","track":"Track","expected_order":"u64","arguments":"$input_type"},
  "Inspect":{},"Start":{"now_us":"u64","settings":"Settings"},
  "Settings":{"source":"u64","destination":"u64","slots":"size","max_elements":"size"},
  "Stop":{"now_us":"u64"},"CancelRun":{"now_us":"u64"},"OutputFailed":{"now_us":"u64"},
  "RecordCommand":{"now_us":"u64","command":"Command"},"RecordFrame":{"now_us":"u64","frame":"Frame"},
  "Command":{"target":"Target","origin":"Origin","action":"Action","brush":"Brush","samples":"Sample[]","stroke_id":"u64"},
  "Target":{"document":"u64","revision":"u64","layer":"u64"},
  "Brush":{"radius":"i32","spacing":"i32","eraser":"bool"},
  "Sample":{"x":"i32","y":"i32","pressure":"u16","contact":"bool"},
  "Frame":{"source":"u64","width":"u32","height":"u32","pixels":"u32[]"},
  "Peek":{"offset":"size","through_us":"u64"},"Pop":{},
  "ReplayTo":{"seed":"ReplaySeed","stream":"@ostream","options":"ExportOptions"},
  "ExportTo":{"stream":"@ostream","options":"ExportOptions"},
  "ReplaySeed":{"document":"u64","revision":"u64","image":"@LayerModel","undo":"HistoryImage[]","redo":"HistoryImage[]","max_edits":"size","max_tile_bytes":"size"},
  "HistoryImage":{"stroke_id":"u64","layer":"u64","alternate":"@LayerModel"},
  "ExportOptions":{"max_frames":"size","max_bytes":"size","after_sequence":"u64","through_us":"u64","cancel":"@stop_token"},
  "Reply":{"failure":"Failure","status":"Status","order":"u64","start_order":"u64","end_order":"u64","pushed":"Push","command":"Entry<Command>?","frame":"Entry<Frame>?","output":"ExportResult?"},
  "Entry<T>":{"sequence":"u64","input_us":"u64","elapsed_us":"u64","source_order":"u64","item":"T"},
  "Status":{"state":"State","failure":"Failure","settings":"Settings","start_us":"u64","last_us":"u64","last_input_us":"u64","regressions":"u64","accepted":"u64","consumed":"u64","dropped":"u64","first_dropped":"u64","last_dropped":"u64","pending":"size","payload_bytes":"size","reserved_bytes":"size"},
  "ExportResult":{"outcome":"Outcome","failure":"Failure","frames":"size","bytes":"size","last_sequence":"u64","dropped":"u64","unavailable":"u64","required_bytes":"u64","revision":"u64","undo":"size","redo":"size"}
 },
 "enums":{
  "Track":["Commands","Screen"],"Origin":["Human","Assistant","Automation"],"Action":["Stroke","Cancel","Undo","Redo"],
  "State":["Stopped","Running","Failed","Cancelled"],"Push":["Stored","ReplacedOldest","Inactive","Failed"],
  "Outcome":["Complete","Gaps","Pending","Limit","Cancelled","Failed"],
  "Failure":["None","InvalidSettings","Allocation","WrongSource","InvalidItem","TooLarge","CommandOverflow","SequenceExhausted","Output","Incomplete","StaleRevision","WrongLayer","History","Unsupported","Conflict","Inactive"]
 },
 "required":"all_except_defaults","unknown_fields":"reject_before_dispatch",
 "defaults":{"Command.stroke_id":0,"Command.samples":[],"Command.brush":{},"Brush.radius":1,"Brush.spacing":0,"Brush.eraser":false,
  "Peek.offset":0,"Peek.through_us":18446744073709551615,"ReplayTo.options":{},"ExportTo.options":{},
  "ReplaySeed.undo":[],"ReplaySeed.redo":[],"ReplaySeed.max_edits":64,"ReplaySeed.max_tile_bytes":134217728,
  "ExportOptions.max_frames":256,"ExportOptions.max_bytes":67108976,"ExportOptions.after_sequence":0,
  "ExportOptions.through_us":18446744073709551615,"ExportOptions.cancel":null},
 "units":{"*_us":"microseconds","*_bytes":"bytes","Sample.x":"document_px_right","Sample.y":"document_px_down",
  "Sample.pressure":"calibrated_u16","Brush.radius":"px","Brush.spacing":"px","Frame.width":"px","Frame.height":"px",
  "Frame.pixels":"row_major_u32","Settings.max_elements":"samples_or_pixels_per_slot"},
 "ranges":{"Brush.radius":[1,1024],"Brush.spacing":[0,"Brush.radius"],"Sample.pressure":[0,65535],
  "ExportOptions.max_bytes":[1,67108976],"ReplaySeed.max_edits":[1,4096],"ReplaySeed.max_tile_bytes":[1,134217728]},
 "nonzero":["Settings.source","Settings.destination","Settings.slots","Settings.max_elements","Target.layer","HistoryImage.layer","Frame.width","Frame.height","ExportOptions.max_frames"],
 "constraints":{"queue_bytes":67108864,"ink_layers":256,"frame_header_bytes":112,"Stroke.samples":"1..max_elements","markers.samples":0,
  "Frame.pixels":"width*height<=max_elements","undo+redo":"<=max_edits","through_us":"inclusive_from_track_start",
  "expected_order":"last_track_change_except_Inspect","permission":"no_external_io","retry":"keep_confirmed_bytes_then_resume_after_last_sequence"},
 "preconditions":{"Start":"inactive_empty","Stop":"running","CancelRun":"running","OutputFailed":"running_or_stopped_run",
  "RecordCommand":"running","RecordFrame":"running","Pop":"pending","Peek":"any","Inspect":"any",
  "ReplayTo":"stopped_unconsumed_matching_seed","ExportTo":"running_or_stopped_run"},
 "recovery":{"InvalidSettings":"correct_parameters","Allocation":"retry_within_budget","WrongSource":"match_source",
  "InvalidItem":"correct_input","TooLarge":"reduce_or_check_required_bytes","CommandOverflow":"new_complete_run",
  "SequenceExhausted":"new_identity","Output":"discard_unconfirmed_tail","Incomplete":"require_complete_source",
  "StaleRevision":"verify_seed_and_log","WrongLayer":"verify_layer","History":"verify_both_stacks",
  "Unsupported":"inspect_supported_types","Conflict":"inspect_before_retry","Inactive":"inspect_before_retry"},
 "stream":{"format":"SLR1","byte_order":"little","progress":"output.last_sequence","cancel":"ExportOptions.cancel",
  "time_base":"track_start_us","confirmed_unit":"record","resume":"same_immutable_inputs","changes_source":false},
 "unsupported":["raw_device","missing_pressure","tilt","rotation","buttons","per_sample_time","seeded_brush","layer_edits","animation_exposures"]
})json";
}

Reply Recorder::dispatch(const Request& request) noexcept {
    const auto index = request.arguments.index();
    if (index >= operations().size() ||
        (request.track != Track::Commands && request.track != Track::Screen))
        return {Failure::Unsupported};
    const auto& op = operations()[index];
    if (op.id != request.id || op.version != request.version ||
        (op.only != Track{} && op.only != request.track)) return {Failure::Unsupported};

    const auto invoke = [&](auto& queue, Orders& orders) {
        Reply reply;
        const auto apply = [&](const auto& arg) {
            using T = std::decay_t<decltype(arg)>;
            if constexpr (std::is_same_v<T, Inspect>) return;
            if (request.expected_order != orders.last) {
                reply.failure = Failure::Conflict;
                return;
            }
            if (op.effect == Effect::Change && serial_ == std::numeric_limits<std::uint64_t>::max()) {
                reply.failure = Failure::SequenceExhausted;
                return;
            }
            bool changed = false;
            if constexpr (std::is_same_v<T, Start>) {
                const auto status = queue.status();
                if (status.state == State::Running || status.pending) {
                    reply.failure = Failure::Conflict;
                    return;
                }
                if (!queue.start(arg.now_us, arg.settings)) reply.failure = queue.status().failure;
                orders = {0, serial_ + 1, 0};
                changed = true;
            } else if constexpr (std::is_same_v<T, Stop>) {
                changed = queue.stop(arg.now_us);
            } else if constexpr (std::is_same_v<T, CancelRun>) {
                changed = queue.cancel(arg.now_us);
            } else if constexpr (std::is_same_v<T, OutputFailed>) {
                changed = queue.fail_output(arg.now_us);
            } else if constexpr (std::is_same_v<T, RecordCommand> || std::is_same_v<T, RecordFrame>) {
                if constexpr (std::is_same_v<T, RecordCommand>)
                    reply.pushed = commands_.push(arg.now_us, arg.command, serial_ + 1);
                else reply.pushed = frames_.push(arg.now_us, arg.frame, serial_ + 1);
                changed = reply.pushed != Push::Inactive;
                if (reply.pushed == Push::Failed) reply.failure = queue.status().failure;
            } else if constexpr (std::is_same_v<T, Peek>) {
                const auto* item = queue.at(arg.offset);
                if (item && item->elapsed_us <= arg.through_us) {
                    if constexpr (std::is_same_v<std::decay_t<decltype(queue)>, CommandQueue>)
                        reply.command = item;
                    else reply.frame = item;
                }
            } else if constexpr (std::is_same_v<T, Pop>) {
                changed = queue.pop();
            } else if constexpr (std::is_same_v<T, ReplayTo> || std::is_same_v<T, ExportTo>) {
                if (!arg.stream) {
                    reply.failure = Failure::InvalidSettings;
                    return;
                }
                if constexpr (std::is_same_v<T, ReplayTo>)
                    reply.output = replay(commands_, arg.seed, *arg.stream, arg.options);
                else reply.output = export_frames(frames_, *arg.stream, arg.options);
                reply.failure = reply.output->failure;
            }
            if (changed) {
                orders.last = ++serial_;
                if (!orders.end && queue.status().state != State::Running) orders.end = serial_;
            } else if (op.effect == Effect::Change) reply.failure = Failure::Inactive;
        };
        std::visit(apply, request.arguments);
        reply.status = queue.status();
        reply.order = orders.last;
        reply.start_order = orders.start;
        reply.end_order = orders.end;
        return reply;
    };
    return request.track == Track::Commands ? invoke(commands_, command_orders_)
                                            : invoke(frames_, frame_orders_);
}

} // namespace slopigment::studio::recording
