# 段階E調査：ストリーム行の `seq` と `ts_ms`（SDK ソース確認）

調査日：2026-12-01。読み取り専用。対象は `sdk/` 配下の全実装（esp32／linux／その他）。

## 1. `seq`：読んでいる箇所と用途

SDK の4実装すべてがルートの `seq` を読み、用途は全て同一：**重複排除（既に見た行の破棄）による順序の単調性確保**。時刻表示や再送要求には使われていない。

| 実装 | 読み取り箇所 | 用途 |
|---|---|---|
| ESP32（現行 UI） | `esp32/components/muse/muse_chat_session.cpp` L2136–2145 | `seq` が数値で `0 < v <= last` なら行を丸ごと破棄。カウンタは2系統：`message.assistant` は行用（`s_last_row_seq`）、それ以外は `s_last_seq` |
| ESP32（リンク層） | `esp32/components/muse/muse_chat_link.c` L306–310（パース）、L379–380 | `s_row.seq <= s_last_seq` なら return（破棄）。再購読時に `s_last_seq = 0` へリセット（L480） |
| ESP32（apps 版） | `esp32/components/muse_apps/muse_apps_chat.c` L151（キー分類 K_SEQ）、L357–362（パース）、L835–840 | 同じ重複排除。コメントに `/* seen already */` と明記 |
| Linux (Python) | `linux/src/musegadget/service.py` L605（docstring）・L626–638 | docstring に「Events repeating an earlier `seq` are dropped」と明記。メッセージ行とライブイベントで別カウンタにする理由もコメントあり（チャット側の連番はライブ側より小さくなり得るため混ぜると自分のメッセージを落とす） |
| Linux (Python) | `linux/src/musegadget/terminal_chat.py` L63–67、L131–139 | 同じ重複排除パターン |

補足：
- フィクスチャ `esp32/tests/apps_vm_chat_harness.c` の LINES には、同一 `seq:5` の `delta.text_append` 行が意図的に2回現れ、2回目が落ちる前提のテストになっている（重複排除の検証用）。
- `esp32/components/muse/muse_chat.h` L190 のプロトコルコメントにも `@chat {"seq":N,"type":TYPE,...}` と行の形が記載されている。
- つまり `seq` は「ストリーム（購読）単位の単調増加連番」で、再送・重複の検知が SDK 公認の使い方。欠番の検出（再送要求）に使う実装は SDK 内にない。

## 2. `ts_ms`：SDK 内では誰も読んでいない／ epoch かは不明

- `ts_ms` という文字列は SDK ツリー全体（esp32／linux／android／ios／protocols／xplat／zephyr／web-flasher）で、**テストフィクスチャ `esp32/tests/apps_vm_chat_harness.c` にしか現れない**：
- snapshot 行：`"seq":1,"ts_ms":1`
- agent.status 行：`"seq":2,"ts_ms":5`
- それ以外のフィクスチャ行（seq 3〜11）には `ts_ms` 自体が無い。
- どの実装も `ts_ms` をパース・参照しておらず、意味を定義するコメント・ドキュメントも SDK 内に存在しない（`protocols/` にも記載なし）。
- フィクスチャの値は 1 や 5 という小さな合成値で、epoch ミリ秒らしい値ではない。フィクスチャ作者は `ts_ms` を「存在しうる数値フィールド」程度にしか扱っていないと読める。
- **結論：`ts_ms` がサーバの epoch ミリ秒である根拠は SDK コードには無い。** 名前からの推測の域を出ない。確定させるには実機ストリームの実値（13桁前後で現在時刻と整合するか）を見るしかない（現行診断は型=number までしか取っていない）。

## 3. `emitted_at_ms` と `ts_ms` の関係：SDK からは不明

- `emitted_at_ms` は SDK 内のどこにも現れない（唯一の出現は自作 `esp32/main/approval_watch.c` のコメントで、これは段階Bの実機構造ダンプ由来）。SDK のコード・フィクスチャ・ドキュメントはこのフィールドを一切扱っていない。
- したがって「`emitted_at_ms` とルートの `ts_ms` が同じものか」は **コードからは判断できない**。
- 構造上の観察（実機ダンプ＋フィクスチャの形からの整理であり、SDK の保証ではない）：
- `ts_ms` は全イベント共通の行ルート（エンベロープ側）。
- `emitted_at_ms` は approvals.snapshot の payload 内にだけ観測された、スナップショット固有のフィールド。
- 置き場所が違うため、別物として設計されている可能性が高いが、同値かどうかは実値の突き合わせでのみ確定できる。

## まとめ（実装への含意）

- `seq` の重複排除は SDK 全実装の標準動作。ガジェット側で再接続時の二重処理を避けたい場合に同じ方式が使える。
- `ts_ms` の意味・単位、`emitted_at_ms` との同値性は、どちらも SDK からは裏付けが取れない。時計表示などに使うなら、まず実機で両フィールドの実値を採取し、現在時刻（epoch ms）との整合と相互の差分を確認する必要がある。
