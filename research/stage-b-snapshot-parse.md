# 段階B 調査：実物 approvals.snapshot が "parse failed" になる原因

- 日付：2026-11-30 夜（diag7 実機確認の直後）
- 事象：diag7 で制御セッション・購読とも成立し `DIAG: event approvals.snapshot` まで届いたが、直後に `DIAG: approvals.snapshot parse failed`。16,424 bytes のフレームの受信・復号（diag7 のインプレース復号含む）は成功しており、失敗は自作モジュール approval_watch のストリーミングスキャナが実物の snapshot を数えられなかった点にある。
- 本調査の範囲：コード変更・ビルドなし。読み取りとホスト検証のみ。
- ホスト検証コード：`research/aw_scan_host_test.c`（スキャナ部分を `research/aw_scanner_extract.inc` として approval_watch.c 57–308行から逐語抽出。ESP ログと strlcpy のみシム化し、本体ソースは無変更）。

## 1. "parse failed" が出る条件（approval_watch.c の全量読み）

`aw_line_done()`（L164–179）が出すのは次の連言が成立したときだけである：

1. 行末（文字列外の `'\n'`）までに `have_event` が立ち、
2. ルートオブジェクトの直接キー `"event"` の値が正確に `"approvals.snapshot"` と読め、
3. それまでに `saw_approvals` が立っていない。

`saw_approvals` が立つのは、バイト `'['` を読んだ瞬間に以下の**全て**が同時に成立した場合に限る（L232–242）：

- その `'['` が深さ制限内（`over==0` かつ `depth < AW_MAX_DEPTH(12)`）、
- 親コンテナがオブジェクトで、その `role == AW_ROLE_PAYLOAD`、
- 親オブジェクトの直近キー `last_key == AW_KEY_APPROVALS`（キー文字列 `"approvals"` が、追跡対象として・長さ制限内（≤23字）で・エスケープなしで完了した）。

`AW_ROLE_PAYLOAD` が付くのは、`'{'` を読んだ瞬間に「親がルートオブジェクト（depth-1==0）で、その直近キーが `"payload"`」の場合だけ（L236–237）。

つまり parse failed は「行内に `payload.approvals` の配列が存在しない」のではなく、**「ルート → `"payload"`（オブジェクト）→ `"approvals"`（配列）という正確な経路が一度も完成しなかった」**ことと等価である。経路のどこが外れても同じ1行のログになり、現行の計装では外れた箇所を区別できない（これが今回の調査が必要になった理由そのもの）。

実機ログからの確定事項：

- `event approvals.snapshot` が出た → ルートのキー追跡・`expect_key` 機構・文字列捕捉はこの行で正常動作した。
- 直前の行（model_lock.updated／agent.status／task.status）も同ストリームで正常に読めた → 配信・フレーミング・チャンク境界の問題ではない。
- 行長は 16,424 bytes で 1MB ガード（L191）には遠く及ばない。

## 2. 実物形式について SDK から得られる手がかり（全量）

| 出典 | 内容 | 性格 |
|---|---|---|
| `components/muse_apps/muse_apps_chat.c` L44–51 | 行形式は `{"event": NAME, "payload": {...}, "seq": N, "type": "event"}`。opening snapshot は「17 KB or more」で、パーサは中身を見ずに素通しする | 上流の一次情報。payload の中身には触れていない |
| `tests/apps_vm_chat_harness.c` L141–158 | 約20KBの合成 snapshot：`payload.approvals` は**配列**、要素は `{id, text, status, detail}` | 上流テストのフィクスチャ。ただしこれは apps パーサの「素通し」検証用で、approvals の中身を読むコードの検証ではない。実物のキャプチャではない |
| `components/muse/muse_chat_session.cpp` L2116–2137 | `payload.approvals` が配列で要素に `"status"` がある前提の計数コード | **本プロジェクトが追加した DIAG パッチ**（コメント明記）。approval_watch と同じ仮定のコピーで、独立した証拠ではない |
| `components/muse/muse_chat_link.c` L54 | 購読行の上限 `ROW_MAX 12288`：snapshot は丸ごと捨てられる | 上流は小ボードで snapshot を読む設計をしていない傍証 |
| `sdk/linux/src/musegadget/link_client.py` L633–680 | 購読は汎用 `json.loads` で、`type=="event"` のみ通す。snapshot の構造知識なし | 構造の手がかりなし |
| `research/01-approval-feasibility-report.md` L25 | 「`payload.approvals[]`＝`{id, text, status:"pending"}`」と断定 | 出典は上記ハーネスのみ。今回の前提の出所は結局このフィクスチャ1件だった |

結論：**「approvals が配列」という仮定の根拠は、実物ではなくテスト用フィクスチャ1件のみ**だった。VM 側が形式の定義者であり（muse_apps_chat.c L44–46 のコメント）、SDK は実物の snapshot 構造を一切保証していない。

## 3. 仮説とホスト検証結果

