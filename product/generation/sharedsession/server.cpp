// SPDX-License-Identifier: Apache-2.0
#include "product/generation/sharedsession/request.hpp"
#include "product/generation/sharedsession/transport.hpp"
#include "product/generation/livepaint/ink.hpp"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace slopigment::studio::sharedsession {
namespace {
using namespace std::chrono_literals;
using assistant::fail;

Json bounds(Bounds b) {
    return Object{{"left",b.left},{"top",b.top},{"right",b.right},{"bottom",b.bottom}};
}
Json error(const assistant::Failure& e) {
    return Object{{"ok",false},{"error",assistant::failure_json(e)}};
}

struct Work {
    Request input;
    Proposal preview;
    gui::RgbaImage rendered;
    std::size_t offset{};
    Clock::time_point expires;
    Json reply;
    bool done{};
};

// Each event turn checks the same target and visibility again. Never take a
// document lock, lend out a tile or spend a complete large render in poll().
bool capture(Work& job, const core::Document& doc) {
    const auto area = job.input.area;
    const int w = area.right-area.left, h = area.bottom-area.top;
    const auto size = std::size_t(w)*h;
    const bool render = job.input.kind == Kind::Render;
    if (doc.layers().layer_count() > max_layer_samples/size)
        fail("work_limit","合成の処理上限です。","args.region","範囲を小さくしてください。");
    if (!job.offset) {
        if (render) job.rendered = {w,h,std::vector<std::uint8_t>(size*4)};
        else {
            job.preview.before.resize(size);
            job.preview.after.resize(size);
        }
    }
    const auto until = Clock::now()+1ms;
    const auto limit = std::min(size,job.offset+8192);
    const bool gray = !generation::has_color(doc);
    while (job.offset < limit) {
        const auto i = job.offset++;
        const int x = area.left+int(i%w), y = area.top+int(i/w);
        const auto old = generation::composite(doc,x,y);
        const auto original = livepaint::display_rgb(old,gray);
        if (render) {
            auto* p = job.rendered.rgba.data()+4*i;
            p[0]=std::uint8_t(original>>16);
            p[1]=std::uint8_t(original>>8);
            p[2]=std::uint8_t(original);
            p[3]=255;
        } else {
            const auto* p = job.input.image.rgba.data()+4*i;
            const auto add = color::from_srgb8({p[0],p[1],p[2],p[3]});
            const auto combined = color::source_over(add,old);
            job.preview.before[i] = original;
            // Acceptance adds an RGBA layer. As in Workbench, the entire
            // resulting document uses the linear-to-sRGB display curve.
            job.preview.after[i] = livepaint::display_rgb(combined,false);
        }
        if (!(job.offset%64) && Clock::now() >= until) break;
    }
    return job.offset == size;
}

[[noreturn]] void busy() {
    fail("busy","Studio が別の入力または処理を受け付けています。",{},
         "離筆してメニューや確認画面を閉じ、処理の完了後に状態を確認してください。");
}
} // namespace

struct Server::Bridge {
    const string session{random_id()}, scope{random_id()};
    std::unique_ptr<Listener> port{listen_local(session)};
    std::mutex mutex;
    std::condition_variable changed;
    Work* waiting{}; // borrowed under mutex until the worker collects its result
    std::optional<Proposal> delivered;
    std::atomic<bool> online{true};
    std::jthread worker; // joined before the listener and rendezvous are destroyed

    Bridge() {
        if (!port) throw std::runtime_error("private IPC unavailable");
        worker = std::jthread([this](std::stop_token stop) {
            try {
                while (!stop.stop_requested()) {
                    auto peer = port->next(stop);
                    if (!peer) break;
                    exchange(*peer,stop);
                }
            } catch (...) { /* close this consent interval on a transport failure */ }
            online = false;
        });
    }
    ~Bridge() {
        worker.request_stop();
        changed.notify_all();
    }

    bool present(Work& job, Stream& peer, Budget budget) {
        std::unique_lock lock(mutex);
        // End the borrow before unlocking, including on a failed wait.
        struct Reset {
            Work*& slot;
            ~Reset() { slot = nullptr; }
        } reset{waiting};
        waiting = &job;
        while (!job.done && !budget.expired() && peer.alive())
            changed.wait_for(lock,10ms);
        return job.done && !budget.expired();
    }

