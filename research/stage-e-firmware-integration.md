# 段階E調査：作業中インジケータのファームウェア統合ポイント

- 調査日：2026-12-01
- 担当：ファームウェア統合（読み取り専用。コード変更・ビルドなし）
- 対象ファイル：`sdk/esp32/main/approval_watch.c`（648行）、`approval_watch.h`、`led_status.c`（2053行）、`led_status.h`、`epaper_status.c`、`matrix_status.c`
- 前提資料：`research/stage-d-extension-candidates.md`（候補1）、`build-log-stage-b.md`（diag3・diag8・diag9）、`build-log-stage-c.md`（touchprobe／snooze1）、`docs/notification-policy.md`
- 表記：**確定**＝コード全量読みまたは実機記録で裏付けあり／**推測**＝根拠はあるが未検証／**提案**＝本調査の設計案

## 結論（先出し）

統合ポイントは4点とも既存の仕組みの延長で固定できる。新規のタスク・バッファ・ヒープ確保は不要。

1. **スキャナ**：`aw_line_done()` が `approvals.snapshot` 以外を捨てている場所（確定）。busy 拾得は「payload 直下のキー2つの文字列値を、既存の24文字捕捉機構で追加捕捉する」だけで済み、追加メモリは静的スキャナ構造体に約50〜60 bytes（.bss）のみ。セッションプール（48,160 bytes）には一切触らない。
2. **受け渡し**：`led_status_set_alert_count()` と同型のセッタ `led_status_set_agent_busy(bool)`（提案）を新設し、`s_mutex` ガード＋dirty フラグ＋LEDタスク消費という既存方式にそのまま乗せる。失効は「ストリーム終了時の明示クリア（approval_watch 側）」＋「LED 側の TTL（期限切れで自動消灯）」の二重化が要る。
3. **表示**：空き行 y11..20 は snooze1 で未使用（確定）で、touchprobe で非競合が実証済みの寸法（x0..211、pixel_font 1倍）をそのまま再利用できる。バナー帯（y282..305）とは物理的に別行なので、保留バナー／スヌーズ帯と優先順位の奪い合いは起きない。
4. **役割分担**：既存のバー／ドット／タイトル／アバターは「リンク（接続）状態」、バナー＋新行は「購読ストリーム由来のアカウント活動」という層分けが既に成立している。本ボードのプロファイルには SDK 本来の agent 活動表示（`muse_chat_session` 系）は含まれない（段階Bで確定）ため、二重表示は起きない。

---

## 1. approval_watch の現行スキャナと busy 拾得の追加点

### 1.1 現行構造（確定）

出典：`approval_watch.c` 全量読み。

- 受信はデーモンリクエストのコールバック `aw_on_frame()`（セッションタスク上で実行）→ `aw_scan_feed()` → バイト単位の状態機械 `aw_feed_byte()`。行バッファは持たず、1行が1MBを超えたらリセットするガード付き（`aw_feed_byte()` 冒頭）。
- スキャナ状態 `aw_scan_t` は単一の静的インスタンス `s_scan`（「the callback's alone」と明記）。O(1) メモリの内訳：
  - コンテナ階層 `lvl[AW_MAX_DEPTH=12]`（各レベルに role／last_key／label 等）
  - 文字列捕捉は先頭 `AW_STR_CAP-1`＝23文字まで（`str[]`）。長い／エスケープを含む文字列は `str_long`／`str_dirty` となり何にもマッチしない
  - 構造ダンプ用のキー記録 `st[AW_STRUCT_MAX=48]`（深さ0〜1のみ）
- イベント名の判定：ルート（深さ0）の `"event"` キーの値を `s->event[32]` に捕捉する（`aw_string_done()`）。`"event"` が無い行は `"type"` キーを同様に捕捉し、`aw_line_done()` で `event type=%s` とログするだけ。
- キーの分類は `aw_string_done()` のキー側分岐で一括して行われ、`AW_KEY_EVENT／TYPE／PAYLOAD／PENDING_APPR／RECENT_APPR` の列挙に振り分ける（対象レベルを問わない）。
- 配列の要素数カウントは、コンテナ開始時の role 付け（`aw_feed_byte()` の `{`／`[` 分岐：payload 直下の `pending_approvals[]` に `AW_ROLE_PENDING`、`recent_approvals[]` に `AW_ROLE_RECENT`）と `aw_value_begins()` の組み合わせ。

### 1.2 approvals.snapshot 以外が捨てられる箇所（確定）

行末処理 `aw_line_done()`：

