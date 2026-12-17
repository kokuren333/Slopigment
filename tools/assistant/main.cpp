// SPDX-License-Identifier: Apache-2.0
#include "assistant.hpp"
#ifdef SLOPIGMENT_SHAREDSESSION
#include "product/generation/sharedsession/tools.hpp"
#include "product/generation/sharedsession/transport.hpp"
namespace live = slopigment::studio::sharedsession;
#endif
#include <iostream>

namespace assistant {
namespace {
void emit(const Json& value) {
    // Serialize fully before the first byte to keep the next frame synchronized.
    const auto line = dump(value);
    std::cout << line << '\n' << std::flush;
}

// Keep at most one bounded line, including on a stream without a terminating
// newline. After a long line, drain through LF before processing another frame.
int serve(bool rpc, string_view session = {}) {
    Protocol server(session);
    auto limit = max_line;
#ifdef SLOPIGMENT_SHAREDSESSION
    if (!session.empty()) limit = live::max_frame;
#endif
    bool failed = false;
    string line;
    for (;;) {
        line.clear();
        bool too_long = false;
        int c;
        while ((c = std::cin.get()) != std::char_traits<char>::eof() && c != '\n') {
            if (line.size() < limit) line += static_cast<char>(c);
            else too_long = true;
        }
        if (line.empty() && c == std::char_traits<char>::eof()) break;
        try {
            if (too_long) fail("input_limit","一行のバイト数が上限を超えました。",{},
                               std::to_string(limit)+" バイト以下に分割して送ってください。");
#ifdef SLOPIGMENT_SHAREDSESSION
            auto request = session.empty() ? parse(line) : live::parse_frame(line);
#else
            auto request = parse(line);
#endif
            if (rpc) {
                auto response = server.rpc(request);
                if (response) emit(*response);
            } else {
                auto response = server.cli(request);
                if (!response.at("ok").flag()) failed = true;
                emit(response);
            }
        } catch (const Failure& e) {
            if (rpc) emit(rpc_error(nullptr,-32700,"JSON の解析に失敗しました。",failure_json(e)));
            else {
                failed = true;
                emit(cli_error(e));
            }
        }
        if (!std::cout) return 3;
    }
    return std::cin.bad() ? 3 : failed ? 1 : 0;
}
[[noreturn]] void usage() {
    fail("usage","引数を確認してください。",{},"--help で利用方法を確認してください。");
}
#ifdef SLOPIGMENT_SHAREDSESSION
int selected(int argc, char** argv) {
    if (argc < 4 || !live::valid_id(argv[2]))
        fail("invalid_session","Studio の共有 ID が必要です。",{},"--session に画面の 32 桁の ID を指定してください。");
    const string_view session = argv[2], mode = argv[3];
    if (mode=="--mcp" || mode=="--stdio" || mode=="--jsonl") {
        if (argc!=4) usage();
        return serve(mode!="--jsonl",session);
    }
    if (mode=="capabilities" || mode=="--help" || mode=="guide") {
        if (argc!=4) usage();
        if (mode=="capabilities") emit(live::capabilities());
        else std::cout << live::guide() << '\n';
        return 0;
    }
    if (mode=="describe" || mode=="example") {
        if (argc!=5) usage();
        const auto* tool = live::lookup(argv[4]);
        if (!tool) fail("unknown_operation","ローカル共有の操作ではありません。");
        const auto spec = tool->describe();
        emit(mode=="example" ? spec.at("_meta").at("example") : spec);
        return 0;
    }
    const int name = mode=="call" ? 4 : 3;
    if (argc<=name || argc>name+2) usage();
    const Json args = argc==name+2 ? live::parse_frame(argv[name+1]) : Json(Object{});
    const auto response = Protocol(session).cli(Object{{"op",argv[name]},{"args",args}});
    emit(response);
    return response.at("ok").flag() ? 0 : 1;
}
#endif
int execute(int argc, char** argv) {
    std::size_t bytes = 0;
    for (int i = 1; i < argc; ++i) {
        const string_view arg = argv[i];
        if (arg.size() > max_line - bytes) fail("input_limit","引数の合計が上限を超えました。");
        if (!valid_utf8(arg)) fail("invalid_json","UTF-8 の引数が必要です。");
        bytes += arg.size();
    }
    const string_view mode = argc > 1 ? argv[1] : "--help";
#ifdef SLOPIGMENT_SHAREDSESSION
    if (mode == "--session") return selected(argc,argv);
    if (mode == "--live-tools") {
        if (argc!=2) usage();
        emit(live::capabilities());
        return 0;
    }
#endif
    if (mode == "--help" || mode == "-h" || mode == "help") {
        if (argc > 3) usage();
        auto op = argc == 3 ? lookup(argv[2]) : nullptr;
        if (argc == 3 && !op) fail("unknown_operation","説明の対象がありません。");
        std::cout << help(op);
#ifdef SLOPIGMENT_SHAREDSESSION
        if (!op) std::cout << "\nStudio の「ファイル」→「ローカル共有」で許可した原稿のみ\n"
            "  --live-tools   操作定義・合成例（接続不要）\n"
            "  --session ID   --mcp | --jsonl | call 操作名 [JSON] | guide | describe 操作名 | example 操作名\n";
#endif
        return 0;
    }
    if (mode == "--mcp" || mode == "mcp" || mode == "--stdio" || mode == "--jsonl" || mode == "run") {
        if (argc != 2) usage();
        return serve(mode != "--jsonl" && mode != "run");
    }

    Protocol cli;
    if (mode == "example" || mode == "--example" || mode == "run-example") {
        if (argc != 3) usage();
        const auto* op = lookup(argv[2]);
        if (!op) fail("unknown_operation","実行例がありません。");
        for (const auto& line : op->example) {
            if (mode == "run-example") {
                auto response = cli.cli(line);
                emit(response);
                if (!response.at("ok").flag()) return 1;
            } else emit(line);
        }
        return 0;
    }

    string_view id;
    Json args = Object{};
    if (mode == "search" || mode == "--search") {
        if (argc > 3) usage();
        id = "catalog.search";
        if (argc == 3) args["query"] = argv[2];
    } else if (mode == "describe" || mode == "--describe" || mode == "examples") {
        if (argc != 3) usage();
        id = mode == "examples" ? "catalog.example" : "catalog.describe";
        args["id"] = argv[2];
    } else if (mode == "capabilities" || mode == "--capabilities" || mode == "coverage" || mode == "guide") {
        if (argc != 2 && !(argc == 3 && string_view(argv[2]) == "--json")) usage();
        id = mode == "coverage" ? "catalog.coverage" : mode == "guide" ? "catalog.guide" : "catalog.capabilities";
    } else {
        const int name = mode == "call" ? 2 : 1;
        if (argc <= name || argc > name + 2) usage();
        id = argv[name];
        if (argc == name+2) args = parse(argv[name+1]);
    }
    auto response = cli.cli(Object{{"op",id},{"args",std::move(args)}});
    emit(response);
    return response.at("ok").flag() ? 0 : 1;
}
} // namespace
} // namespace assistant

int slopigment_cli(int argc, char** argv) {
    using namespace assistant;
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    try {
        return execute(argc,argv);
    } catch (const Failure& e) {
        emit(cli_error(e));
    } catch (const std::exception&) {
        emit(cli_error({"internal_error","内部処理が失敗しました。",{},"プロセスを再起動してください。"}));
    }
    return 2;
}

#ifndef SLOPIGMENT_WIDE_ENTRY
int main(int argc, char** argv) { return slopigment_cli(argc, argv); }
#endif
