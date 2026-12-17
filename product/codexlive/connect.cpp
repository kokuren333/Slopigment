// SPDX-License-Identifier: Apache-2.0
#include "product/codexlive/service.hpp"
#include "codex_preview.hpp"
#include "product/gui/gui.hpp"

namespace slopigment::studio::codex {
namespace {
gui::Text describe(Error error) {
    switch (error) {
    case Error::Missing: return u8"Codex CLI が見つかりません。インストールと PATH を確認";
    case Error::Login: return u8"端末で codex login 後、モデルを再読込してください";
    case Error::NoModels: return u8"対応モデルなし。ログインと利用権を確認して再読込";
    case Error::Catalog: return u8"一覧を取得できません。CLI の版と接続を確認して再読込";
    case Error::Local: return u8"CLI の起動と一時フォルダーの権限を確認してください";
    case Error::Timeout: return u8"時間切れ。接続と利用枠を確認してください。自動再送なし";
    case Error::Cancelled: return u8"依頼を中止しました。自動再送はしません";
    case Error::Interrupt: return u8"接続を終了しました。送信先の中止は未確認です";
    case Error::Unavailable: return u8"App Server との接続が切れました。自動再送はしません";
    case Error::Handshake: return u8"App Server を初期化できません。CLI の版を確認してください";
    case Error::ThreadStart: return u8"一時スレッドを開始できません。モデルと設定を確認してください";
    case Error::TurnStart: return u8"依頼を開始できません。モデルと推論強度を確認してください";
    case Error::Protocol: return u8"依頼の応答形式または識別子が不正です。結果を破棄しました";
    case Error::TurnFailed: return u8"依頼の処理に失敗しました。接続と利用枠を確認してください";
    case Error::NoAnswer: return u8"最終回答が届きませんでした。途中の文章は使用しません";
    case Error::Ambiguous: return u8"最終回答を一つに特定できないため破棄しました";
    case Error::Schema: return u8"最終回答が指定の JSON 形式に合いません。結果を破棄しました";
    case Error::Invalid: return u8"回答文または提案の座標が無効です。結果を破棄しました";
    case Error::Disallowed: return u8"許可外の操作を検出。結果を破棄しました";
    case Error::Changed: return u8"対象・候補が変わりました。再読込して選び直してください";
    case Error::None: return {};
    }
    return {};
}
} // namespace

std::string_view error_name(Error e) {
    switch (e) {
    case Error::None: return "ok";
    case Error::Missing: return "cli";
    case Error::Login: return "login";
    case Error::NoModels: return "model/list-empty";
    case Error::Catalog: return "model/list";
    case Error::Local: return "local-io";
    case Error::Timeout: return "timeout";
    case Error::Cancelled: return "cancelled";
    case Error::Unavailable: return "stdio";
    case Error::Invalid: return "answer/content";
    case Error::Disallowed: return "policy";
    case Error::Changed: return "stale";
    case Error::Handshake: return "initialize";
    case Error::ThreadStart: return "thread/start";
    case Error::TurnStart: return "turn/start";
    case Error::Protocol: return "turn/protocol";
    case Error::TurnFailed: return "turn/failed";
    case Error::NoAnswer: return "answer/missing";
    case Error::Ambiguous: return "answer/ambiguous";
    case Error::Schema: return "answer/schema";
    case Error::Interrupt: return "turn/interrupt-unconfirmed";
    }
    return "unknown";
}

void connect(gui::Services& services, std::shared_ptr<Service> service) {
    if (!service) return;
    services.discover = [service](std::uint64_t revision,std::stop_token stop) {
        return service->models(revision,stop);
    };
    services.assistant_error = [service] { return describe(service->error()); };
    auto worker = std::make_shared<assistant_cli::Worker>(
        [service](aiworkspace::Submission data,std::stop_token stop) {
            return service->submit(std::move(data),stop);
        });
    services.launch = [worker](aiworkspace::Submission data) { return worker->launch(std::move(data)); };
    services.poll = [worker](aiworkspace::Reply& out) { return worker->poll(out); };
    services.cancel = [worker](integration::RequestId id) { return worker->cancel(id); };
}
} // namespace slopigment::studio::codex