```c
if (s->have_event) {
    ESP_LOGI("DIAG", "event %s", s->event);          // 全イベント名はログに出る
    if (!strcmp(s->event, "approvals.snapshot")) {
        ... led_status_set_alert_count((int)s->pending);   // 処理はこの分岐だけ
    }
} else if (s->have_type) {
    ESP_LOGI("DIAG", "event type=%s", s->type);      // type 系もログのみ
}
```

`agent.status`／`task.status` は実機ストリームに流れることが diag3 のログで確定している（`build-log-stage-b.md`：`DIAG: event agent.status`／`DIAG: event task.status`）が、上記の通り名前をログに出して破棄される。payload の中身は、snapshot 行の構造ダンプ対象（深さ0〜1のキー名と型のみ）ですら、この2イベントについては走らない（ダンプ呼び出しは snapshot 分岐内のみ）。

### 1.3 busy 拾得に必要な追加（提案、土台は確定）

想定する入力（並行中の SDK 調査で最終確定する前提）：イベント名 `agent.status`／`task.status`、payload 直下の短い文字列値2つ（stage-d レポートでは `activity_code`／`status` と特定済み。値の語彙と busy 導出規則は SDK 側調査に委ねる）。

追加は次の4点で、すべて既存機構のパラメータ追加に収まる：

1. **キー分類の追加**：`aw_string_done()` のキー振り分けに `AW_KEY_ACTIVITY_CODE` と `AW_KEY_STATUS` を追加する。キーは全レベルで分類される既存動作のため、追加コストは列挙と分岐のみ。
2. **値の捕捉**：`aw_string_done()` の値側分岐は現在、深さ0の `event`／`type` しか保存しない。ここに「深さ1 かつ、格納コンテナの role が `AW_ROLE_PAYLOAD`（ルート直下の `"payload"` オブジェクトに既存分岐が付ける role）のとき、`last_key` が上記2キーなら値を保存」を追加する。保存先は `aw_scan_t` に `char activity[AW_STR_CAP]`／`char status[AW_STR_CAP]` と `have_*` フラグ。
   - role による限定が必須の理由：`"status"` というキーは snapshot 行の `recent_approvals` 要素内にも現れる（diag8 でキー確定）。レベルと role で payload 直下に限定しないと、snapshot 行の途中でも誤って拾う。逆にこの限定により、status イベント行（payload の外に approvals 配列は無い）と snapshot 行は干渉しない。
   - 23文字を超える値・エスケープを含む値は既存仕様どおり「マッチなし」になる。想定する語彙（`online`／`idle`／`completed` 等）は十分短い（stage-d レポート記載の SDK コードより。最終確認は SDK 調査側）。
3. **行末での導出と通知**：`aw_line_done()` に `agent.status`／`task.status` 分岐を追加し、捕捉した2値から busy を導出（規則は SDK 調査の結果をそのまま写す）、前回送信値と変わったときだけセッタを呼ぶ（現行の snapshot 分岐が parse 成功時に毎回呼ぶのとは違い、status 行は頻度が高い可能性があるため変化時のみが安全。頻度そのものは未実測＝推測）。
   - あわせて DIAG ログに導出結果（と、enum 的な短い値2つ）を出すと、段階B以来の「まずログで観測」手順がそのまま使える。承認の ID・本文を出さない現行方針とは対象が異なる（活動コードは enum 的値）点は、実装時に明記すべき判断事項。
4. **`have_type` 系の扱い**：`event` キーを持たず `type` で来る行が status 系に存在するかは未確定（並行調査の対象）。現行スキャナは type も捕捉済みなので、必要なら行末分岐を `have_type` 側にも広げるだけで足りる。

### 1.4 メモリ予算への影響（確定＋計算）

- 追加は `aw_scan_t`（静的 .bss、単一インスタンス）に文字列2本（24×2）＋フラグ類で **約50〜60 bytes**。ヒープ確保はゼロ、行バッファリングなし、O(1) は不変。
- 段階Bで逼迫したのは Noise セッションのバッファプール（合計48,160 bytes を初回セッション時に確保・使い回し、`build-log-stage-b.md` diag7）とヒープ（セッション開始時点で 17,408 bytes ブロックは2本まで）。スキャナはこのプールの外（.bss）にあるため**無関係**。コールバックの実行時間も、文字列比較が数回増える程度で、105KB 行の走査コストに対して無視できる。
- スタックへの影響もなし（追加処理は既存の `aw_string_done()`／`aw_line_done()` 内で静的状態だけを使う。`aw_struct_dump()` の静的 768 bytes バッファのような新規の大きな局所変数は作らないこと）。

