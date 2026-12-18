// SPDX-License-Identifier: Apache-2.0
#include "assistant.hpp"
#include "product/presets/module.hpp"
#include "inventory.hpp"
#include "product/gui/studio_actions.hpp"
#include <algorithm>
#include <sstream>
#include <set>

namespace assistant {
namespace gui = slopigment::studio::gui;
namespace brush_panel = slopigment::studio::dockui::brush_panel;
namespace {
using namespace schema;
Json step(string_view op, Json args = Object{}) {
    return Object{{"op",op},{"version",1},{"args",std::move(args)}};
}
Json shape() { return Object{{"type","object"}}; } // an arbitrary JSON Schema or argument object
Json call_schema() {
    return record({{"op",text(1,80)},{"version",integer(1,1)},{"args",shape()}});
}
Json summary_schema() {
    return record({{"id",text()},{"purpose",text()},{"group",text()},{"version",integer(1,1)},
                   {"implemented",boolean()},{"readOnly",boolean()}});
}
Json binding_schema(bool include_operation = false) {
    Object fields{{"source",text()},{"path",text()},{"value",Object{}},
                  {"effect",choices({"ink","gate","control"})}};
    if (include_operation) fields.emplace("operation",text(1,80));
    return record(std::move(fields));
}
Json limits_schema() {
    Object fields;
    const auto build_limits = limits();
    for (const auto& [id,v] : build_limits.obj())
        fields.emplace(id,counter(v.u64(),v.u64()));
    return record(std::move(fields));
}
const Array& inventory_kinds() {
    static const Array names{"gui","packet","value","host","native","settings","session",
                             "requested_input","requested_operation"};
    return names;
}
Json access_rule() {
    using A = gui::Access;
    return choices({gui::access_name(A::Bound),gui::access_name(A::Partial),gui::access_name(A::Local),
                    gui::access_name(A::Unsupported),gui::access_name(A::Reserved)},
        "GUI と入力元の区分。gui_only は画面内、unsupported は助手未対応、reserved は予約のみ。");
}
Json counts_schema() {
    const auto count = integer(0,1000000);
    const auto group = record({{"total",count},{"bound",count},{"partial",count},{"unbound",count}});
    Object categories{{"all",group}};
    for (const auto& name : inventory_kinds()) categories.emplace(name.str(),group);
    return record(std::move(categories),"絞り込み前の全項目。操作数とは分母が異なる。");
}
Json coverage_item_schema() {
    const auto usage = record({{"accepted",boolean("該当する合成パケットを直接受理できるか。")},
        {"record",choices({"last_batch","none"},"直近に成功した一回分の記録。")},
        {"replay",choices({"same_context","none"},"同じ対象・設定・直前状態で再入力。")},
        {"pixels",choices({"ink","gate","none"},"ink は描画値、gate は所有・順序・接触の制御。")}});
    return object({{"id",text()},{"kind",choices(inventory_kinds())},{"label",text()},{"file",text()},
                   {"anchor",text()},{"status",choices({"bound","partial","unbound"})},
                   {"access",access_rule()},{"gap",nullable(text())},{"hardwareTested",boolean()},
                   {"input",usage},{"bindings",array(binding_schema(true),0,256)}},
                  {"id","kind","label","file","anchor","status","gap","hardwareTested","bindings"});
}
Json metadata_schema() {
    auto result = summary_schema();
    auto fields = result.at("properties").obj();
    fields.insert({{"inputSchema",shape()},{"outputSchema",shape()},{"permission",text()},
        {"changes",text()},{"history",text()},{"requires",text()},{"conflict",text()},
        {"devices",array(text(),1,8)},{"coordinates",text()},{"missing",text()},
        {"retry",text()},{"cancel",text()},{"errors",array(text(),1,80)},
        {"recovery",text()},{"limits",limits_schema()},{"bindings",array(binding_schema(),0,256)},
        {"example",array(call_schema(),1,64)}});
    return record(std::move(fields));
}
Json id_rule() { return counter(1,UINT64_MAX); }
Json pointer_rule() { return counter(0,UINT32_MAX,"合成ポインター番号。0 も有効。"); }
Json alpha() { return integer(0,65535,"16 bit"); }
Json xy() { return integer(-32768,32767,"文書 px。着筆は紙内。移動で紙を離れると補間を切る。"); }
Json mapping_schema() {
    return record({{"points",array(integer(1,1024),3,3)},{"fixed",boolean()}});
}
Json device_schema() {
    return record({{"token",counter(0,UINT64_MAX)},{"method",counter(0,UINT32_MAX)}},
                  "機器を区別する合成値。実機の識別情報は不要。");
}
Json calibration_schema() {
    return record({{"active",boolean()},{"status",choices({"measuring","short_line","zero_only",
        "endpoints_only","unreported","missing","low_range","too_long","ready","fixed","default","closed"})},
        {"device",device_schema()},
        {"current",mapping_schema()},{"candidate",nullable(mapping_schema())},
        {"lines",integer(0,3)},{"samples",counter(0,UINT64_MAX)}});
}
Json strength() {
    return integer(0,brush_panel::max_stabilization,"手ぶれ補正の強さ（%）。初期値 0 は補正なし。");
}
Json brush_schema() {
    return record({{"radius",integer(1,1024)},{"spacing",integer(0,1024)},
                   {"stabilization",strength()},
                   {"density",integer(1,100)},{"tool",choices({"brush","eraser","hand","picker"})}});
}
Json profile_name_schema() {
    Array ids;
    for (auto name : pen_presets::stock_ids) ids.emplace_back(name);
    return choices(std::move(ids), "標準ペンの旧指定。値を読み直してから、同時に送った項目を上書きします。");
}
Json profile_id_schema() {
    return text(1,static_cast<int>(pen_presets::max_id_bytes),"brush.presets または brush.register が返す ID。");
}
Json tip_shape_schema() {
    Array ids;
    for (const auto& shape : pen_presets::tip_shapes) ids.emplace_back(shape.first);
    return choices(std::move(ids), "丸、線画、ぼかし、平筆の筆先。");
}
Object paint_fields() {
    Array modes;
    for (const auto& mode : pen_presets::deposition_modes) modes.emplace_back(mode.first);
    return {{"deposition",choices(std::move(modes),"均一か移動に応じた重ね付き。ウェットと重ね付きは併用不可。")},
            {"wet",boolean("選択層の着筆前の色を拾う。")},
            {"pickup",integer(0,65535,"ウェット時の拾う量。")},
            {"deposit",integer(0,65535,"塗布量。")}};
}
Object pen_fields(int max_radius) {
    return {{"radius",integer(1,max_radius,"文書 px、太さはこの値の 2 倍。")},
            {"spacing",integer(0,max_radius,"半径以下。0 は自動、筆圧による線幅変化時は実効 1 px。")},
            {"stabilization",strength()},
            {"shape",tip_shape_schema()},
            {"grain",integer(0,100,"原稿座標に固定した紙目。0 は紙目なし。")},
            {"pressureWidth",boolean("筆圧を太さに反映する。")},
            {"pressureOpacity",boolean("筆圧を濃度に反映する。")}};
}
Object profile_fields() {
    auto fields = pen_fields(1024);
    fields.merge(paint_fields());
    fields.emplace("profile",profile_name_schema());
    fields.emplace("id",profile_id_schema());
    return fields;
}
Json profile_output_schema() {
    auto fields = pen_fields(1024);
    fields.emplace("profile",profile_id_schema());
    fields.emplace("effectiveSpacing",integer(1,1024,"実効間隔。"));
    fields.emplace("density",integer(1,100,"全体の濃度。消しゴムは常に 100%。"));
    fields.emplace("tool",choices({"brush","eraser","hand","picker"}));
    Array needed;
    for (const auto& [key, rule] : fields) needed.emplace_back(key);
    fields.merge(paint_fields()); // Default stock profiles keep their legacy result shape.
    return object(std::move(fields),std::move(needed));
}
Json registered_pen_schema() {
    auto settings = pen_fields(32);
    settings.merge(paint_fields());
    return record({{"id",profile_id_schema()},
                   {"label",text(1,static_cast<int>(pen_presets::max_name_bytes),"表示名。ファイル名ではありません。")},
                   {"stock",boolean("標準ペンなら真。")},
                   {"settings",record(std::move(settings),"未調整の登録値。")}});
}
Json proposal_schema() {
    return record({{"request",counter(0,UINT64_MAX)},{"phase",choices({"idle","prepared","pending",
                   "received","preview","rejected","cancelled","applied"})},
                   {"source",nullable(target())},{"region",nullable(region())}});
}
Json change_schema(bool events = false) {
    Object fields{{"target",target()},{"committed",boolean("文書の版が進んだときに真。")},
        {"drawing",boolean()},{"damage",nullable(region())},{"undoDepth",integer(0,64)},
        {"redoDepth",integer(0,64)}};
    if (events) {
        auto sample = record({{"x",xy()},{"y",xy()},{"contact",boolean()},{"pressure",alpha()}},
                              "Session に渡した点。可変幅なら校正済み筆圧、固定幅なら濃度反映後の値。");
        fields.emplace("events",array(object({
            {"event",choices({"begin","move","end","cancel"})},{"pointer",pointer_rule()},
            {"status",choices({"accepted","missing","zero","fixed","released","cancelled","disconnected","mapped"})},
            {"calibrated",alpha()},{"sample",sample},{"tail",sample}},
            {"event","pointer","status","calibrated","sample"},
            "tail があれば同じポインターの move として sample の直前に補った区間端。"),1,max_batch));
    }
    return record(std::move(fields));
}
Json state_schema() {
    auto layer = record({{"id",counter(0,UINT64_MAX)},{"visible",boolean()},{"opacity",alpha()},
                         {"locked",boolean()},{"paper",boolean()},{"name",text(0,1024)},
                         {"color",boolean("カラー層。空でも RGBA16 を保持。")},{"tiles",integer(0,4096)}});
    return record({{"target",target()},{"width",integer(1,max_side)},{"height",integer(1,max_side)},
        {"projectId",nullable(id_rule())},{"dpi",counter(0,UINT32_MAX)},{"lastLayerId",id_rule()},
        {"layers",array(layer,2,max_layers+1,"下から上。先頭は固定用紙 ID 0。")},
        {"drawing",boolean()},{"pointer",nullable(pointer_rule())},{"route",choices({"idle","pen.samples","pen.ink"})},
        {"undoDepth",integer(0,64)},{"redoDepth",integer(0,64)},{"undoLayer",nullable(id_rule())},
        {"brush",brush_schema()},{"pressure",calibration_schema()},{"proposal",proposal_schema()}});
}
Json raster_schema() {
    auto result = object({{"region",region()},{"width",integer(1,max_side)},{"height",integer(1,max_side)},
        {"gray16",array(alpha(),1,max_render,"墨のみ。左上から行優先。0 が黒、65535 が白。")},
        {"rgba16",array(alpha(),4,4*max_render,"カラー原稿。行優先の線形 sRGB、乗算済み RGBA の順。")}},
        {"region","width","height"});
    result["oneOf"] = Array{Object{{"required",Array{"gray16"}}},Object{{"required",Array{"rgba16"}}}};
    return result;
}
Json workspace_schema() {
    auto rect = record({{"x",integer(0,8192)},{"y",integer(0,8192)},
                        {"width",integer(1,8192)},{"height",integer(1,8192)}});
    auto item = record({{"control",text()},{"bounds",rect},{"checked",boolean()},
                        {"expanded",boolean()},{"enabled",boolean("画面内での可否。CLI の対応は別途確認。")}});
    return record({{"target",target()},{"width",integer(1,8192)},{"height",integer(1,8192)},
        {"dpi",integer(48,768)},{"leftHanded",boolean()},{"focus",text()},{"canvas",rect},
        {"items",array(item,1,static_cast<int>(ui::control_count))},{"brush",brush_schema()},
        {"panX",integer(-32768,32768)},{"panY",integer(-32768,32768)},{"zoom",integer(25,400)}});
}
Json packet_schema() {
    auto stamp = object({{"connection",counter(0,UINT64_MAX)},{"contact",counter(0,UINT64_MAX)},
                         {"sequence",counter(0,UINT64_MAX)}},{"connection"},
        "省略時は全 0。採番時は全て正。接続内の接地番号、一接地内の連番は昇順。切断は connection のみ。");
    return object({
        {"source",fallback(choices({"pen","mouse"},"互換マウスとタッチは未対応。"),"pen")},
        {"action",choices({"down","update","up","cancel","disconnect"},
            "切断は source と stamp.connection に限る。up と cancel の座標は記録のみ。")},
        {"pointer",pointer_rule()},{"stamp",stamp},{"x",xy()},{"y",xy()},
        {"contact",boolean("既定は down と update で真。update の偽は離筆。")},
        {"in_range",boolean("ペン専用、既定は真。update の偽は取消。up と cancel では記録のみ。")},
        {"pressure",nullable(integer(0,1024,"ペンの生値。0 は実測ゼロ、省略・null は未報告。"))},
        {"pressure_expected",boolean("接触中のペン専用、既定は真。偽で一度も報告がない場合だけ固定最大。")}
    },{"action"},"接触中は x,y が必須。pointer は既定 1。マウスは筆圧と検出範囲を指定しない。");
}
Json ink_schema() {
    auto sample = record({{"x",xy()},{"y",xy()},{"contact",boolean("begin と move は真。")},
                          {"pressure",integer(0,65535,"補正済みの値。0 は補間を切る。")}});
    return object({{"event",choices({"begin","move","end","cancel"})},
        {"pointer",fallback(pointer_rule(),1)},{"sample",sample}},{"event"},
        "begin と move は sample 必須。end の接触点は最後に描く。cancel は sample 禁止。");
}

constexpr auto no_history = "文書の履歴と版を変えない。";
constexpr auto layer_history = "変更時は版を進め Redo を消去。層設定自体は Undo 対象外。";
constexpr auto ink_history = "有効な一筆を終了すると版と Undo が各 1 増え Redo を消去。取消なら復元。";
constexpr auto idle = "文書を作成済みで、描画と試し書きが停止中。";
constexpr auto paintable = "ブラシまたは消しゴム、表示中・不透明度が正・未ロックの層。継続は同じ経路と所有者。";
constexpr auto dry = "外部送信なし。メモリ内の合成編集 1 件に限る。";

// Resolve a public input path, including each array edge. A binding with an
// invalid constant must fail at catalog construction, before any edit.
const Json& field_schema(const Json& rule, string_view path) {
    const auto dot = path.find('.');
    auto field = path.substr(0,dot);
    const bool element = field.ends_with("[]");
    if (element) field.remove_suffix(2);
    const auto& property = rule.at("properties").at(field);
    const auto& value = element ? property.at("items") : property;
    return dot == path.npos ? value : field_schema(value,path.substr(dot+1));
}
} // namespace

const std::vector<Operation>& catalog() {
    using namespace schema;
    static const auto result = [] {
        std::vector<Operation> ops;
        const auto add = [&](string id, string purpose, Handler run, Json input_rule, Json output_rule,
                             Array recipe, string permission = "read", string changes = "なし",
                             string history = no_history, string pre = "文書を作成済み。",
                             Array devices = {"offline"}) {
            if (id.starts_with("catalog.")) pre = "文書不要。";
            if (permission != "read" && run != &Engine::create && !input_rule.at("properties").has("ifTarget"))
                input_rule["properties"]["ifTarget"] = target();
            ops.push_back({std::move(id),std::move(purpose),std::move(input_rule),std::move(output_rule),
                run,std::move(recipe),std::move(permission),std::move(changes),std::move(history),
                std::move(pre),std::move(devices),{}});
        };
        const auto bind = [&](string source, string path = {}, Json value = nullptr, string effect = "control") {
            ops.back().bindings.emplace_back(Object{{"source",std::move(source)},{"path",std::move(path)},
                                                     {"value",std::move(value)},{"effect",std::move(effect)}});
        };
        const auto new_doc = step("document.create",Object{{"width",32},{"height",16}});
        const auto layer = step("layer.create");
        const auto pen = step("pen.samples",Object{{"samples",Array{
            Object{{"action","down"},{"x",4},{"y",7},{"pressure",512}},
            Object{{"action","update"},{"x",25},{"y",9},{"pressure",900}},Object{{"action","up"}}}}});
        const auto start = step("pen.samples",Object{{"samples",Array{Object{{"action","down"},
            {"x",4},{"y",7},{"pressure",512}}}}});
        const auto back = step("history.undo");
        const auto info = record({{"id",text(1,80,"操作 ID。")}});
        const auto summaries = array(summary_schema(),0,256);
        add("catalog.capabilities","この実行ファイルの操作一覧、上限、対応範囲を取得する。",&Engine::capabilities,
            object(),record({{"version",text()},{"offline",boolean()},{"operations",summaries},
                {"limits",limits_schema()},{"coverage",counts_schema()},{"guide",text()},{"hardwareTested",boolean()}}),
            {step("catalog.capabilities")});
        add("catalog.search","操作 ID、説明、入力名から検索し、分野とページで絞る。",&Engine::search,
            object({{"query",fallback(text(0,128),"")},{"group",text(1,32,"分野 ID。省略時は全分野。")},
                    {"offset",fallback(integer(0,1000000),0)},{"limit",fallback(integer(1,100),20)}}),
            record({{"total",integer(0,256)},{"next",nullable(integer(0,256))},{"operations",summaries}}),
            {step("catalog.search",Object{{"query","筆圧"}})});
        add("catalog.describe","引数、返値、制約、失敗時の対応と実行例を取得する。",&Engine::describe,
            info,metadata_schema(),{step("catalog.describe",Object{{"id","pen.samples"}})});
        add("catalog.example","新しいプロセスで順に実行できる例を取得する。",&Engine::example,
            info,record({{"steps",array(call_schema(),1,64)}}),
            {step("catalog.example",Object{{"id","document.render"}})});
        add("catalog.guide","オフラインでの始め方を読む。",&Engine::getting_started,object(),
            record({{"uri",text()},{"text",text()}}),{step("catalog.guide")});
        add("catalog.coverage","入力と GUI の操作ごとに接続先、画面専用、未対応、予約を検索する。",&Engine::inventory,
            object({{"query",fallback(text(0,128,"項目 ID、名称、未対応の理由を部分一致で検索。"),"")},
                    {"kind",choices(inventory_kinds())},
                    {"access",access_rule()},
                    {"status",choices({"bound","partial","unbound"})},
                    {"offset",fallback(integer(0,1000000),0)},{"limit",fallback(integer(1,512),512)}}),
            record({{"counts",counts_schema()},{"total",integer(0,1000000)},{"next",nullable(integer(0,1000000))},
                    {"items",array(coverage_item_schema(),0,512)}}),{step("catalog.coverage",Object{{"kind","packet"}})});

        add("document.create","白紙と描画層 ID 1 を持つ単色文書を一つ作る。",&Engine::create,
            record({{"width",integer(1,max_side,"文書幅 px")},{"height",integer(1,max_side,"文書高さ px")}}),
            state_schema(),{new_doc},"create","メモリ内の文書 ID 1","版 0 から開始。上書きなし。",
            "新しいプロセス。幅×高さは 4,194,304 画素以下。");
        bind("api.Session.Session");
        add("document.state","文書、版、全層、選択、筆、履歴、測定、提案を照会する。",&Engine::state,
            object(),state_schema(),{new_doc,layer,pen,step("document.state")});
        bind("api.Session.document");
        add("document.render","表示層を紙に合成し、指定範囲を墨のみなら gray16、カラーなら rgba16 で返す。途中の筆も含む。",&Engine::render,
            object({{"region",region()}}),raster_schema(),
            {new_doc,layer,pen,step("document.state"),back,step("history.redo"),step("document.render")},
            "read","なし",no_history,"省略時は文書全体。最大 65,536 画素。大きい紙は範囲で分割。");
        bind("api.Session.render");
        add("document.export","確定した表示層を PNG に統合し Base64 で返す。墨のみは 8 bit グレー、カラー原稿は用紙を除く透過 PNG。ファイル作成なし。",
            &Engine::export_png,object({{"region",region()}}),
            record({{"mimeType",choices({"image/png"})},{"encoding",choices({"base64"})},
                {"width",integer(1,max_side)},{"height",integer(1,max_side)},{"data",text(1,6000000)}}),
            {new_doc,layer,pen,step("document.export")},"read","なし",no_history,
            "描画停止中。省略時は全文書。非表示層・編集情報・比較中の提案は含まない。カラーは 524,288 画素以下の範囲を指定。");

        const auto saved_at = serialize(Target{1,5,2});
        Array project_steps{new_doc,pen,layer,step("layer.visible",Object{{"layer",1},{"visible",false}}),
            step("project.save",Object{{"projectId",71},{"ifTarget",saved_at}})};
        const auto offset = fallback(integer(0,project_bytes-1,"先頭からのバイト数。継続時は next。"),0);
        add("project.save","確定原稿を SLPJ に保存して Base64 で返す。墨のみは v2、カラー層があれば v3。",
            &Engine::project_save,object({{"projectId",counter(1,UINT64_MAX,"初回は作業文書と異なる ID を指定。以降は固定。")},
                {"offset",offset}}),record({{"projectId",id_rule()},{"target",target()},{"formatVersion",integer(2,3)},
                {"encoding",choices({"base64"})},{"size",integer(1,project_bytes)},{"offset",integer(0,project_bytes-1)},
                {"data",text(4,max_string)},{"next",nullable(integer(1,project_bytes-1))}}),
            project_steps,"save","直近の原稿バイト列をメモリ内で更新。ファイル操作なし。",no_history,
            string(idle)+"続きは同じ ifTarget と offset を指定。履歴・提案を除く。");
        bind("product.save");
        project_steps.push_back(step("project.open",Object{{"savedTarget",saved_at},{"ifTarget",saved_at},{"replace",true}}));
        const auto edited = serialize(Target{2,2,2});
        project_steps.push_back(pen);
        project_steps.push_back(back);
        project_steps.push_back(step("project.save",Object{{"ifTarget",edited}}));
        project_steps.push_back(step("project.open",Object{{"savedTarget",edited},{"ifTarget",edited},{"replace",true}}));
        add("project.open","直近の保存版または Base64 の SLPJ を新しい文書 ID で開く。v1 は無損失で移せる原稿に限る。",
            &Engine::project_open,object({{"savedTarget",target()},{"data",text(4,max_string,"標準 Base64 一片。各片を個別に符号化。")},
                {"offset",offset},{"final",fallback(boolean("最後の片だけ true。"),true)},
                {"replace",fallback(boolean("現在の文書を破棄する明示許可。"),false)}}),
            record({{"opened",boolean()},{"projectId",nullable(id_rule())},{"target",nullable(target())},
                {"next",nullable(integer(1,project_bytes-1))}}),
            project_steps,"replace","検証成功時に原稿を置換。途中の断片はメモリ内のみ。",
            "履歴・提案・直前の入力記録を破棄し、版 0 で開始。取消不可。",
            "savedTarget と data は排他。文書がある場合は全片に replace=true と現在の ifTarget が必須。描画・試し書き停止中。");
        bind("api.Session.SessionRaster");
        bind("product.reload");

        add("layer.create","透明な最上層を追加し選択する。",&Engine::layer_create,object(),change_schema(),
            {new_doc,layer},"edit","層と選択",layer_history,idle);
        bind("api.Session.create_layer");
        add("layer.select","既存の描画層を ID で選択する。",&Engine::layer_select,
            record({{"layer",id_rule()}}),change_schema(),{new_doc,layer,step("layer.select",Object{{"layer",1}})},
            "edit","選択","選択変更時は版のみ進む。Redo を保持。",idle);
        bind("api.Session.select_layer","layer");
        const auto row = counter(1,UINT64_MAX,
            "対象の描画層 ID。省略時は選択層。ifTarget.layer は現在の選択層。別の行を変更後は選択を復元し、版は 3 進む。");
        add("layer.visible","指定層を表示・非表示にする。選択は維持する。",&Engine::layer_visible,
            object({{"visible",boolean()},{"layer",row}},{"visible"}),change_schema(),
            {new_doc,pen,layer,step("layer.visible",Object{{"layer",1},{"visible",false},
                                                         {"ifTarget",serialize(Target{1,2,2})}})},
            "edit","対象層の表示",layer_history,idle);
        bind("api.Session.set_visible","visible");
        add("layer.lock","指定層をロックまたは解除する。選択は維持する。",&Engine::layer_lock,
            object({{"locked",boolean()},{"layer",row}},{"locked"}),change_schema(),
            {new_doc,layer,step("layer.lock",Object{{"layer",1},{"locked",true}})},
            "edit","対象層の保護",layer_history,idle);
        bind("api.Session.set_locked","locked");
        add("layer.opacity","指定層の不透明度を変える。0 の層には描けない。",&Engine::layer_opacity,
            object({{"opacity",integer(0,65535,"0 が透明、65535 が不透明。")},{"layer",row}},{"opacity"}),change_schema(),
            {new_doc,pen,step("layer.opacity",Object{{"opacity",32768}})},"edit","対象層の不透明度",layer_history,idle);
        bind("api.Session.set_opacity","opacity");

        add("history.undo","直近の一筆または合成提案の採用を一件戻す。",&Engine::undo,
            object(),change_schema(),{new_doc,pen,back},"edit","履歴対象の層",
            "版を進め、履歴を Redo 側へ一件移す。",string(idle)+"undoLayer が表示中、不透明度が正、未ロック。");
        bind("api.Session.undo");
        add("history.redo","取り消した一筆または合成提案の採用を一件復元する。",&Engine::redo,
            object(),change_schema(),{new_doc,pen,back,step("history.redo")},"edit","履歴対象の層",
            "版を進め Undo 側へ戻す。再作成された採用層は新しい ID。",string(idle)+"Redo 履歴がある。");
        bind("api.Session.redo");

        add("brush.set","ブラシと消しゴムで共有する半径と間隔を設定する。",&Engine::brush_set,
            object({{"radius",integer(1,1024,"文書 px。作成時は 6。")},
                {"spacing",fallback(integer(0,1024,"半径以下の px。0 なら max(1,半径÷4)。"),0)}},{"radius"}),
            brush_schema(),{new_doc,step("brush.set",Object{{"radius",2},{"spacing",1}})},
            "settings","ブラシ",no_history,idle);
        bind("slopigment.Brush.radius","radius",nullptr,"ink");
        bind("slopigment.Brush.spacing","spacing",nullptr,"ink");
        bind("api.SessionOptions.brush","radius");
        add("brush.profile","標準・登録ペンを選び、筆先、紙目、筆圧、付着方式や混色を設定する。",
            &Engine::brush_profile,object(profile_fields()),profile_output_schema(),
            {new_doc,step("brush.profile",Object{{"profile","pencil"},{"shape","round"},{"grain",55},{"deposition","buildup"}}),
                pen,step("document.render"),step("brush.profile")},
            "settings","単体の筆設定のみ。描画道具、前景色、全体濃度は変えない。",no_history,
            string(idle)+"id または旧 profile の一方で元の設定を読み直す。空引数は照会。Studio 共有接続では使えない。",
            {"synthetic.pen","synthetic.mouse"});
        bind("slopigment.Brush.shape","shape",nullptr,"ink");
        bind("slopigment.Brush.grain","grain",nullptr,"ink");
        bind("slopigment.Brush.deposition","deposition",nullptr,"ink");
        add("brush.presets","単体プロセスの標準・登録ペンの ID と元の設定を取得する。",
            &Engine::brush_presets,object(),record({{"presets",array(registered_pen_schema(),
                static_cast<int>(pen_presets::stock_ids.size()),
                static_cast<int>(pen_presets::stock_ids.size() + pen_presets::custom_limit))}}),
            {step("brush.presets")},"read","なし",no_history,"文書不要。共有原稿のペン一覧は取得しません。");
        add("brush.register","渡された .slpreset のテキストからブラシを単体プロセスに登録する。ファイルは読まない。",
            &Engine::brush_register,record({{"preset",text(1,static_cast<int>(pen_presets::max_bytes),
                "UTF-8 の .slpreset 本文。最大 16 KiB。パス・URLは渡さない。")}}),
            record({{"added",boolean("新規登録なら真。同じ元設定の場合は偽。")},
                    {"preset",registered_pen_schema()},
                    {"ignoredColors",integer(0,static_cast<int>(pen_presets::max_colors),"適用しなかった色見本の件数。")}}),
            {step("brush.register",Object{{"preset",R"preset({"version":1,"name":"Test pen","brush":{"radius_px":3,"stabilization":0,"wet":false,"pickup":0,"deposit":65535}})preset"}})},
            "settings","この単体プロセスの一覧だけ。選択、原稿、ファイル、色見本は変更しない。",no_history,
            "文書不要。描画中・筆圧測定中、共有原稿には使えません。");
        constexpr auto setting = brush_panel::stabilization;
        add(string(setting.operation),"次の一筆から手ぶれ補正を設定する。ブラシと消しゴムの生入力に適用。",
            &Engine::brush_stabilization,record({{string(setting.path),strength()}}),brush_schema(),
            {new_doc,step(setting.operation,Object{{"value",65},{"ifTarget",serialize(Target{1,0,1})}})},
            "settings","単体助手のブラシ設定。原稿には保存しない。",no_history,idle,
            {"synthetic.pen","synthetic.mouse"});

        add("color.density","黒インクの濃度を指定する。消しゴムは常に 100%。",&Engine::color_density,
            record({{"density",integer(1,100,"%。作成時は 100。")}}),brush_schema(),
            {new_doc,step("color.density",Object{{"density",50}})},"settings","描画濃度",no_history,idle);
        add("color.pick","スポイトで合成画素を読み、1〜100% の濃度にする。",&Engine::color_pick,
            record({{"x",integer(0,4095,"文書 px")},{"y",integer(0,4095,"文書 px")}}),
            record({{"gray",alpha()},{"density",integer(1,100)}}),
            {new_doc,pen,step("color.pick",Object{{"x",4},{"y",7}})},"settings","描画濃度",no_history,idle);


        add("pen.samples","生のペン筆圧またはマウスの一筆を順に渡す。ゼロ・欠測は補間を切る。",&Engine::samples,
            record({{"samples",array(packet_schema(),1,max_batch,"古い順。一筆を複数の呼出しに分割可能。")}}),
            change_schema(true),{new_doc,layer,pen},"input","選択層、一筆の所有者、直近の入力",ink_history,
            paintable,{"synthetic.pen","synthetic.mouse"});
        for (auto name : {"source","pointer","action","x","y","in_range","contact","pressure","pressure_expected","stamp"}) {
            const string n = name;
            bind("input.PointerInput."+n,"samples[]."+n,nullptr,
                 n == "x" || n == "y" || n == "pressure" ? "ink" : "gate");
        }
        for (auto name : {"connection","contact","sequence"})
            bind("input.PacketStamp."+string(name),"samples[].stamp."+string(name),nullptr,"gate");
        bind("input.Source.Pen","samples[].source","pen","gate");
        bind("input.Source.Mouse","samples[].source","mouse","gate");
        for (const auto& [symbol,key] : std::initializer_list<std::pair<string,string>>{
                 {"Down","down"},{"Update","update"},{"Up","up"},{"Cancel","cancel"},{"Disconnect","disconnect"}})
            bind("input.Action."+symbol,"samples[].action",key,"gate");





        for (auto key : {"document","revision","layer"})
            bind("contract.Target."+string(key),"ifTarget."+string(key),nullptr,"gate");

        const auto ink_down = Object{{"event","begin"},{"sample",Object{
            {"x",4},{"y",5},{"contact",true},{"pressure",32768}}}};
        add("pen.ink","補正済み 16 bit の描画点を渡す。手ぶれ補正は再適用しない。生入力と一筆の途中で混用できない。",&Engine::ink,
            record({{"samples",array(ink_schema(),1,max_batch,"受信順。一筆の途中で分割可能。")}}),
            change_schema(true),{new_doc,step("pen.ink",Object{{"samples",Array{ink_down,Object{{"event","end"}}}}})},
            "input","選択層、一筆の所有者、直近の入力",ink_history,paintable,{"synthetic.mapped"});
        bind("api.Session.mapped_ink","samples[]");
        for (auto key : {"event","pointer","sample"})
            bind("contract.InkEvent."+string(key),"samples[]."+string(key),nullptr,"gate");
        for (auto key : {"x","y","pressure","contact"})
            bind("slopigment.Sample."+string(key),"samples[].sample."+string(key),nullptr,
                 string_view(key) == "contact" ? "gate" : "ink");
        for (const auto& [symbol,key] : std::initializer_list<std::pair<string,string>>{
                 {"Begin","begin"},{"Move","move"},{"End","end"},{"Cancel","cancel"}})
            bind("contract.Event."+symbol,"samples[].event",key,"gate");
        add("pen.cancel","捕捉を解除し、途中の全区間を着筆前に戻す。",&Engine::cancel,
            object(),change_schema(),{new_doc,start,step("pen.cancel")},"input","進行中の筆跡と所有者",
            "確定履歴と版を維持。","着筆済み。筆圧待ちでも使える。");
        bind("api.Session.capture_lost");
        add("pen.last","最後に受理した生入力または補正済み入力の一回分を取り出す。",&Engine::last,
            object(),record({{"batch",call_schema()}}),{new_doc,pen,step("pen.last")},"read","なし",no_history,
            "pen.samples または pen.ink の受理後。再生は同じ対象・設定・直前状態で batch を JSONL に渡す。");

        const auto calibrate = step("pressure.control",Object{{"command","start"}});
        const auto trial_line = step("pressure.line",Object{{"samples",Array{
            Object{{"x",4},{"y",8},{"pressure",100}},Object{{"x",8},{"y",8},{"pressure",120}},
            Object{{"x",12},{"y",8},{"pressure",130}},Object{{"x",16},{"y",8},{"pressure",110}},
            Object{{"x",20},{"y",8},{"pressure",140}}}}});
        add("pressure.control","別紙の筆圧測定を開始・再測定・既定値選択・固定・適用・取消する。",&Engine::pressure_control,
            object({{"command",choices({"start","reset","default","fixed","accept","cancel"})},
                {"device",device_schema()}},{"command"}),calibration_schema(),
            {new_doc,calibrate},"settings","合成機器別の測定と設定",no_history,
            "描画中は不可。device は start のみ。省略時は現機器（初期 1,1）。accept で以後の生入力に適用。",
            {"synthetic.pen"});

        bind("input.TrialDevice.token","device.token"); bind("input.TrialDevice.method","device.method");
        bind("slopigment.PressureCurve.fixed","command","fixed");
        bind("api.SessionOptions.pressure","command","accept");
        add("pressure.line","筆圧調整の別紙に一筆を測定する。判定は status で返す。",&Engine::pressure_line,
            record({{"samples",array(record({{"x",integer(0,255,"試し書き px")},{"y",integer(0,127,"試し書き px")},
                {"pressure",nullable(integer(0,1024,"生値。null は未報告。"))}}),1,1024)}}),
            calibration_schema(),{new_doc,calibrate,trial_line},"settings","試し書きの測定値",no_history,
            "start 後、候補がないとき。弱・中・強の順に正圧を各 5 点以上。移動量の和は各 4096 px 以下。",
            {"synthetic.pen"});
 bind("slopigment.PressureCurve.points","samples[].pressure");
        add("pressure.preview","試し書き用 256×128 の補正前後の α16 を行優先で読む。",&Engine::pressure_preview,
            object(),record({{"width",integer(256,256)},{"height",integer(128,128)},
                {"raw",array(alpha(),32768,32768)},{"adjusted",array(alpha(),32768,32768)}}),
            {new_doc,calibrate,trial_line,step("pressure.preview")},"read","なし",no_history,"試し書き中。");


        add("workspace.state","メモリ上のパネル、可視部品、道具、フォーカスと表示値を調べる。",&Engine::workspace_state,
            object(),workspace_schema(),{new_doc,step("workspace.state")});
        bind("api.Session.workspace");
        const auto screen = region(8192,"画面左上を原点とした半開矩形。単位は表示 px。");
        add("workspace.render","ドット UI の部品と白い作業面を指定範囲で読む。原稿は含まない。",
            &Engine::workspace_render,record({{"region",screen}}),
            record({{"region",screen},{"width",integer(1,8192)},{"height",integer(1,8192)},
                {"rgb24",array(integer(0,16777215),1,max_render,"行優先の不透明 sRGB。0xRRGGBB の整数。")}}),
            {new_doc,step("workspace.render",Object{{"region",serialize(Bounds{4,4,52,52})}})},
            "read","なし",no_history,"画面全体は 4,194,304 画素以下。指定範囲は 65,536 画素以下。");
        bind("api.Session.workspace");
        Array controls, keys;
        for (const auto& item : gui::desktop_controls)
            if (gui::directly_callable(item)) controls.emplace_back(item.name);
        for (const auto& key : gui::logical_keys)
            if (!key.route.operation.empty()) keys.emplace_back(key.route.text);
        add("workspace.control","道具選択、太さ・濃度の巡回、左右配置、パネル、履歴、表示リセットを実行する。",&Engine::control,
            record({{"control",choices(std::move(controls),
                "size は間隔を自動に戻す。assistant はパネル開閉のみ。")}}),
            workspace_schema(),{new_doc,step("workspace.control",Object{{"control","eraser"}})},
            "edit","配置、道具、表示または履歴","undo と redo のみ文書の履歴を移動。",string(idle)+"部品が表示中で有効。");
        bind("api.Session.activate","control");
        bind("desktop.Action.AdjustSize","control","size"); bind("desktop.Action.ChooseColor","control","color");
        bind("desktop.Action.Navigate","control","navigator"); bind("desktop.Action.Undo","control","undo");
        bind("desktop.Action.Redo","control","redo");
        bind("slopigment.Brush.eraser","control","eraser","ink");
        bind("api.SessionOptions.left_handed","control","left_hand");
        add("workspace.key","論理キーを押す。一時道具は down を偽にして元へ戻す。",&Engine::key,
            object({{"key",choices(std::move(keys),"activate は workspace.control の対応部品だけを実行。")},
                {"down",fallback(boolean("偽は hand、picker、temporary_eraser のみ。"),true)}},
                {"key"}),workspace_schema(),{new_doc,step("workspace.key",Object{{"key","hand"}})},
            "edit","配置、フォーカス、道具または履歴","undo と redo のみ文書の履歴を移動。",idle,{"logical.key"});
        bind("api.Session.key","key");
        bind("intent.keys","key");
        add("workspace.resize","メモリ上の作業領域の寸法と DPI を変える。",&Engine::resize,
            object({{"width",integer(1,8192,"client px")},{"height",integer(1,8192,"client px")},
                    {"dpi",fallback(integer(48,768,"dpi"),96)}},{"width","height"}),workspace_schema(),
            {new_doc,step("workspace.resize",Object{{"width",1024},{"height",768}})},
            "settings","部品の配置",no_history,idle);
        bind("api.Session.resize","width"); bind("api.SessionOptions.viewport","width");
        add("view.pan","表示原点を相対移動する。文書座標は不変。",&Engine::pan,
            record({{"dx",integer(-32768,32768,"表示 px")},{"dy",integer(-32768,32768,"表示 px")}}),
            workspace_schema(),{new_doc,step("view.pan",Object{{"dx",3},{"dy",2}})},
            "settings","表示原点",no_history,string(idle)+"原点は各軸 ±32768 px 以内。");

        add("view.wheel","表示倍率をホイールで 25% 刻み、25〜400% の範囲で変える。",&Engine::wheel,
            record({{"ticks",integer(-15,15,"0 以外の整数。正が拡大。")}}),
            workspace_schema(),{new_doc,step("view.wheel",Object{{"ticks",1}})},
            "settings","表示倍率",no_history,idle,{"logical.wheel"});

        add("view.render","移動・倍率を適用した表示の左上を gray16 または rgba16 で確認する。",&Engine::view_render,
            record({{"width",integer(1,256,"表示 px")},{"height",integer(1,256,"表示 px")}}),raster_schema(),
            {new_doc,pen,step("view.render",Object{{"width",32},{"height",16}})},"read","なし",no_history,
            "左上を原点とする 96 DPI 相当の独立表示。画素中心で採取し、紙外は 49151。");

        const auto original = serialize(Target{1,0,1});
        const auto req = record({{"request",id_rule()}});
        const auto request_arg = Object{{"request",1}};
        const auto prep = step("proposal.prepare",Object{{"ifTarget",original},{"region",serialize(Bounds{0,0,32,16})}});
        const auto send = step("proposal.dispatch",Object{{"request",1},{"consent",true}});
        const auto recv = step("proposal.receive",Object{{"request",1},{"source",original},
            {"dabs",Array{Object{{"x",10},{"y",8},{"radius",2},{"alpha",46000}}}}});
        const auto review = step("proposal.compare",request_arg);
        add("proposal.prepare","選択層の矩形に対してオフラインの合成編集を準備する。",&Engine::prepare,
            record({{"ifTarget",target()},{"region",region()}}),proposal_schema(),{new_doc,prep},
            "proposal","合成依頼",no_history,string(dry)+"対象層が編集可能、範囲は最大 65,536 画素。");
        bind("api.Session.prepare","region"); bind("api.Session.proposals");
        add("proposal.dispatch","同意後に指定層の範囲だけを α16 としてメモリに複製する。外部送信なし。",&Engine::dispatch,
            record({{"request",id_rule()},{"consent",boolean("明示的に true を指定する。")}}),
            record({{"proposal",proposal_schema()},{"alpha16",array(alpha(),1,max_render,"対象層の α。行優先。")}}),
            {new_doc,prep,send},"proposal","合成依頼の状態",no_history,string(dry)+"prepare 後、対象版が一致。");
        bind("api.Session.dispatch","consent",true);
        add("proposal.receive","合成結果として元の対象 ID と有限の描点列を渡す。自動採用なし。",&Engine::receive,
            record({{"request",id_rule()},{"source",target()},
                {"dabs",array(record({{"x",integer(0,4095,"文書 px")},{"y",integer(0,4095,"文書 px")},
                    {"radius",integer(1,1024,"文書 px")},{"alpha",integer(1,65535,"α16")}}),1,256)}}),
            proposal_schema(),{new_doc,prep,send,recv},"proposal","合成提案",no_history,
            string(dry)+"dispatch 後。各描点を範囲内に収め、外接正方形の面積和は 1,048,576 以下。");
        bind("api.Session.receive","dabs[]");
        add("proposal.compare","原画と合成提案の画素を並べて返す。旧版の採用は不可。",&Engine::compare,req,
            record({{"proposal",proposal_schema()},{"current",boolean()},{"original",raster_schema()},
                    {"proposed",raster_schema()}}),{new_doc,prep,send,recv,review},
            "proposal","合成提案の比較状態",no_history,string(dry)+"receive 後、描画停止中かつ同じ選択層。");
        bind("api.Session.preview","request"); bind("api.Session.status");
        bind("api.Session.preview_ink","request");
        add("proposal.accept","比較した合成提案を明示的に最上層へ採用する。",&Engine::accept,
            record({{"request",id_rule()},{"ifTarget",target()}}),change_schema(),
            {new_doc,prep,send,recv,review,step("proposal.accept",Object{{"request",1},{"ifTarget",original}})},
            "edit","新しい層。元の選択層を維持。","一件の Undo 対象。版を進め Redo を消去。",
            string(dry)+"compare 後に着筆しておらず、元の対象と版が一致。");
        bind("api.Session.accept","request");
        add("proposal.reject","受領した合成提案を破棄する。",&Engine::reject,req,proposal_schema(),
            {new_doc,prep,send,recv,step("proposal.reject",request_arg)},"proposal","合成提案",no_history,
            string(dry)+"receive 後、採用前。");
        bind("api.Session.reject","request");
        add("proposal.cancel","進行中の合成依頼を中止する。",&Engine::stop,req,proposal_schema(),
            {new_doc,prep,step("proposal.cancel",request_arg)},"proposal","合成依頼",no_history,
            string(dry)+"有効な依頼 ID が必要。");
        bind("api.Session.cancel","request");
        gui::visit_routes([&](const gui::Route& route) {
            if (route.operation.empty()) return;
            auto op = std::find_if(ops.begin(),ops.end(),[&](const auto& item){return item.id == route.operation;});
            if (op == ops.end()) throw std::logic_error("unknown GUI operation");
            Json value = nullptr;
            if (route.number) value = *route.number;
            else if (!route.text.empty()) value = string(route.text);
            if (!route.path.empty()) {
                const auto& field = field_schema(op->input,route.path);
                if (!value.null()) (void)schema::checked(value,field,string(route.source));
            }
            op->bindings.emplace_back(Object{{"source",string(route.source)},{"path",string(route.path)},
                                             {"value",std::move(value)},{"effect","control"}});
        });
        return ops;
    }();
    return result;
}

const Operation* lookup(string_view id) {
    for (const auto& op : catalog()) if (op.id == id) return &op;
    return nullptr;
}

Json limits() {
    return Object{{"lineBytes",max_line},{"stringBytes",max_string},{"jsonDepth",max_depth},
        {"jsonNodes",max_nodes},{"numberBytes",64},{"replyBytes",max_reply},
        {"maxSide",max_side},{"documentPixels",max_pixels},{"renderPixels",max_render},
        {"inkLayers",max_layers},{"paddedLayerPixels",padded_pixels},{"batchSamples",max_batch},
        {"projectBytes",project_bytes},{"projectChunkBytes",project_chunk},
        {"contactSamples",max_contact},{"contactWork",max_ink_work},
        {"undoEdits",core::HistoryLimits{}.max_edits},{"historyBytes",core::HistoryLimits{}.max_bytes}};
}
Json Operation::summary() const {
    return Object{{"id",id},{"purpose",purpose},{"group",group()},{"version",1},
                  {"implemented",true},{"readOnly",read_only()}};
}
Json Operation::describe() const {
    Json d = summary();
    d["inputSchema"] = input;
    d["outputSchema"] = output;
    d["permission"] = permission;
    d["changes"] = changes;
    d["history"] = history;
    d["requires"] = requires_state;
    d["devices"] = devices;
    d["conflict"] = input.at("properties").has("ifTarget")
        ? "ifTarget の文書・版・選択層が一致しなければ拒否。任意の場合は省略で現在の対象。"
        : "プロセス内で直列処理。対象を上書きしない。";
    d["coordinates"] = group() == "view" || group() == "workspace" ? "表示左上から右・下に整数 px。" :
        group() == "pressure" ? "試し書き左上から右・下に整数 px。" :
        "文書左上から右・下に整数 px。矩形は右端と下端を含まない。";
    d["missing"] = "required は必須。default は省略時に補う。null は型で明記した箇所のみ。未知の項目は拒否。";
    d["cancel"] = group() == "pen" ? "離筆前は pen.cancel、確定後は history.undo。" :
        id == brush_panel::stabilization.operation ? "以前の強さを value で再指定する。" :
        id == "brush.profile" ? "以前の値を再指定する。設定自体は Undo の対象外。" :
        group() == "proposal" ? "採用前は proposal.cancel、採用後は history.undo。" :
        group() == "pressure" ? "適用前は pressure.control の cancel。" :
        "呼出し単位で同期完了。取消可能範囲は history を参照。";
    d["retry"] = "結果が不明なら状態を再照会。変更を無条件に再送しない。";
    d["errors"] = Array{"invalid_type","out_of_range","missing_field","unsupported_field","unsupported_value",
                        "input_limit","work_limit","invalid_state"};
    auto& errors = d["errors"].list();
    if (group() != "catalog") {
        for (auto e : {"no_document","busy","stale_target","calibrating"}) errors.emplace_back(e);
    }
    if (id == "brush.register")
        for (auto e : {"invalid_preset","missing_brush","registry_full","preset_conflict"}) errors.emplace_back(e);
    if (id == "brush.profile") errors.emplace_back("unknown_preset");
    if (id == "document.create") errors.emplace_back("document_exists");
    if (group() == "project") {
        errors.emplace_back("invalid_project");
        errors.emplace_back("unsupported_project");
        if (id == "project.open") errors.emplace_back("replace_required");
    }
    if (id == "layer.create" || id == "proposal.accept") errors.emplace_back("layer_limit");
    if (group() == "history") errors.emplace_back("empty_history");
    if (group() == "pen")
        for (auto e : {"invalid_packet","packet_rejected","invalid_stamp","wrong_tool","history_limit",
                       "not_drawing","no_record"}) errors.emplace_back(e);
    if (group() == "proposal")
        for (auto e : {"unknown_request","consent_required","invalid_proposal","review_required","history_limit"})
            errors.emplace_back(e);
    if (group() == "pressure") {
        errors.emplace_back("not_calibrating"); errors.emplace_back("no_candidate");
    }
    if (group() == "workspace") errors.emplace_back("unavailable");
    if (group() == "catalog") errors.emplace_back("unknown_operation");
    d["recovery"] = "error.path と error.recovery を確認。版の不一致時は document.state を読み直す。";
    d["limits"] = limits();
    d["example"] = example;
    d["bindings"] = bindings;
    return d;
}

// This file contains the operation definitions. The inventory is separately
// maintained from the production headers and preview source. Always join FROM
// the inventory, so an unbound member still appears in the denominator.
const Json& coverage() {
    static const Json report = [] {
        const Json inv = parse(inventory_json);
        std::map<string,Array> by_source;
        for (const auto& op : catalog()) {
            for (auto b : op.bindings) {
                b["operation"] = op.id;
                by_source[b.at("source").str()].push_back(std::move(b));
            }
        }
        Object counts;
        auto count = [&](const string& key, const string& status) {
            auto [i,created] = counts.try_emplace(key,Object{
                {"total",0},{"bound",0},{"partial",0},{"unbound",0}});
            auto& c = i->second;
            c["total"] = c.at("total").as_int() + 1;
            c[status] = c.at(status).as_int() + 1;
        };
        std::map<string_view,gui::Access> pending;
        gui::visit_routes([&](const gui::Route& r) {
            if (!pending.emplace(r.source,r.access).second)
                throw std::logic_error("duplicate GUI source: "+string(r.source));
        });
        std::set<string> seen;
        Array items;
        for (const auto& g : inv.at("groups").list()) {
            const auto& kind = g.at("kind").str();
            for (const auto& entry : g.at("items").list()) {
                const string id = g.at("group").str()+"."+entry.at("symbol").str();
                if (!seen.insert(id).second) throw std::logic_error("duplicate inventory entry: "+id);
                auto bindings = std::move(by_source[id]);
                by_source.erase(id);
                const string status = bindings.empty() ? "unbound" : entry.has("gap") ? "partial" : "bound";
                if (entry.at("label").str().empty() || (status!="bound" && entry.get_str("gap").empty()))
                    throw std::logic_error("missing inventory explanation: "+id);
                count("all",status);
                count(kind,status);
                Json item = Object{{"id",id},{"kind",kind},{"label",entry.at("label")},
                    {"file",g.at("file")},{"anchor",entry.has("anchor") ? entry.at("anchor") : entry.at("symbol")},
                    {"status",status},{"gap",entry.has("gap") ? entry.at("gap") : Json{}},
                    {"hardwareTested",false}};
                if (kind=="gui" || kind=="native") {
                    const auto it = pending.find(id);
                    if (it==pending.end()) throw std::logic_error("unknown GUI source: "+id);
                    const auto access = it->second;
                    const auto expected = access==gui::Access::Bound ? "bound" :
                                          access==gui::Access::Partial ? "partial" : "unbound";
                    if (status!=expected || bindings.size()>1)
                        throw std::logic_error("inconsistent GUI binding: "+id);
                    item["access"] = gui::access_name(access);
                    pending.erase(it);
                }
                if (kind == "packet" || kind == "value" || kind == "native" || kind == "requested_input") {
                    const bool accepted = !bindings.empty() && (kind == "packet" || kind == "value");
                    item["input"] = Object{{"accepted",accepted},
                        {"record",accepted ? "last_batch" : "none"},
                        {"replay",accepted ? "same_context" : "none"},
                        {"pixels",accepted ? bindings.front().at("effect") : Json("none")}};
                }
                item["bindings"] = std::move(bindings);
                items.push_back(std::move(item));
            }
        }
        if (!pending.empty()) throw std::logic_error("undocumented GUI action: "+string(pending.begin()->first));
        if (!by_source.empty()) throw std::logic_error("binding missing from inventory");
        return Json(Object{{"counts",std::move(counts)},{"items",std::move(items)}});
    }();
    return report;
}

namespace {
string fold(string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a'-'A';
    return s;
}
Json page(const Json& args, Array records, string key) {
    const int offset = args.at("offset").as_int();
    const int total = static_cast<int>(records.size());
    const int end = std::min(total,offset+args.at("limit").as_int());
    Array result;
    for (int i = offset; i < end; ++i) result.push_back(std::move(records[i]));
    return Object{{"total",total},{"next",end < total ? Json(end) : Json{}},{std::move(key),std::move(result)}};
}
const Operation& named(const Json& args) {
    if (auto op = lookup(args.at("id").str())) return *op;
    fail("unknown_operation","指定の操作 ID はありません。","args.id",
         "catalog.search で実行可能な操作を、catalog.coverage で未対応の項目を検索してください。");
}
}
Json Engine::capabilities(const Json&) {
    Array ops;
    for (const auto& op : catalog()) ops.push_back(op.summary());
    return Object{{"version",version},{"offline",true},{"operations",std::move(ops)},
                  {"coverage",coverage().at("counts")},{"limits",limits()},
                  {"guide",guide_uri},{"hardwareTested",false}};
}
Json Engine::search(const Json& a) {
    const auto query = fold(a.at("query").str());
    const auto group = a.get_str("group");
    Array matches;
    bool found = false;
    for (auto& op : catalog()) {
        if (!group.empty() && op.group() != group) continue;
        found = true;
        if (query.empty() || fold(op.id+" "+op.purpose+" "+dump(op.input)).find(query) != string::npos)
            matches.push_back(op.summary());
    }
    if (!found) fail("unsupported_value","この分野 ID はありません。","args.group");
    return page(a,std::move(matches),"operations");
}
Json Engine::describe(const Json& a) { return named(a).describe(); }
Json Engine::example(const Json& a) { return Object{{"steps",named(a).example}}; }
Json Engine::getting_started(const Json&) { return Object{{"uri",guide_uri},{"text",guide()}}; }
Json Engine::inventory(const Json& a) {
    const auto& report = coverage();
    const auto kind = a.get_str("kind");
    const auto status = a.get_str("status");
    const auto access = a.get_str("access");
    const auto query = fold(a.at("query").str());
    Array selection;
    for (const auto& item : report.at("items").list()) {
        if ((!kind.empty() && item.get_str("kind") != kind) ||
            (!access.empty() && item.get_str("access") != access) ||
            (!status.empty() && item.get_str("status") != status)) continue;
        if (!query.empty()) {
            auto terms = item.at("id").str()+" "+item.at("label").str();
            if (!item.at("gap").null()) terms += " "+item.at("gap").str();
            if (fold(std::move(terms)).find(query) == string::npos) continue;
        }
        selection.push_back(item);
    }
    auto result = page(a,std::move(selection),"items");
    result["counts"] = report.at("counts");
    return result;
}

string guide() {
    std::ostringstream out;
    out << "# Slopigment 助手 " << version << "\n\n"
        << "単色文書をプロセス内で一つだけ扱います。終了すると文書・履歴・設定は消えます。"
           "ファイル、通信、アカウント、外部 AI、任意コードを使いません。\n\n"
        << "1. capabilities で実装済み操作と上限を確認します。search 筆圧 で検索し、"
           "describe pen.samples で型と欠測、example document.render で実行列を取得できます。\n"
        << "2. run-example document.render で試すか、--jsonl の標準入力へ次の行を順に渡します。"
           "各行が一つの操作です。MCP では同じ op を name、args を arguments として tools/call に渡します。\n\n"
        << "~~~jsonl\n";
    for (const auto& command : lookup("document.render")->example) out << dump(command) << '\n';
    out << "~~~\n\n"
        << "3. document.state の target を変更時の ifTarget に指定できます。"
           "brush.stabilization の value は整数 0〜100%。初期値は 0。pen.samples の座標だけを補正し、"
           "補正済みの pen.ink には適用しません。現在値は document.state の brush.stabilization で確認できます。"
           "筆圧 0 と欠測は線を区切ります。離筆前は pen.cancel、確定後は history.undo と history.redo。"
           "brush.presets で標準・登録ペンの ID を取得できます。brush.register へ .slpreset の UTF-8 本文を渡し、"
           "brush.profile の id で選びます。単体プロセスの設定で、共有原稿やファイルには書き込みません。"
           "document.render は行優先。墨のみは gray16 で黒 0、白 65535。カラー原稿は線形 rgba16 です。大きな紙は region で分割し、"
           "document.export で統合 PNG の Base64 を受け取ります。\n"
        << "4. 失敗時は error.code、path、recovery と現在の状態を確認します。"
           "古い版の操作をそのまま再送しないでください。proposal.compare は合成提案と原画を並べます。"
           "外部の生成依頼はできません。\n"
        << "5. catalog.search の group、offset、limit で一覧を絞れます。"
           "catalog.coverage で GUI・入力の入口を検索できます。query は項目 ID・名称・制限が対象です。"
           "access の bound は対応、partial は一部、gui_only は画面専用、unsupported は未対応、"
           "reserved は予約です。後三者の status は unbound です。試験は合成入力のみです。\n"
        << "6. 一行 " << max_line << " バイト以内、入力点は一回 " << max_batch << "、一筆 "
        << max_contact << " 件以内（終了を含む）。入力を拒否されたら途中の一筆の有無を確認し、"
           "残りの点だけを修正するか、pen.cancel でやり直します。\n"
        << "7. bindings の source は操作 ID ではありません。operation を呼び、path に値を渡します。"
           "value が null なら状態と入力スキーマを参照してください。layer は操作する層、"
           "ifTarget.layer は選択中の層です。workspace.key は論理キーで、画面クリックや外部送信はできません。\n"
        << "8. 次の例は新しいプロセスで試します。層 2 を選択したまま層 1 を隠します。"
           "変更後の版は 5 です。document.state の undoLayer を再表示すると一筆を取り消せます。\n\n"
        << "~~~jsonl\n";
    for (const auto& command : lookup("layer.visible")->example) out << dump(command) << '\n';
    out << "~~~\n\n"
        << "9. 新しいプロセスで非表示の層も含め SLPJ を保存し、同じプロセスで再開します。加筆を Undo して保存し直し、もう一度開きます。"
           "初回の projectId は作業文書 ID と別の正整数です。既存原稿の置換には replace=true と現在の ifTarget が必要です。"
           "開くと作業文書 ID が変わり、履歴・提案は消えます。失敗時は現在の原稿を保持します。\n"
        << "パス指定はできません。外部で保持する場合は project.save の data を Base64 復号して順に連結します。"
           "next が null になるまで同じ ifTarget と offset=next で続きを取得します。"
           "再開時は project.open の data に各 " << project_chunk << " バイト以下の片を個別に Base64 化して渡します。"
           "最初は offset=0、続きは offset=next で、最後以外は final=false。savedTarget と data は同時に使えません。\n\n"
        << "~~~jsonl\n";
    for (const auto& command : lookup("project.open")->example) out << dump(command) << '\n';
    out << "~~~\n";
    return out.str();
}

string help(const Operation* detail) {
    std::ostringstream out;
    if (detail) {
        const auto metadata = detail->describe();
        out << detail->id << " v1  " << detail->purpose << "\n"
            << "権限　" << detail->permission << "\n機器　" << dump(detail->devices)
            << "\n前提　" << detail->requires_state << "\n変更　" << detail->changes
            << "\n履歴　" << detail->history << '\n' << metadata.at("conflict").str()
            << '\n' << metadata.at("coordinates").str() << '\n' << metadata.at("missing").str()
            << "\n入力　" << dump(detail->input) << "\n返値　" << dump(detail->output)
            << "\n取消　" << metadata.at("cancel").str() << "\n失敗　" << dump(metadata.at("errors"))
            << '\n' << metadata.at("recovery").str() << '\n' << metadata.at("retry").str()
            << "\n接続　" << dump(detail->bindings)
            << "\n実行例（--jsonl）\n";
        for (const auto& command : detail->example) out << dump(command) << '\n';
        return out.str();
    }
    out << guide() << "\n使い方\n"
        << "  slopigment_assistant --help [ID] | capabilities | --capabilities | search [語] | describe ID\n"
        << "  slopigment_assistant example ID | examples ID | run-example ID | coverage | guide\n"
        << "  slopigment_assistant call ID [JSON] | --jsonl | --mcp\n"
        << "MCP は UTF-8 一行一 JSON-RPC。initialize 後に notifications/initialized を送ります。\n"
        << "組込ガイド　" << guide_uri << "\n上限　" << dump(limits())
        << "\n棚卸し　" << dump(coverage().at("counts")) << "\n\n実装済みの操作\n";
    for (const auto& op : catalog()) out << "  " << op.id << "  " << op.purpose << '\n';
    return out.str();
}
} // namespace assistant
