# 段階E調査：agent.status／task.status の一次情報（Muse 作業中インジケータ実装前調査）

調査日：2026-12-01。読み取り専用（コード変更・ビルドなし）。
目的：購読ストリーム（POST /chat/subscribe）の `agent.status`／`task.status` から「Muse が作業中か」を表示する機能の実装前に、SDK ソースと実機記録から一次情報を固める。

凡例：**確定**＝SDK ソースまたは実機ログに直接の根拠がある。**推測**＝根拠からの類推で、実機確認が要る。

---

## 1. SDK の状態導出ロジック（3実装が存在する）

同じ busy 導出が SDK 内に3実装あり、細部が食い違う。ガジェット（ESP32）で権威があるのは `muse_chat_session.cpp` だが、意味論の最も完全な記述は Linux 版 `muse_turn.py`。

### 1.1 ESP32：`muse_chat_session.cpp` の `agent_status()`（L1839–1855）

```cpp
/* True for Muse's status events, updating *busy when they say. */
static bool agent_status(const char *event, cJSON *payload, bool *busy)
{
    if (strcmp(event, "agent.status") && strcmp(event, "task.status")) return false;
    const char *code   = cJSON_GetStringValue(cJSON_GetObjectItem(payload, "activity_code"));
    const char *status = cJSON_GetStringValue(cJSON_GetObjectItem(payload, "status"));
    if (code) {
        *busy = code[0] && strcmp(code, "online") && strcmp(code, "idle");
    } else if (status) {
        *busy = status[0] && strcmp(status, "completed") && strcmp(status, "failed");
    }
    return true;
}
```

- 対象イベントは `agent.status` と `task.status` の2つ。**どちらのイベントでも payload の両フィールドを見る**（イベント名とフィールドの対応は固定されていない）。
- `activity_code` があればそれが優先：空でなく `"online"`・`"idle"` のどちらでもなければ busy。
- 無ければ `status`：空でなく `"completed"`・`"failed"` のどちらでもなければ busy。
- 両方無ければ busy は変更されない（関数は true を返す＝「status イベントだった」という事実だけが伝わる）。
- 利用箇所：ターン実行中は `s_turn.agent_busy` を更新し、変化時にコンソールへ `"busy":{"on":true/false}` を出す（L2171–2179）。ターン外（pending 中）は `s_pending.busy` を更新し、他リクエストの status を parent 照合で除外する（L1951–1964、§4参照）。ターン終了判定にも使う（L2453–2480：busy の間はターンを開いたままにする等）。

### 1.2 ESP32（apps 経路）：`muse_apps_chat.c` の `chat_apply()`（L843–850）

```c
static const char *const idle[]  = {"online", "idle", NULL};
static const char *const ended[] = {"completed", "failed", "cancelled", "canceled", "idle", "done", "error", NULL};
...
int busy = r->activity[0] ? !word_in(r->activity, idle)
           : r->status[0] ? !word_in(r->status, ended) : -1;
```

- 優先順位は 1.1 と同じ（activity_code → status）。両方無ければ -1＝状態変更なし。
- status の「終了」集合が 1.1 より広い：`completed, failed, cancelled, canceled, idle, done, error`。
- この実装は行単位の有界スキャナ（buffer しない）で、我々の approval_watch と同系統。実装モデルとして最も近い。

### 1.3 Linux：`muse_turn.py` の `_status()`（L383–433）と定数（L48–51）

```python
_ACTIVITY_CODES = frozenset(("working", "responding", "idle", "online", "thinking", "researching",
                             "planning", "listening", "speaking", "processing", "generating", "executing"))
_TERMINAL_TASK_STATUSES = frozenset(("completed", "failed", "errored", "cancelled", "canceled"))
_STATUS_EVENTS = ("agent.status", "task.status")
```

- `activity_code` の既知値（全量）：**working, responding, idle, online, thinking, researching, planning, listening, speaking, processing, generating, executing** の12種。未知の値は `"other"` として保持される（L419）。
- busy 規則（L418–424）：`activity_code` があれば `busy = 値が ""・"online"・"idle" でなく、かつ終端タスク状態（_TERMINAL_TASK_STATUSES）でもない`。`status` のみなら `busy = ""・"idle" でなく、かつ終端でない`。`task.status` で終端に達し、かつ実行中タスクが残っていなければ `busy = False` に確定させる（L425–428）。
- `agent.status` は `activity_text`（人間可読な進捗文）も運ぶ。`AgentStatus(activity_code, activity_text)` として「public progress」を表す（`sdk/linux/AGENTS.md` L490–492、muse_turn.py L71–78）。
- タスクは `task_id` 単位で実行中集合を管理する（L398–412）：複数タスクが並行し得て、1つの終端＝全体の終了ではない。