---

## 2. 状態の保持と表示への受け渡し

### 2.1 既存セッタ方式（確定）

`led_status_set_alert_count(int)`（`led_status.c`、ヘッダ `led_status.h` に「Any task」と明記）：

- `s_mutex` を取り、値が変わったときだけ `s_alert_count` を更新して `s_alert_dirty` を立てる。mutex 未生成（初期化前）は無言で戻る。
- 消費は LED タスク `led_task()` が毎ループ（接続中は `led_wait(200)` 周期）mutex 下で `s_alert_count`／`s_alert_dirty` を読み取り、`led_alert_step()` に渡す。描画状態（`s_banner_mode` 等）は LED タスク専有で、表示内容が変わったときだけ再描画する。
- 他バックエンドは `epaper_status.c`／`matrix_status.c` に no-op スタブがあり、ヘッダ共有でもリンクが通る。

スヌーズ状態（`s_snooze_until_us` 等）も同じ流儀：`s_mutex` ガード、期限は `esp_timer_get_time()` の絶対時刻で保持し、LED タスク側の step 関数が毎ループ失効判定する（`led_alert_step()`）。

### 2.2 新 API の設計（提案）

```c
// led_status.h に追加。approval_watch が agent.status/task.status から
// 導出した「Muse が作業中か」。Any task（set_alert_count と同じ）。
void led_status_set_agent_busy(bool busy);
```

- 実装は `led_status.c` に `s_agent_busy`（bool）＋`s_agent_busy_dirty` を `s_alert_count` と並べて置き、セッタは「変化時のみ dirty を立てる」まで set_alert_count の写しにする。
- 保持は busy フラグ単体では足りず、**最終更新時刻（`esp_timer` の絶対時刻）を対で保持**する。LED タスク側の step 関数（`led_alert_step()` の隣に置く新関数、仮称 `led_busy_step()`）が毎ループ「dirty の消費」と「TTL 失効」を合わせて評価し、描画済み状態と変わるときだけ再描画する（バナーの `s_banner_mode` 追跡と同じ方式）。
- TTL の必然性：status イベントは「変化の通知」であって定期送信が保証されない（頻度・最終イベントの有無は未実測＝推測）。ストリームが生きていても busy のまま固まる経路（最終 idle イベントの取りこぼし、VM 側の異常終了）を、LED 側の期限で必ず畳めるようにする。TTL の具体値（数十秒〜数分）は、まず DIAG ログでイベント間隔を実測してから決めるのが順序として正しい。
- 三値化の要否：表示上は「作業中／それ以外」の二値で足りるため、内部も bool＋TTL で十分。「未受信」と「idle 受信済み」を表示で区別する必要が出たら、その時点で enum 化する（今は不要という判断を明記）。

### 2.3 切断・再接続時の失効条件（提案、土台は確定）

現行の購読ライフサイクル（確定、`approval_watch.c`）：コールバック `aw_on_frame()` は generation（`s_gen`）で旧ストリームの遅延コールバックを破棄する。ストリーム終了は `status < 0` または `end` で検知し `s_stream_done` を立てる。watch タスク `aw_task()` は終了後5秒（`AW_REOPEN_MS`）で再接続し、開けない間は10秒（`AW_OPEN_RETRY_MS`）間隔で再試行する。再接続のたびに opening snapshot が届くため、保留件数は再接続で必ず真値に戻る——が、**busy にはそのような自己回復イベントが保証されない**。よって失効は明示的に設計する：

| トリガ | 場所（既存コード上の位置） | 動作 |
|---|---|---|
| ストリーム終了（`status < 0`／`end`） | `aw_on_frame()` の終了分岐 | `led_status_set_agent_busy(false)` を送る |
| ストリーム拒否（HTTP 200 以外） | `aw_on_frame()` の `status > 0` 分岐 | 同上（この時点で旧 busy は無効） |
| 新ストリーム開始（HTTP 200） | 同上 | 同上（最初の status イベントが来るまで busy でない、が正） |
| busy のまま TTL 経過 | LED タスクの step 関数 | 表示を自動で落とす（approval_watch が死んでも残らない） |
| 世代遅れのコールバック | 既存の generation ガード | 既存どおり破棄されるため、旧ストリームの status 行がクリア後に busy を復活させることはない |

注意点（確定）：保留件数には同等のクリア処理が現行コードに**無い**（再接続時の opening snapshot が必ず届くため不要だった）。busy 側はこの前例を真似ず、上表の明示クリアを入れるのが本設計の要点。