    void exchange(Stream& peer, std::stop_token stop) {
        const Budget budget{stop,Clock::now()+4s};
        const auto frame = read_frame(peer,budget);
        if (frame.empty()) return;
        Work job;
        job.expires = budget.end;
        try {
            job.input = decode(frame,session);
            if (budget.expired() || !peer.alive() || !present(job,peer,budget)) return;
            if (job.reply.at("ok").flag() && job.input.kind == Kind::Render)
                job.reply["result"]["png"] = base64(gui::encode_rgba_png(job.rendered));
        } catch (const assistant::Failure& e) {
            job.reply = error(e);
        } catch (const std::exception&) {
            job.reply = error({"internal_error","要求を処理できません。",{},"状態を確認してください。"});
        }
        if (budget.expired() || !send_frame(peer,assistant::dump(job.reply),budget)) return;
        char receipt{};
        if (!peer.read({&receipt,1},budget) || receipt!='.' || budget.expired()) return;
        // No candidate from an interrupted transfer becomes reviewable.
        if (job.preview.id && job.reply.at("ok").flag()) {
            std::lock_guard lock(mutex);
            delivered.emplace(std::move(job.preview));
        }
    }
};

Server::Server(bool proposals) : bridge_(std::make_unique<Bridge>()), proposals_(proposals) {}
Server::~Server() = default;
const std::string& Server::id() const { return bridge_->session; }

Update Server::poll(const core::Document& doc, Bounds visible, bool defer_delivery) {
    auto& bridge = *bridge_;
    if (!bridge.online) return Update::Offline;
    auto update = Update::None;
    const auto t = doc.target();
    if (pending_ && t != pending_->placement.target) {
        discard();
        update = Update::Stale;
    }
    std::unique_lock lock(bridge.mutex,std::try_to_lock);
    if (!lock) return update;
    if (bridge.delivered && !defer_delivery && !doc.drawing()) {
        if (bridge.delivered->placement.target == t) {
            pending_ = std::move(bridge.delivered);
            update = Update::Arrived;
        } else update = Update::Stale;
        bridge.delivered.reset();
    }
    if (!bridge.waiting || bridge.waiting->done) return update;
    Work& job = *bridge.waiting;
    auto& req = job.input;
    try {
        if (defer_delivery || doc.drawing() || visible.empty() || Clock::now() >= job.expires) busy();
        if (!proposals_ && (req.kind == Kind::Propose || req.kind == Kind::Cancel))
            fail("view_only","閲覧のみ許可されています。",{},"提案には Studio での再接続と本人の許可が必要です。");
        if (req.kind != Kind::State && (req.expected != t || req.scope != bridge.scope))
            fail("stale_target","共有、文書、版または選択層が変わりました。","args.ifTarget",
                 "live.state で対象を再確認し、提案を作り直してください。");
        Json result = Object{{"target",Object{{"document",t.document},{"revision",t.revision},
                              {"layer",t.layer},{"scope",bridge.scope}}}};
        const auto& layers = doc.layers();
        if (req.kind == Kind::State) {
            result["width"] = layers.width();
            result["height"] = layers.height();
            result["layerCount"] = layers.layer_count()-1;
            result["visible"] = bounds(visible);
            result["editable"] = doc.check(t) == Verdict::Ready;
            result["undoDepth"] = doc.undo_depth();
            result["redoDepth"] = doc.redo_depth();
            result["pending"] = pending_ ? Json(pending_->id) : Json{};
        } else if (req.kind == Kind::Cancel) {
            if (!pending_ || pending_->id != req.number)
                fail("stale_proposal","未採用の提案番号が一致しません。","args.proposal",
                     "live.state で未採用の番号を確認してください。");
            result["proposal"] = req.number;
            result["status"] = "cancelled";
            discard();
            update = Update::Cancelled;
        } else {
            const auto b = req.area;
            if (b.left < visible.left || b.top < visible.top || b.right > visible.right ||
                b.bottom > visible.bottom || b.right > layers.width() || b.bottom > layers.height())
                fail("outside_view","表示中の原稿範囲を超えています。","args.region",
                     "live.state の visible に収まる矩形を指定してください。");
            if (req.kind == Kind::Propose) {
                if (pending_ || bridge.delivered) fail("pending_proposal","確認待ちの提案があります。",{},
                    "Studio で確認するか、番号を指定して取り下げてください。");
                if (doc.check(t) != Verdict::Ready || last_ == UINT64_MAX)
                    fail("invalid_state","この選択層に対する提案を受け取れません。",{},
                         "表示、ロック、不透明度を Studio で確認してください。");
            }
            if (!capture(job,doc)) return update;
            result["region"] = bounds(b);
            if (req.kind == Kind::Render) {
                result["width"] = job.rendered.width;
                result["height"] = job.rendered.height;
                result["mimeType"] = "image/png";
                result["encoding"] = "base64";
            } else {
                job.preview.placement = {t,b.left,b.top,std::move(req.image)};
                result["proposal"] = job.preview.id = ++last_;
                result["status"] = "pending";
            }
        }
        job.reply = Object{{"ok",true},{"result",std::move(result)}};
    } catch (const assistant::Failure& e) {
        job.reply = error(e);
    } catch (const std::exception&) {
        job.reply = error({"internal_error","原稿を参照できません。",{},"状態を確認してください。"});
    }
    job.done = true;
    bridge.changed.notify_one();
    return update;
}
} // namespace slopigment::studio::sharedsession