### 1.4 3実装の相違（実装時に効く差）

| 論点 | muse_chat_session.cpp | muse_apps_chat.c | muse_turn.py |
|---|---|---|---|
| status="idle" | **busy になる**（除外リストに無い） | 終了扱い | 非 busy |
| status="errored" | **busy のまま** | 終了扱いリストに無い（"error" のみ）→ busy | 終端 |
| status="cancelled"/"canceled" | **busy のまま** | 終了扱い | 終端 |
| status="done" | busy のまま | 終了扱い | 非終端（busy 扱い） |
| activity_code の未知値 | busy | busy | busy（"other" として保持） |
| task の複数並行 | 考慮なし（単一 busy） | 考慮なし | task_id 集合で管理 |

→ **共通核**は「activity_code 優先、online/idle が非 busy、それ以外は busy」「status は completed/failed が非 busy」。それ以外は実装依存。§5 の最小仕様では安全側（和集合）に寄せる。

---

## 2. agent.status と task.status の違い

**確定（コード・ドキュメント由来）**：

- **agent.status**＝エージェント（Muse）の活動状態。payload の中心は `activity_code`（＋任意で `activity_text`）。「いま何をしているか」を表し、Linux 版では AgentStatus＝"Muse's public status for this request"（muse_turn.py L71）。ターン（1リクエストへの応答作業）の開始〜終了に伴って変化する。
- **task.status**＝タスクのライフサイクル。payload の中心は `status`（`running` → 終端）と `task_id`。タスクは委任・バックグラウンド作業を含む作業単位で、1チャットに複数（root／sub）が並行し得る（`sdk/linux/tests/test_muse_turn.py` L197–202）。「そのリクエストのタスクが終わったか（task_finished）」の決定材料。
- ただし**導出側は両イベントをほぼ同列に扱う**：3実装とも、どちらのイベントでも activity_code と status の両方を見る。イベント名だけで意味を決め打ちしない方がよい。

**発生頻度・タイミングの手がかり**：

- SDK 内で唯一の完全なワイヤフィクスチャ（`sdk/esp32/tests/apps_vm_chat_harness.c` L160–176）では、1ターンの流れが `agent.status{activity_code:"working"}`（seq 2）→ メッセージ群 → `agent.status{activity_code:"idle"}`（seq 9）と、**ターンを挟んで対で届く**形になっている。
- ESP32 テスト（`sdk/esp32/tests/test_muse_chat_session.py` L470–477、L610–617）でも、agent.status は activity_code 単体、task.status は status＋reply_to_message_id の形で合成されている。
- 実機 diag3 では購読成立直後に `agent.status` と `task.status` が約4ms 間隔で連続して届いた（§3）。購読開始時点の現在状態の通知を含む可能性が高い（**推測**：サーバ側の送信条件は SDK に定義が無く、スナップショット的な初期送信かは未確認）。
- サーバが「状態変化のたびに push する」ことはコードの前提（全実装がイベント駆動で、ポーリングや再送要求の仕組みは無い）。変化が無い間の再送（キープアライブ的再送）があるかは **未確定**。

---

## 3. 段階B 実機記録（diag3）に残っているもの

出典：`build-log-stage-b.md` L193–207、`research/stage-b-snapshot-parse.md` L29。

```
I (374212) DIAG: subscribe live: HTTP 200
I (374215) DIAG: event model_lock.updated
I (374218) DIAG: event agent.status
I (374222) DIAG: event task.status
E (374243) link.noise_ctrl: WS frame too large: 16424
W (374244) DIAG: subscribe ended: -2 (a reply frame exceeded this board's buffers)
```

