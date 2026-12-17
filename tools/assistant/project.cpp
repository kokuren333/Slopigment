// SPDX-License-Identifier: Apache-2.0
#include "assistant.hpp"
#include "product/generation/colorproject/commands.hpp"
#include <algorithm>
#include <array>

namespace assistant {
namespace slpj = slopigment::studio::slpj;
namespace project = slopigment::studio::colorproject;
namespace {
constexpr slpj::Limits budget{project_bytes,8*padded_pixels,max_side,max_pixels,max_layers,padded_pixels};

void check_codec(slpj::Error result) {
    switch (result) {
    case slpj::Error::None: return;
    case slpj::Error::Stale: require_ready(Verdict::Stale); break;
    case slpj::Error::Denied: fail("replace_required","現在の原稿を置換する許可が必要です。","args.replace");
    case slpj::Error::Busy: require_ready(Verdict::Busy); break;
    case slpj::Error::LimitExceeded: case slpj::Error::OutOfMemory:
        fail("work_limit","SLPJ の容量またはタイル数が上限を超えました。");
    case slpj::Error::UnsupportedVersion: case slpj::Error::Unsupported:
        fail("unsupported_project","対応する SLPJ v1、v2、v3 が必要です。");
    default: fail("invalid_project","SLPJ の形式、長さ、検査値または ID が不正です。");
    }
}

slpj::Buffer decode_chunk(string_view encoded) {
    constexpr string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static constexpr auto codes = [] (string_view chars) {
        std::array<unsigned,256> table{};
        table.fill(64);
        for (unsigned i=0;i<chars.size();++i) table[static_cast<unsigned char>(chars[i])] = i;
        return table;
    }(alphabet);
    const auto invalid = [] { fail("invalid_project","標準 Base64 のパディングを含めてください。","args.data"); };
    if (encoded.empty() || encoded.size()%4 || encoded.size()>max_string) invalid();
    slpj::Buffer bytes;
    bytes.reserve(encoded.size()/4*3);
    while (!encoded.empty()) {
        const auto digit = [&](int i) { return codes[static_cast<unsigned char>(encoded[i])]; };
        const auto a=digit(0), b=digit(1), c=digit(2), d=digit(3);
        const bool pad_c = encoded[2]=='=', pad_d = encoded[3]=='=';
        if (a==64 || b==64 || (c==64 && !pad_c) || (d==64 && !pad_d) ||
            ((pad_c || pad_d) && encoded.size()!=4) || (pad_c && (!pad_d || (b&15))) ||
            (!pad_c && pad_d && (c&3))) invalid();
        bytes.push_back(std::uint8_t(a<<2 | b>>4));
        if (!pad_c) bytes.push_back(std::uint8_t(b<<4 | c>>2));
        if (!pad_d) bytes.push_back(std::uint8_t(c<<6 | d));
        encoded.remove_prefix(4);
    }
    return bytes;
}
} // namespace

Json Engine::project_save(const Json& a) {
    const auto target = doc().target();
    const auto* supplied = a.find("projectId");
    if (!project_id && !supplied)
        fail("missing_field","新規文書の初回保存には projectId が必要です。","args.projectId");
    const auto id = supplied ? supplied->u64() : project_id;
    if (id==target.document || (project_id && id!=project_id))
        fail("invalid_project","作業文書と異なる固定の原稿 ID を指定してください。","args.projectId");
    const auto offset = std::size_t(a.at("offset").as_int());
    slpj::Buffer fresh;
    if (!offset) check_codec(project::Save{target,id,budget}.encode(doc(),fresh));
    else if (!a.has("ifTarget") || saved_target!=target || saved.empty()) require_ready(Verdict::Stale);
    const auto& bytes = offset ? saved : fresh;
    if (offset>=bytes.size() || offset%project_chunk)
        fail("out_of_range","直前の next を指定してください。","args.offset");
    const auto count = std::min(bytes.size()-offset,project_chunk);
    const auto next = offset+count;
    const string_view data(reinterpret_cast<const char*>(bytes.data()+offset),count);
    Json result = Object{{"projectId",id},{"target",serialize(target)},{"formatVersion",
        layers().has_color() ? slpj::color_version : slpj::format_version},
        {"encoding","base64"},{"size",bytes.size()},{"offset",offset},{"data",base64(data)},
        {"next",next==bytes.size() ? Json{} : Json(next)}};
    if (!offset) {
        project_id=id;
        saved_target=target;
        saved.swap(fresh);
    }
    return result;
}

Json Engine::project_open(const Json& a) {
    const auto current = session ? doc().target() : Target{};
    if (session && (!a.has("ifTarget") || !a.at("replace").flag()))
        fail("replace_required","置換には現在の ifTarget と replace=true が必要です。","args.replace");
    const auto* reference = a.find("savedTarget");
    const auto* data = a.find("data");
    const auto offset = std::size_t(a.at("offset").as_int());
    const bool final = a.at("final").flag();
    if (bool(reference)==bool(data) || (reference && (offset || !final)))
        fail("invalid_project","savedTarget または data の一方だけを指定してください。","args");
    slpj::Buffer transfer;
    if (reference) {
        if (saved.empty() || read_target(*reference)!=saved_target) require_ready(Verdict::Stale);
    } else {
        auto chunk = decode_chunk(data->str());
        if (offset && (current!=upload_target || offset!=upload.size())) require_ready(Verdict::Stale);
        if (offset+chunk.size()>project_bytes || (!final && offset+chunk.size()==project_bytes))
            fail("work_limit","SLPJ の最大容量を超えました。","args.data");
        if (!offset) { upload.clear(); upload_target=current; }
        upload.insert(upload.end(),chunk.begin(),chunk.end());
        if (!final)
            return Object{{"opened",false},{"next",upload.size()},{"projectId",nullptr},{"target",nullptr}};
        transfer.swap(upload);
    }
    slpj::Opened opened;
    api::SessionOptions options;
    if (session) {
        options.viewport=workspace().layout().viewport;
        options.left_handed=workspace().left_handed();
    }
    const project::Open open{current,budget,options};
    check_codec(open.prepare(reference ? saved : transfer,opened));
    check_codec(open.check(session ? &doc() : nullptr,a.at("replace").flag()));
    Json result = Object{{"opened",true},{"next",nullptr},{"projectId",opened.project_id},
                          {"target",serialize(opened.session->document().target())}};
    // No paths, file handles, proposal objects or old input records cross the swap.
    session.swap(opened.session);
    project_id=opened.project_id;
    slpj::Buffer{}.swap(saved);
    slpj::Buffer{}.swap(upload);
    saved_target=upload_target={};
    reset_contact();
    request=0;
    last_batch=nullptr;
    pan_x=pan_y=0;
    zoom=100;
    return result;
}
} // namespace assistant