検証方法：抽出した実スキャナに各仮説の入力を与え、全チャンク分割（全体／1 byte／7 bytes／1024 bytes）で挙動を確認した。対照群（合成形式・175件約20KB・キー順入替・`\u` エスケープ・要素内の深い入れ子）は全分割で `total/pending` が正しく出た。以下は全て parse failed を再現した：

| # | 仮説 | 再現 |
|---|---|---|
| H1 | `approvals` が配列ではなく **ID をキーとするオブジェクト（マップ）** | ✓ parse failed |
| H2 | 配列はあるがキー名が `"approvals"` ではない（items／pending 等） | ✓ parse failed |
| H3 | payload 内にもう1段ラッパ（`payload.snapshot.approvals` 等） | ✓ parse failed |
| H4 | payload を介さずルート直下に `approvals` | ✓ parse failed |
| H5 | `approvals` が状態別オブジェクト（`{"pending":[...],"resolved":[...]}`） | ✓ parse failed |
| H6 | payload が二重エンコードされた JSON 文字列 | ✓ parse failed |
| H7 | `approvals` が null／欠落し、サイズは他のフィールドが担う | ✓ parse failed |
| H8 | 配列までの入れ子が深さ12以上（ラッパ約10段） | ✓ parse failed |

副次的な所見（parse は成功するが件数がずれる系）：

- H10：要素の `status` が1段下のオブジェクト内にあると、parse は成功するが pending に数えられない。**parse failed の修正後も、pending の数え方が実物と合うかは別途検証が要る。**
- H11：要素が文字列だと total にのみ数えられる。

## 4. 最有力の原因

実物側の既知条件：フレーム 16,424 bytes／テスト時点の前提は「保留中の承認なし（pending=0 相当）」。pending のみを載せるなら行は小さくなるはずで、16.4KB は「履歴・解決済みを含む全件」か「状態を丸ごと写した構造」を示唆する。その前提で順位付けすると：

1. **H1／H5／H3 の系（`approvals` の値が配列ではなくオブジェクト）** — 最有力。スナップショット（状態の全量写し）は ID キーのマップや状態別グループで表すのが自然で、フィクスチャの配列形式とは独立にあり得る。3者はガジェット側からは現行計装で区別不能で、修正方針も同方向（後述）。
2. **H2（キー名違い）** — あり得る。計装で即判別できる。
3. H4（ルート直下） — 行形式の慣例（常に payload）に反するので低め。
4. H6（二重エンコード） — 他イベントの payload がオブジェクトとして扱われる上流コードと矛盾するので低い。
5. H7（approvals 欠落） — イベント名自体が approvals.snapshot で、サイズの出所が別というのは不自然。
6. H8（深さ超過） — ラッパ約10段が必要で非現実的。

スキャナ側のバグ（チャンク境界、エスケープ、深さカウンタの不整合等）は、対照群が全分割で正しく数えたことから、今回の原因としては否定できる。**原因はスキャナの不具合ではなく、スキャナに埋め込んだ形式仮定と実物の乖離**である。

## 5. diag8 に入れるべき計装と修正方針

### 計装（内容は出さない。構造のみ）

現行の「parse failed」1行では原因が1ビットしか得られない。次版では snapshot 行について、値・ID・本文を一切出さずに次の構造情報を出す：

1. ルート（深さ0）と payload（深さ1）の**キー名と、その値の型**（object／array／string／number／bool／null）を出現順に記録する。キー名はスキーマ情報であり内容ではない。
2. 深さ2までの各キーについて「見たか／値の型」を出す。特に：
   - `payload` キーがあったか、その値がオブジェクトだったか（H4／H6 の判別）
   - payload 直下のキー一覧と型（H1／H2／H3／H5／H7 の判別）
   - 深さ≤3で `"approvals"` というキーが現れた位置と値の型
3. 行の最大深さ、行末時点の depth／over、line_bytes（フレーミング健全性の確認）。
4. 深さ≤2のキーが「長すぎ／エスケープあり」で照合不能だった場合のフラグ（キー自体の dirty 判別用）。

これで1回の実機実行で H1–H8 のどれかを一意に特定できる。

### 修正方針（計装で形が確定してから）

- H1（マップ）の場合：`approvals` の値が `'{'` のときもコンテナとして数え、メンバー数を total、その直下オブジェクトの `status` で pending を数える（ELEMENT ロールの対象をマップ値にも広げる）。
- H5 の場合：`"pending"` 配列の要素数がそのまま pending 件数になる。total は各配列の合計。
- H2 の場合：実物のキー名を照合対象に追加する。
- いずれの場合も、B2–B4 の判定に必要なのは total／pending の**遷移**なので、確定した実物形式に絞った最小の対応でよい。汎用 JSON パーサ化はしない（メモリ制約と「内容を持たない」原則のため）。
- あわせて H10 の教訓として、pending の数え方（status のある深さ・値の表記）も計装結果で裏を取ってから実装する。

## 検証の再現方法

```sh
cd ~/workspace/PARATAP_MuseGadgetNotify/research
cc -std=c11 -Wall -Wextra -O1 -o /tmp/aw_scan_host_test aw_scan_host_test.c
/tmp/aw_scan_host_test   # 全13ケース "as-expected"、exit 0
```