スレッド安全性（確定）：セッタの呼び出し元はセッションタスク（コールバック内）、消費は LED タスクで、set_alert_count と全く同じ組み合わせ。`s_mutex` は両者で既に共有済み。新規ロックは不要。

---

## 3. 表示側：空き行 y11..20 の再利用

### 3.1 幾何の確定事項

このボード（esp32-2432s024、240×320）の現行レイアウト（`led_status.c` の定数と `build-log-stage-c.md` の実測整理より確定）：

| 要素 | 領域 | 備考 |
|---|---|---|
| 上部バー | y0..9（`LCD_BAR_ROWS=10`）、下部バー y310..319 | 状態色。接続時は消えてドットに替わる |
| 接続ドット | x218..233、y6..21（`LCD_DOT_SIZE=16`、`LCD_DOT_MARGIN=6`） | 右上 |
| **空き行** | **y11..20（10行）** | タイトルとの非重なりは `_Static_assert(LCD_TITLE_Y >= LCD_BAR_ROWS && ...)` の保護圏内 |
| タイトル | y22..37（`LCD_TITLE_Y`、16行） | エージェント名、pixel_font 最大2倍 |
| アニメーション | y42..277 | |
| バナー帯 | y282..305（`LCD_ALERT_Y=282`、`LCD_ALERT_H=24`） | PENDING／SNOOZED |
| 下部バー | y310..319 | |

touchprobe 診断版はこの空き行を **x0..211**（ドットの x218.. を回避）、pixel_font 1倍（8px高＋余白で10行に収まる）・左寄せで使い、既存要素のどれとも重ならないことを static_assert と実機写真で確認済み（`build-log-stage-c.md` touchprobe 節）。snooze1 ではその描画コードは除去されており、行は未使用に戻っている（確定：現行 `led_status.c` に当該領域への描画はない）。

### 3.2 描画方式（提案）

- 描画関数は touchprobe の前例＋タイトル／バナーの流儀で新設（仮称 `led_hw_draw_busy_line(bool)`）：`s_bar_buf` をストライプ転送に使い、`s_lcd_lock` 下で描き、`s_image_mode` 中はスキップする。画像表示から戻る経路 `led_status_show_animation()` は現在 title と alert を re-dirty しているので、busy 行も同じ場所で re-dirty する（1行追加）。
- 再描画の追跡はバナーと同じ「描画済み状態を持ち、変わったときだけ描く」方式。点滅やドットアニメーションを入れる場合は LED ループ周期（約200ms）で状態が変わるため毎回再描画になるが、転送量は 212×10 px のストライプで、タイトル（全幅×16行）より小さい。実測上の問題は touchprobe でも出ていない。

### 3.3 表示形態の候補と比較

| 形態 | 内容 | 長所 | 短所 |
|---|---|---|---|
| A. テキスト `WORKING` | pixel_font 1倍・左寄せ（touchprobe と同寸法） | 意味が一目で伝わる。前例の寸法・色（白／黒、必要なら緑）がそのまま使える | 静止表示だと「固まっている」ようにも見える |
| B. テキスト＋アニメーション | `WORKING` の後にドットが増減（`WORKING.`／`..`／`...`）など | 生きていることが分かる。LED ループで安価に実装可能 | 再描画が周期的になる（上記の通り転送量は小さい） |
| C. ドットのみ | 行の左端に小ドット／四角を点灯・点滅 | 最も控えめ。タイトル行の視認性を邪魔しない | 意味の学習が必要。右上の接続ドットと混同しやすい位置関係（こちらは左端・別行なので区別は可能） |
| D. バー色の流用 | 上部バーの色を busy で変える | 新規描画ゼロ | **非推奨**：バーはリンク状態色の専用領域（§4）。接続状態の意味を壊す |

推奨は A または B（提案）。色は touchprobe の教訓どおり、このパネルの BGR 入れ替わりの影響を受けない白／緑／黒系に限る。

### 3.4 保留バナー・スヌーズ帯との優先順位

- 物理的には別行（y11..20 と y282..305）なので**競合しない**（確定）。バナーの表示・消去、スヌーズの開始・終了は busy 行に触らないし、逆もない。優先順位の設計は不要で、両者は独立に表示できる。
- 意味の上での整理（提案）：スヌーズは「承認バナーを静かにする」操作であり（`docs/notification-policy.md`）、busy 表示は承認通知ではないため、スヌーズ中も busy 行はそのまま出すのがポリシーと矛盾しない。保留があって Muse も作業中、という状態は実際にあり得る（他チャットの作業など）ため、どちらかを隠す理由はない。
- 将来の競合相手は同じ空き行を狙う別候補（保留経過時間・時計表示など、stage-d 候補2・4・5）。今回の実装では行の左側に `WORKING` を置く前提で、右側（x212 まで、ドット下は除く）の空きを残すと、後から併記しやすい。