- **確定**：実機の購読ストリームに `agent.status` と `task.status` が実際に流れた（購読成立の約3〜10ms 後）。直後の approvals.snapshot（16,424 bytes）で切断されたため、観測はこの2件のみ。
- **記録に無いもの**：payload の中身（approval_watch の DIAG ログはイベント名のみを出す設計で、diag8 の構造ダンプも snapshot 行だけが対象だった）。activity_code／status の実値、session_id 等の有無、発生頻度はいずれも**実機未記録＝未確定**。
- なお `research/aw_scan_host_test.c` L199 にある `{"event":"agent.status","payload":{"state":"working"},...}` は段階B 当時の**ホスト検証用の合成フィクスチャで、実形式ではない**（実キーは `state` ではなく `activity_code`）。証拠として使わないこと。

---

## 4. 識別子とスコープ（どのチャットの活動か）★最重要

### 4.1 プロトコル上は識別子が存在する（確定）

- `session_id`：payload 内または行トップレベルに付き得る（`muse_turn.py` L314：`payload.get("session_id") or event.get("session_id")`）。Linux 版はこれでイベントをチャット別に振り分ける（L316、L330）。
- `reply_to_message_id`／`parent_message_id`：リクエスト（ユーザーメッセージ）への紐付け。ESP32 側の `parent_id()`（muse_chat_session.cpp L1597–1601）が読み、pending 中は「他リクエストの status」をこの照合で除外する（L1956–1959、コメント `/* another request's status */`）。
- `task_id`（task.status）、`message_id`。
- 購読自体もスコープ指定が可能：`POST /chat/subscribe` の body に `{"session_id": ...}` を入れるとそのチャットに絞れる。無指定は `{}`（`sdk/linux/src/musegadget/link_client.py` L641）。

### 4.2 しかし本ガジェットの購読は無スコープ＝アカウント全体（確定＋推測）

- 本ガジェットの approval_watch は body `"{}"` で購読している（`sdk/esp32/main/approval_watch.c` L19–25、L609–620）。SDK 本体の音声セッション側も body `"{}"`（muse_chat_session.cpp L945）。
- 同じ無スコープ購読で届く approvals.snapshot は、段階B の U2 実測で**アカウント全体**（他チャットの承認を含む）と確定している。
- status イベントも同一ストリーム・同一購読条件で届くため、**アカウント全体の活動として届くと考えるのが整合的**（Linux 版のコメント「Shared chats also carry statuses for other requests」＝共有チャットには他リクエストの status が混ざる、muse_turn.py L389–391 も同前提）。ただし status イベント自体のスコープは実機で直接は測っていない（**推測**、傍証は強い）。
- さらに、識別子が「実配信で常に付く」保証はない：§2 の唯一の完全フィクスチャでは agent.status の payload は `activity_code` のみで、session_id も parent も無い。ESP32 側の muse_chat_session は session_id を**一切読まない**（grep で確認：イベント処理に session_id の参照なし）ことも、識別子なしでも動く前提の傍証。

### 4.3 結論

- **チャット／セッションの区別は「プロトコルにはあるが、実配信で使えるかは未確定」**。現時点の実装は **アカウント全体の活動として扱う**のが安全側で、U2（snapshot がアカウント全体）とも整合する。
- チャット別に絞りたい場合は、どちらも実機確認が先：(a) 購読 body に session_id を入れる（どのチャットを指すかの設計と、サーバ挙動の確認が必要）、(b) payload の session_id を拾って照合する（実配信で付くことの確認が必要）。

---

## 5. 最小検出仕様（実装向け）

現行 approval_watch のストリーミングスキャナ（O(1) メモリ、行を溜めない）への拡張前提。

### 5.1 行の同定

- ルートキー `"event"` の値が `"agent.status"` または `"task.status"` の行。現行スキャナは `event` を既に捕捉済み（approval_watch.c L280–283、L358–359）で、そのまま使える。
- 行の形（フィクスチャ確定）：`{"event":"agent.status","payload":{...},"seq":N,"ts_ms":N,"type":"event"}`。`"type":"event"` の確認は任意（現行スキャナも type を捕捉している）。

### 5.2 拾うキーと値

- payload 直下（深さ1、親キーが `"payload"` のオブジェクト内）の `"activity_code"`（文字列）と `"status"`（文字列）の2キーだけを拾う。現行スキャナのキー照合 enum への追加＋payload ロール内での値文字列の捕捉で足りる。値の最大長は既知値の最長でも "researching"（11字）で、`AW_STR_CAP 24` に収まる。
- `activity_text` は表示に使いたい場合のみ任意で拾う（長さ不定なので捕捉は先頭数十字に切る前提）。

