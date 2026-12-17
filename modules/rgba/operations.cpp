// SPDX-License-Identifier: Apache-2.0
#include "modules/rgba/module.hpp"

namespace slopigment::studio::rgba {

std::string_view operation_types() noexcept {
    static_assert(color::Surface::tile_side == 64 && Limits{}.max_edits == 64 &&
                  Limits{}.max_history_bytes == 134217728 && Limits{}.max_stroke_tiles == 2048);
    return R"json({
  "version":1,
  "bindings":{"cpp":true,"gui":false,"cli":false,"mcpList":false,"mcpCall":false},
  "imports":{"color::operation_types()":["Surface","Target","PaintRequest","PaintState","PaintStatus","Bounds"]},
  "unknownFields":"reject","requiredUnlessDefault":true,
  "units":{"position":"document px, integer centres, top-left, right/down","radius":"px",
    "pressure":"0..65535","opacity":"0..65535 per stroke","flow":"0..65535 per dab",
    "ink":"linear sRGB premultiplied RGBA16, RGB <= A","first":"zero-based dab index",
    "storage":"bytes","revision":"monotone uint64","layer":"stable nonzero LayerId"},
  "types":{
    "StrokeEditor":{"handle":"host","bind":["Surface","Target","Limits"],"writers":1},
    "Limits":{"fields":{"max_edits":"size","max_history_bytes":"size","max_stroke_tiles":"size"},
      "defaults":{"max_edits":64,"max_history_bytes":134217728,"max_stroke_tiles":2048},
      "max_stroke_tiles_range":[0,4096],"history":"undo + redo, plus one edit in preparation"},
    "DirtyRow":{"fields":{"x":"int","y":"int","mask":"uint64"},
      "meaning":"bit i = changed pixel (x+i,y), x aligned to 64 px"},
    "Result":{"fields":{"status":"PaintStatus","target":"Target","committed":"bool",
      "limit":["None","Paint","StrokeTiles","History"],"damage":"Bounds","changed_pixels":"size",
      "dirty":{"items":"DirtyRow","order":["tileY","tileX","y"]}},"dirtyLifetime":"until next write command",
      "redraw":"iterate exact dirty rows even on failure, damage is a half-open envelope"},
    "State":{"fields":{"paint":"PaintState","history_target":"Target","limits":"Limits",
      "undo_depth":"size","redo_depth":"size","history_bytes":"size","pending_tiles":"size",
      "pending_rows":"size","pending_pixels":"size","working_bytes":"size"}}
  },
  "policy":{"receiver":"StrokeEditor","permission":"host-approved layer, origin grants no access",
    "inputs":["calibrated contact","explicit fixed pressure","synthetic dabs"],
    "skip":["hover","zero pressure","Missing with zero pressure","centre outside"],
    "interpolate":false,"concurrency":"match live Target and active StrokeKey, one writer",
    "preview":"Begin, Append, then Finish or Cancel with same key and brush, first = received",
    "commit":"changed Single or Finish creates one undo step, drops redo and increments revision once",
    "cancel":"empty Cancel restores all packets, does not change revision or history",
    "history":"idle only, expected = live = history_target, increments revision once, no wrap",
    "externalRevision":"next changed stroke on same binding starts fresh history"},
  "errors":{
    "Invalid":"値、対象、筆設定、取消時の空配列を確認",
    "Unsupported":"未対応の列挙値と未補正の筆圧を修正",
    "Stale":"最新の対象と履歴の版を取得し直す。外部変更中の仮描画は復元",
    "Busy":"入力元とポインターを確認し、進行中の操作の終了を待つ",
    "OutOfOrder":"一筆番号、受理位置、Undo・Redo の残数を確認",
    "Limit":"limit を確認。Paint は点数、面積、版、色面の上限。StrokeTiles は一筆の範囲、History は履歴容量を見直す",
    "NoMemory":"空き容量を確保し、状態を読んで再試行。復元された一筆には新番号を使う"
  },
  "exampleContext":{"surface":{"width":3,"height":2,"tileLimit":1},
    "target":{"document":9,"revision":20,"layer":11},
    "exampleOrder":["rgba.state","rgba.paint","rgba.undo","rgba.redo"]}
})json";
}

std::span<const Operation> operations() noexcept {
    static constexpr Operation entries[]{
        {"rgba.state", "仮描画の受理位置、対象、履歴と使用量を確認", &StrokeEditor::state,
         R"json({"args":{},"result":"State","writes":false,"example":{},
           "expect":{"undo_depth":0,"redo_depth":0,"pending_pixels":0}})json"},
        {"rgba.paint", "編集層へ一筆を描く。途中の表示、確定、取消に共通", &StrokeEditor::paint,
         R"json({"args":{"request":"PaintRequest"},"result":"Result","writes":true,"undo":"rgba.undo",
           "example":{"request":{"key":{"target":{"document":9,"revision":20,"layer":11},"origin":"Assistant","pointer":0,"id":1},
             "brush":{"ink":[24576,8192,1,32768]},"dabs":[{"sample":{"x":0,"y":0,"pressure":65535,"contact":true}}]}},
           "expect":{"status":"Ok","committed":true,"target":{"document":9,"revision":21,"layer":11},"changed_pixels":4},
           "expectImmediateRetry":{"status":"Stale","committed":false,"target":{"document":9,"revision":21,"layer":11},"changed_pixels":0},
           "cancelExampleAfterRedo":[
             {"request":{"key":{"target":{"document":9,"revision":23,"layer":11},"origin":"Human","pointer":5,"id":2},
               "brush":{},"phase":"Begin","dabs":[{"sample":{"x":2,"y":1,"pressure":32768,"contact":true}}]}},
             {"request":{"key":{"target":{"document":9,"revision":23,"layer":11},"origin":"Human","pointer":5,"id":2},
               "brush":{},"phase":"Cancel","first":1,"dabs":[]}}
           ],"expectCancel":{"status":"Ok","committed":false,"target":{"document":9,"revision":23,"layer":11}}})json"},
        {"rgba.undo", "直前の一筆の変更画素を元に戻す", &StrokeEditor::undo,
         R"json({"args":{"expected":"Target"},"result":"Result","writes":true,"undo":"rgba.redo",
           "example":{"expected":{"document":9,"revision":21,"layer":11}},
           "expect":{"status":"Ok","committed":true,"target":{"document":9,"revision":22,"layer":11},"changed_pixels":4}})json"},
        {"rgba.redo", "取り消した一筆を確定時の値で再適用", &StrokeEditor::redo,
         R"json({"args":{"expected":"Target"},"result":"Result","writes":true,"undo":"rgba.undo",
           "example":{"expected":{"document":9,"revision":22,"layer":11}},
           "expect":{"status":"Ok","committed":true,"target":{"document":9,"revision":23,"layer":11},"changed_pixels":4}})json"}
    };
    return entries;
}
} // namespace slopigment::studio::rgba