---

## 4. 既存の状態表示との関係（二重表示の有無）

### 4.1 既存表示が担っているもの（確定）

このボードの表示は `led_status.c` のステータスバックエンドで、`led_status_set_state(led_state_t)` が駆動するリンク状態機械（BOOT／BLE 広告／Wi-Fi 接続中／WS 接続＝緑ドット／切断＝黄点滅／エラー＝赤点滅 等）がバー・ドットを、`led_status_set_title()` がエージェント名を担う。呼び出し元はリンク／アプリ側（`app.c` 等）で、**いずれも「ガジェットと Muse の接続がどうなっているか」**の表示。アニメーション（アバター）はこのバックエンドでは常時再生の装飾で、エージェントの活動状態とは連動していない。

### 4.2 SDK 本来の agent 活動表示はこのプロファイルに無い（確定）

SDK のフル UI 実装には、音声／チャットセッション（`muse_chat_session.cpp` の `agent_status()` 等）からアバターの表情（THINKING／WORKING 等）を変える本来の活動表示がある。しかし段階Bの調査で確定したとおり、本ボードのプロファイルでは `muse_chat_session` は使えない（MUSE_HATCH／音声系有効時のみで PSRAM 必須、本ボードは PSRAM なし）。現行ツリーでも `main/` 内で `activity_code`／`agent_status` を参照するのは購読側ではなく、作業中を画面に出す既存経路は存在しない（`grep` で確認：`main/` の `agent_status` 参照はゼロ）。したがって本機能は既存表示の置き換えでも重複でもなく、**このボードで初めての活動表示**になる。

### 4.3 役割分担の付け方（提案）

| 層 | 担う情報 | 駆動元 | 表示先 |
|---|---|---|---|
| リンク層（既存） | 接続・ペアリング・セッションの健全性 | `app.c`／リンク側 → `led_status_set_state()`／`set_title()` | 上下バー、接続ドット、タイトル、アバター |
| 購読層（段階B〜Cで追加） | アカウント側の Muse の活動：承認待ち・作業中 | `approval_watch` → `led_status_set_alert_count()`／`set_agent_busy()`（新設） | バナー帯（y282..305）、空き行（y11..20） |

運用ルールとして明記すべきこと：

- 購読層はリンク層の表示（バー色・ドット・タイトル）に触らない。逆も同じ。この分離は現行コードでも既に守られている（approval_watch が触るのは set_alert_count のみ）。
- 「接続が切れたら busy も無効」という依存だけは層をまたぐが、これは §2.3 のとおり購読自身のライフサイクル（ストリーム終了検知）で処理でき、リンク層の状態を購読層が読む必要はない。
- フル UI ボード（muse_chat_session が動く機種）では本来の活動表示と二重になるため、新セッタの実体はこのステータスバックエンド側にだけ置き、他バックエンド（epaper／matrix／Muse UI）は set_alert_count と同じく no-op にするのが既存の型に合う。

---

## 5. 未確定事項と、実装前に潰すべき順序

1. **busy 導出規則の最終形**（並行中の SDK 調査に依存）：使うフィールド名・値の語彙・`agent.status` と `task.status` の優先関係・「type」キーで来る行の有無。スキャナ側の追加点（§1.3）はこの結果がどう転んでも形が変わらないことを確認済み。
2. **イベントの頻度と最終イベントの有無**（未実測）：現行ファームでも DIAG ログに全イベント名が出ているため、日常使用のログ観測だけで頻度の当たりが付く。TTL 値と「変化時のみセッタを呼ぶ」設計の要否はこの観測で確定できる。実装の初版に §1.3 の DIAG 追加（導出結果ログ）を入れることが前提。
3. **busy の意味論**（設計判断）：ストリームには他チャット／他リクエストの status も混ざる（stage-d レポートで指摘済み）。机上ガジェットでは「アカウントのいずれかで Muse が作業中」という合算解釈が自然だが、これは製品判断として明記して決める事項であり、技術的なブロッカーではない。
4. 表示形態 A／B の選択と、空き行の将来分（経過時間・時計との併記）は表示設計として実装時に確定する。

（本レポートは調査のみ。コード変更・ビルドは行っていない。）