### 5.3 busy 判定規則（3実装の共通核＋安全側の和集合）

イベント名によらず、拾えたフィールドで判定する：

1. `activity_code` がある場合：
   busy ＝ 値が空でなく、`"online"`・`"idle"` のいずれでもない。
   （busy 側の既知値：working, responding, thinking, researching, planning, listening, speaking, processing, generating, executing。未知値も busy 側＝3実装共通。）
2. `activity_code` が無く `status` がある場合：
   busy ＝ 値が空でなく、終端集合に含まれない。
   終端集合（推奨・和集合）：`completed, failed, errored, cancelled, canceled, done, error, idle`
   （"idle" を終端側に入れるのは apps_chat／Python に倣う。muse_chat_session.cpp だけが例外で、これに寄せると status="idle" で busy が固まる。busy 側の代表値：`running`。）
3. 両方無い場合：状態を変更しない（apps_chat の -1 挙動）。
4. 注意：`task.status` の終端は「そのタスク1つの終了」で、全体の idle 確定ではない（複数タスク並行があり得る、§1.3）。最小実装では **agent.status の activity_code を主信号**とし、task.status は補助（終端だけで即オフにしない、または task_id 単位の管理まではしない割り切りを明記）と位置づけるのが安全。

### 5.4 フェイルセーフ（タイムアウト）

- サーバ側の再送・ハートビートは SDK から確認できない（未確定）。取りこぼしや切断で busy が固まらないよう、「最後に busy を示すイベントを受けてから一定時間（目安 60〜120 秒）新しい status イベントが無ければ idle に落とす」タイムアウトを併設する。SDK 自身のターン管理用ヒューリスティクス（SETTLE_US 3s、BUSY_HOLD_US 20s、PENDING_IDLE_US 10s、muse_chat_session.cpp L149–156）は表示用には短すぎるため流用しない。具体値は §5.5 の実機観測で決めるのがよい（設計判断）。

### 5.5 実装前に取る小診断（推奨）

diag8 で snapshot に使った構造ダンプ（キー名と値の型のみ、ID・本文は出さない）を agent.status／task.status 行にも有効化し、次を実機で取る：

1. 両イベントの payload の実キー一覧（`session_id`／`reply_to_message_id`／`task_id` の有無を含む）
2. `activity_code`／`status` の実値の種類（作業開始・終了・ツール実行等でどう変わるか）
3. 発生頻度とタイミング（メイン／サイド両チャットの活動に反応するか＝スコープの実測も兼ねる）

この結果が出るまで、チャット別の表示設計と §5.4 のタイムアウト値は確定しない。

---

## 出典一覧

- `sdk/esp32/components/muse/muse_chat_session.cpp`：agent_status() L1839–1855、parent_id() L1597–1601、pending_event L1947–1964、on_event のターン側処理 L2171–2179、購読開始（body "{}"）L945、タイミング定数 L149–156
- `sdk/esp32/components/muse_apps/muse_apps_chat.c`：chat_apply() L826–850（idle／ended 集合 L828–829）
- `sdk/linux/src/musegadget/muse_turn.py`：定数 L48–51、AgentStatus L71–78、session 振り分け L314–342、_status() L383–433
- `sdk/linux/src/musegadget/link_client.py`：subscribe_chat() L633–648（body の session_id 有無 L641）
- `sdk/linux/AGENTS.md` L475–512（Following one request）
- `sdk/esp32/tests/apps_vm_chat_harness.c` L160–176（ワイヤフィクスチャ）
- `sdk/esp32/tests/test_muse_chat_session.py` L467–477（agent.status 合成）、L610–617（task.status 合成）
- `sdk/linux/tests/test_muse_turn.py` L111–212（parent／session／複数タスクの振る舞い）
- `sdk/esp32/main/approval_watch.c`：購読と現行スキャナ L19–50、L129–131、L235–245、L280–283、L356–376、L609–620
- `build-log-stage-b.md` L193–207（diag3 実機ログ）、`research/stage-b-snapshot-parse.md` L29
- `research/stage-d-extension-candidates.md` §2.1・候補1（本調査の起点）
