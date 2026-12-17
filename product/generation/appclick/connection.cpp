// SPDX-License-Identifier: Apache-2.0
#include "product/generation/appclick/connection.hpp"
#include "product/generation/appclick/protocol.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::appclick {
using namespace std::chrono_literals;
using codex::Error;
using codex::native::Clock;
namespace rpc = codex::rpc;
namespace {
std::uint64_t next_identity() {
    static std::atomic<std::uint64_t> last{};
    auto prior=last.load();
    while (prior!=UINT64_MAX) if (last.compare_exchange_weak(prior,prior+1)) return prior+1;
    throw std::overflow_error("connection limit");
}
}

Connection::Connection(std::string session,Target bound,bool allow)
    : identity(next_identity()), proposals(allow), target_(bound),
      worker_([this,id=std::move(session)](std::stop_token stop) mutable {
          run(std::move(id),stop);
          state_ = State::Closed;
      }) {}

bool Connection::adopted(Target prior, Target next) {
    // Only the single, explicitly accepted creation can advance this binding.
    // No live tool access is enabled by moving to the next revision.
    if (!proposals || state()!=State::Ready || prior!=target_ || next.document!=prior.document ||
        prior.revision==UINT64_MAX || next.revision!=prior.revision+1 || next.layer!=prior.layer) return false;
    target_=next;
    return true;
}

bool Connection::refresh(std::uint64_t revision) {
    auto ready = State::Ready;
    if (!revision || state()!=ready) return false;
    revision_ = revision;
    return state_.compare_exchange_strong(ready,State::List);
}

bool Connection::submit(aiworkspace::Submission job) {
    auto ready = State::Ready;
    if (state()!=ready || !job.mcp() || job.mcp()->proposals!=proposals ||
        job.request().scope.target!=target_) return false;
    approved_ = job.mcp()->visible;
    job_.emplace(std::move(job));
    return state_.compare_exchange_strong(ready,State::Send);
}

aiprompt::Catalog Connection::take_catalog() {
    auto waiting = State::Catalog;
    if (state()!=waiting) return {};
    auto offers = std::move(offers_);
    if (!state_.compare_exchange_strong(waiting,State::Ready)) return {};
    return offers;
}

aiworkspace::Reply Connection::take_answer() {
    auto waiting = State::Answer;
    if (state()!=waiting) return {};
    auto answer = std::move(answer_);
    if (!state_.compare_exchange_strong(waiting,State::Ready)) return {};
    return answer;
}

Bounds Connection::allowed(Bounds visible) const {
    if (state()!=State::Send || !serving_) return {};
    return {std::max(visible.left,approved_.left),std::max(visible.top,approved_.top),
            std::min(visible.right,approved_.right),std::min(visible.bottom,approved_.bottom)};
}

std::u8string Connection::failure() const {
    if (state()!=State::Closing && state()!=State::Closed) return {};
    if (assistant_missing_) return u8"Studio と同じ場所に正規の slopigment_assistant が必要です。";
    switch (error_) {
    case Error::Missing: return u8"Codex CLI が見つかりません。導入と PATH を確認してください。";
    case Error::Login: return u8"Codex CLI のログイン状態を確認してください。";
    case Error::Timeout: return u8"Codex MCP が時間切れです。自動再送はしません。";
    case Error::Disallowed: return u8"MCP の接続先・ツール・権限が想定と異なります。";
    case Error::Handshake: return u8"App Server を初期化できません。CLI の版を確認してください。";
    case Error::NoModels: case Error::Catalog: return u8"画像に対応するモデルを取得できません。";
    case Error::Local: return u8"同梱助手・CLI・作業用フォルダーを確認してください。";
    default: return u8"Codex MCP の応答を確認できず切断しました。自動再送はしません。";
    }
}

void Connection::run(std::string session, std::stop_token stop) {
    std::unique_ptr<rpc::Server> server;
    try {
        const codex::native::Budget opening{Clock::now()+30s,stop};
        opening.check();
        {
            assistant_missing_ = true;
            const rpc::StudioMcp config(session);
            assistant_missing_ = false;
            session.clear();
            const auto exe = codex::native::executable();
            if (!exe.is_absolute() || !std::filesystem::is_regular_file(exe)) throw Error::Missing;
            server = std::make_unique<rpc::Server>(exe,opening,rpc::Purpose::StudioMcp,&config);
        }
        if (!server->initialize()) throw Error::Handshake;
        verify_inventory(*server);
        opening.check();
        aiprompt::Catalog catalog;
        state_ = State::Ready;
        while (!stop.stop_requested()) {
            switch (state()) {
            case State::List: {
                server->begin({Clock::now()+30s,stop});
                unsigned pages{};
                catalog = rpc::discover(*server,revision_,pages);
                std::erase_if(catalog.models,[](const auto& offer){ return !offer.accepts_images; });
                if (catalog.models.empty()) throw Error::NoModels;
                offers_ = catalog;
                state_ = State::Catalog;
                break;
            }
            case State::Send:
                server->begin({Clock::now()+150s,stop});
                answer_ = consult(*server,catalog,*job_,serving_);
                job_.reset();
                state_ = State::Answer;
                break;
            default:
                // Detect an idle EOF, approval request or failed MCP startup
                // without starting a turn or polling a provider.
                server->stage = Error::Protocol;
                server->begin({Clock::now()+100ms,stop});
                try {
                    const auto frame = server->notification();
                    const auto method = frame.get_str("method");
                    if (method == "error" || method.starts_with("item/") ||
                        method.starts_with("turn/") || method.starts_with("hook/"))
                        throw Error::Disallowed;
                } catch (Error e) { if (e!=Error::Timeout) throw; }
            }
        }
    } catch (Error e) { error_ = e; }
      catch (...) { error_ = server ? server->stage : Error::Local; }
    state_ = State::Closing; // revoke access before waiting for the child
    if (server) server->close();
}
} // namespace slopigment::studio::appclick
