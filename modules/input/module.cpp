// SPDX-License-Identifier: Apache-2.0
#include "modules/input/module.hpp"
#include <algorithm>
#include <cstdlib>

namespace slopigment::studio::input {
bool detail::Capture::Stream::new_contact(PacketStamp id) noexcept {
    if (!id.connection) return !connection && !contact && !retired;
    if (id.connection == connection) {
        if (id.contact <= contact) return false;
    } else {
        if (id.connection <= std::max(connection, retired)) return false;
        connection = id.connection;
    }
    contact = id.contact;
    return true;
}

void detail::Capture::Stream::disconnect(std::uint64_t removed) noexcept {
    // Removal may precede the first Down on a new connection. Keep it
    // separate so another device can still use the current connection.
    retired = std::max(retired, removed);
    if (removed == connection) contact = UINT64_MAX;
}

std::optional<Action> detail::Capture::accept(const PointerInput& input, bool allow_start) noexcept {
    if (input.source != Source::Pen && input.source != Source::Mouse) return {};
    auto& stream = input.source == Source::Pen ? pen_ : mouse_;
    const auto id = input.stamp;
    if (!id.connection && (id.contact || id.sequence)) return {};
    if (input.action == Action::Disconnect) {
        stream.disconnect(id.connection);
        if (!owner_ || owner_->source != input.source ||
            owner_->stamp.connection != id.connection) return {};
        return Action::Cancel;
    }
    if (id.connection && (!id.contact || !id.sequence)) return {};

    const bool in_range = input.source == Source::Mouse || input.in_range;
    if (input.action == Action::Down) {
        if (!in_range || !input.contact) return {};
        // Consume the number even when busy. Its replay after release must
        // not start a stroke. The active owner's stamp stays independent.
        if (!stream.new_contact(id) || owner_ || !allow_start) return {};
        owner_ = Owner{input.source, input.pointer, id};
        return Action::Down;
    }

    if (input.action != Action::Update && input.action != Action::Up &&
        input.action != Action::Cancel) return {};
    if (!owner_ || owner_->source != input.source || owner_->pointer != input.pointer) return {};
    auto& active = owner_->stamp;
    if (id.connection != active.connection || id.contact != active.contact ||
        (id.connection && id.sequence <= active.sequence)) return {};
    active.sequence = id.sequence;
    if (input.action != Action::Update) return input.action;
    if (!in_range) return Action::Cancel;
    return input.contact ? Action::Update : Action::Up;
}

FilterResult InputFilter::process_detailed(const PointerInput& input) noexcept {
    if (finishing_) return {InputStatus::Busy};
    const auto action = capture_.accept(input, completion_ != UINT64_MAX);
    if (!action) return {};
    if (*action == Action::Cancel) return finish(Event::Cancel);
    if (*action == Action::Up) return finish(Event::End);
    if (*action == Action::Down) {
        expects_pressure_ = false;
        last_ = {};
    }

    std::uint32_t pressure = 1024;
    if (input.source == Source::Pen) {
        if (input.pressure_expected || input.pressure) expects_pressure_ = true;
        if (expects_pressure_) pressure = curve_.apply(input.pressure.value_or(0));
    }
    if (!pressure) {
        FilterResult result{input.pressure ? InputStatus::ZeroPressure : InputStatus::MissingPressure};
        // A break is not a new tip position for End or Cancel.
        if (last_.contact)
            result.ink = InkEvent{Event::Move, capture_.pointer(), {input.x, input.y, 0, true}};
        return result;
    }

    const auto event = last_.contact ? Event::Move : Event::Begin;
    const auto scaled = static_cast<std::uint16_t>((pressure * 65535u + 512u) / 1024u);
    last_ = {input.x, input.y, scaled, true};
    return {InputStatus::Accepted, InkEvent{event, capture_.pointer(), last_}};
}

FilterResult InputFilter::finish(Event event) noexcept {
    if (!busy() || finishing_) return {};
    finishing_ = true;
    FilterResult result{InputStatus::Accepted, {}, ++completion_};
    if (last_.contact)
        result.ink = InkEvent{event, capture_.pointer(), {last_.x, last_.y, 0, false}};
    return result;
}

bool InputFilter::complete(std::uint64_t completion) noexcept {
    if (!finishing_ || completion != completion_) return false;
    capture_.release();
    finishing_ = false;
    return true;
}

std::optional<InkEvent> InputFilter::immediate(FilterResult result) noexcept {
    if (result.completion) (void)complete(result.completion);
    return result.ink;
}

std::optional<InkEvent> InputFilter::cancel() noexcept {
    return immediate(finish(Event::Cancel));
}

TrialSession::TrialSession(TrialDevice device) : device_(device) {
    for (auto& line : marks_) line.reserve(max_points_per_line);
    diagnostics_.method = device.method;
}

void TrialSession::reset() {
    capture_.release();
    trial_ = {};
    for (auto& line : marks_) line.clear();
    diagnostics_ = {Source::Pen, device_.method};
    has_axis_ = false;
    status_ = TrialStatus::Measuring;
}

void TrialSession::cancel() {
    reset();
    status_ = TrialStatus::Closed;
}

void TrialSession::change_device(TrialDevice device) {
    if (device == device_) return;
    device_ = device;
    reset();
}

void TrialSession::process(TrialDevice from, const PointerInput& input) {
    if (from != device_ || input.source != Source::Pen) return;

    const bool inside = input.x >= 0 && input.x < TrialPreview::width &&
                        input.y >= 0 && input.y < TrialPreview::height;
    // A disabled sheet still needs to observe removals and repeated Downs.
    const bool allow_start = inside && status_ != TrialStatus::Closed && !candidate();
    const auto action = capture_.accept(input, allow_start);
    if (!action) return;
    if (*action == Action::Cancel) return discard_line();
    if (*action == Action::Up) return end_line();
    if (!inside) return discard_line();
    if (*action == Action::Down) {
        contact_ = {};
        ++diagnostics_.contacts;
        marks_[lines()].clear(); // replace a rejected attempt, never a good line
        status_ = TrialStatus::Measuring;
    }

    auto& line = marks_[lines()];
    const auto raw = std::min(input.pressure.value_or(0), 1024u);
    has_axis_ |= input.pressure_expected || input.pressure.has_value();
    // Limit interpolation work as well as storage. With no axis, a fixed
    // preview could draw the whole path. Reported zero and gaps break it.
    if (!line.empty() && (!has_axis_ || (raw && line.back().raw))) {
        contact_.travel += std::abs(input.x - line.back().x) + std::abs(input.y - line.back().y);
    }
    if (line.size() == max_points_per_line || contact_.travel > max_travel_per_line) {
        discard_line();
        status_ = TrialStatus::TooLong;
        return;
    }
    line.push_back({input.x, input.y, raw});
    trial_.add(raw, input.pressure.has_value());
    contact_.missing |= !input.pressure.has_value();
    contact_.intermediate |= raw > 0 && raw < 1024;
    contact_.maximum |= raw == 1024;
    ++diagnostics_.samples;
    diagnostics_.intermediate |= contact_.intermediate;
}

void TrialSession::discard_line() {
    capture_.release();
    trial_.clearLine();
    marks_[lines()].clear();
}

void TrialSession::end_line() {
    capture_.release();
    // Even a third line consisting entirely of endpoints can pass the
    // median test. Require evidence of an intermediate value on each line.
    if (!contact_.missing && !contact_.intermediate) {
        trial_.clearLine();
        status_ = contact_.maximum ? TrialStatus::EndpointsOnly : TrialStatus::ZeroOnly;
        return;
    }
    using Result = PressureTrial::Result;
    switch (trial_.endLine()) {
    case Result::next:  status_ = TrialStatus::Measuring; break;
    case Result::ready: status_ = TrialStatus::Ready; break;
    case Result::shortLine: status_ = TrialStatus::ShortLine; break;
    case Result::lowRange: status_ = TrialStatus::LowRange; break;
    case Result::unavailable:
        status_ = has_axis_ ? TrialStatus::Missing : TrialStatus::Unreported;
        break;
    }
}

PressureCurve TrialSession::current() const {
    const auto it = settings_.find(device_);
    return it == settings_.end() ? PressureCurve{} : it->second;
}

std::optional<PressureCurve> TrialSession::candidate() const {
    switch (status_) {
    case TrialStatus::Ready: return trial_.candidate;
    case TrialStatus::Fixed: return PressureCurve{.fixed = true};
    case TrialStatus::Default: return PressureCurve{};
    default: return {};
    }
}

bool TrialSession::choose_fixed() {
    if (busy() || status_ == TrialStatus::Closed) return false;
    status_ = TrialStatus::Fixed;
    return true;
}

bool TrialSession::choose_default() {
    if (busy() || status_ == TrialStatus::Closed) return false;
    status_ = TrialStatus::Default;
    return true;
}

bool TrialSession::accept() {
    const auto curve = candidate();
    if (!curve) return false;
    if (status_ == TrialStatus::Default) settings_.erase(device_);
    else settings_.insert_or_assign(device_, *curve);
    cancel();
    return true;
}

TrialPreview TrialSession::preview() const {
    TrialPreview view{candidate().value_or(current())};
    // Replaying the retained lines keeps gaps separate without committing
    // earlier segments of a cancelled line to either sheet.
    for (const auto& line : marks_) {
        Stroke raw(view.raw, {2}), adjusted(view.adjusted, {2});
        for (const auto& p : line) {
            const auto mapped = view.curve.fixed && !has_axis_ ? 1024u : view.curve.apply(p.raw);
            auto sample = [&](unsigned pressure) {
                const auto alpha = static_cast<std::uint16_t>((pressure * 65535u + 512u) / 1024u);
                return Sample{p.x, p.y, alpha, true};
            };
            raw.append(sample(p.raw));
            adjusted.append(sample(mapped));
        }
    }
    return view;
}
} // namespace slopigment::studio::input
