# 段階B ビルドログ（診断版ファームウェア）

- 日付：2026-11-30
- 目的：approvals.snapshot の配信実測（設計メモ docs/design.md §2、検証 B1〜B4）用に、イベント受信を可視化する診断ログ入りファームウェアを作る。
- プロファイル：esp32-2432s024（段階Aで整備した正式プロファイル、バックライトGPIO27）

## on_event の構造確認（実装前の実態把握）

- 購読ストリーム（K_SUB, `POST /chat/subscribe`）の NDJSON 行は `feed_lines()` が1行ずつ `cJSON_ParseWithLength` でパースし、`on_event(cJSON *line)` に渡す。パース失敗時は従来は無言で捨てられていた。
- 行の形式（テストハーネス `esp32/tests/apps_vm_chat_harness.c` の snapshot_line() で確認）：
  `{"event":"approvals.snapshot","payload":{"approvals":[{"id":...,"text":...,"status":"pending",...}]},"seq":N,"ts_ms":N,"type":"event"}`
  → 設計メモの想定どおり、`type=="event"` の行の `event` フィールドがイベント名、`payload.approvals[]` の各要素が `status` を持つ。
- `on_event` は冒頭で `type != "event"` の行（購読 ack）を早期 return し、その後 `seq` による重複排除を行う。診断ログは「届いたこと」自体を測るため、重複排除より前に置いた。
- **このボード特有の注意（実測時に効く）**：行バッファは初期 16KB（NDJSON_LINE_MAX、内部RAMへフォールバック確保）で、拡張は `heap_caps_realloc(..., MALLOC_CAP_SPIRAM)` のみ。**PSRAM のない 2432S024 では 16KB を超える行は拡張できず overflow として捨てられる**（既存の `skipped a line over %u bytes` 警告が出る）。承認0〜少数件の snapshot は 16KB に収まる見込みだが、大きい snapshot は on_event に届かない可能性があるため、overflow 側にも DIAG ログを足して「届いたが大きすぎて落ちた」を区別できるようにした。

## 変更内容（git diff 要約）

対象ファイルは `sdk/esp32/components/muse/muse_chat_session.cpp` のみ（+31行、削除なし）。診断ログ以外の動作変更なし。

1. `on_event` 冒頭：
   - `type != "event"` の行（購読 ack）で `DIAG event type=<type>` を1行出してから従来どおり return。
   - イベント行では seq 重複排除の前に `DIAG event <イベント名>` を1行出す。
   - `event == "approvals.snapshot"` の場合は追加で `payload.approvals` を走査し、`DIAG approvals.snapshot total=<要素数> pending=<status=="pending" の件数>` を出す。配列が無い／配列でない場合は `DIAG approvals.snapshot parse failed` を1行。
   - **承認の id・text・その他のペイロード内容は一切ログに出していない**（出すのはイベント名と件数のみ）。
2. `feed_lines`：
   - overflow で行を捨てる分岐に `DIAG event line dropped (overflow, over <cap> bytes)` を追加（上記の 16KB 問題の切り分け用）。
   - `cJSON_ParseWithLength` 失敗時に `DIAG json parse failed (<len> bytes)` を1行追加。

## ビルド結果

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。`muse-gadget.bin binary size 0x191000 bytes`、アプリパーティション 0x3e0000 に対して 60% 空き。
- ビルド末尾の「No SDK token」警告は段階Aと同様の想定内（トークンは実機へ投入済みのものを使う。NVS は再書き込みで消えない）。
- 成果物：`firmware/stage-b-diag/muse-gadget.bin`（1,642,496 bytes、md5 `55c8411f9e2609f0a826d4106676a507`、署名済み）
- フラッシュはしていない（実機書き込みは本人の作業）。

## 実測時のログの読み方（B1〜B4）

- シリアルログでタグ `DIAG` を拾う。
- `DIAG event approvals.snapshot` ＋ `DIAG approvals.snapshot total=N pending=M` が出れば、snapshot が on_event まで届いて件数まで読めた。
- `DIAG event line dropped (overflow, ...)` が承認発生のタイミングで出た場合は、「snapshot は届いたが 16KB 超で落ちた」が実測結果になる（その場合は行バッファ拡張の要否が次の論点）。
- どちらの行も出なければ、そのタイミングでは snapshot 自体が配信されていない（U1 の判定材料）。

## 再ビルド未反映の原因特定（2026-11-30 追記）

検証の結果、**firmware/stage-b-diag/muse-gadget.bin には診断コードが含まれていない**（strings で "DIAG" が0件、md5 は正式プロファイル版と同一 `55c8411f9e2609f0a826d4106676a507`）。この bin を「診断版」として書き込んではいけない。

### 原因：編集したファイルがこのプロファイルのビルド対象外だった（ビルド不具合ではない）

証拠（複数で相互に裏付け）：
1. `components/muse/CMakeLists.txt` で `muse_chat_session.cpp` が SRCS に入るのは `CONFIG_MUSE_HATCH` 時（106行目付近）と `CONFIG_HOMEHUB_VOICE` 時（349行目付近）のみ。esp32-2432s024 の生成 sdkconfig はどちらも有効化していない。
2. このビルドでは `components/muse` コンポーネント自体が何も生成していない：`build-esp32-2432s024/esp-idf/muse/` にはオブジェクトも `libmuse.a` も存在しない。最終リンク行（`CMakeFiles/muse-gadget.elf.dir/link.txt`）にも `libmuse.a`／`libmuse_apps.a` は無く、SDK側でリンクされているのは `libmain.a`（main/）と muse_restart／muse_vstream／muse_image_id のみ。
3. bin 内に `/chat/subscribe` の文字列自体が存在しない。つまりこのガジェットファームウェア（ステータスバックエンド構成）はチャット購読を一切開かない。購読の実装3系統（muse_chat_session.cpp、muse_chat_link.c、muse_apps_chat.c）はすべてこのプロファイルでは不在（muse_apps は `CONFIG_MUSE_APPS_WAMR="n"` で無効）。
4. board.sh はボード別ビルドディレクトリで idf.py を exec するだけの薄いラッパで、異常はない。規定コマンドで再ビルドしても完全なノーオペレーション（11秒、bin のタイムスタンプ・md5 とも不変）だった。増分ビルドは正しく動作しており、キャッシュ起因ではない。なおソースの mtime（11:32）は bin（11:28）より新しく、前回の「ビルド成功」記録時点でも変更は取り込まれていなかったが、上記1〜3によりフルリビルドでも結果は変わらない（リンク行が決定的な証拠）。

### 影響と次の判断（親側で要決定）
- 段階Bの前提（ガジェットの購読ストリームに approvals.snapshot が流れる）は、このプロファイルのファームウェアには当てはまらない可能性が高い。状態表示は main/ 側のリンクプロトコル（vm_api.c／muse_glue.c／mg_glue.c、assistant_state は mg_glue.c と voice.c が処理）で届いている。
- 診断ログを入れるなら対象は main/ 側の受信経路が候補になるが、「そもそも snapshot がこのファームウェアに届く経路があるか」から再確認が必要。
- muse_chat_session.cpp への DIAG 変更自体は MUSE_HATCH 系ファームウェアでは有効なはずで、削除はしていない（git diff に残存）。

## 経路7の実装：main/ 側に購読クライアントを新規実装（2026-11-30 追記）

本人の決定「購読クライアントを新規実装して段階Bを進める」を受け、research/stage-b-path-survey.md の経路7を実装した。**この版が現在の段階B診断版**であり、上記の muse_chat_session.cpp 版（ビルド対象外）は置き換えられた。

### 一次確認の結果（実装前に確認したこと）

- **デーモンリクエスト API**（main/noise_control.h の `noise_ctrl_req_open/send/cancel`、noise_control.cpp:1176-1540）：コールバックはセッションタスク上で走る。status は応答ヘッドで HTTP コード（先頭ボディ付き）、後続チャンクで 0、終了は end フラグか負値（-1 リセット／セッション終了、-2 `NOISE_CTRL_REQ_TOO_LARGE`、-3 `NOISE_CTRL_REQ_NO_SESSION`）。同時リクエストは最大3本。同時に張れる常設ストリームとして使う場合の**アイドルタイムアウトは機構側に無い**。Wi-Fi ガジェットの制御セッションは常時オープン（アイドルクローズは BLE 中継セッションのみ）。
- **残る制約（実測で切り分ける）**：応答の各フレームがセッションの受信バッファ（このボードは 17KB）に収まらないとセッションごと終了し、リクエストは -2 で終わる。snapshot 行自体は 17KB 以上になり得るが、デーモンがボディをどの粒度のフレームで送るかは一次情報に無く、**常設購読をターン外で受理するか**とあわせて実測対象。-2 が出ればログの理由文字列で判別できる。
- **ワイヤ形式**（muse_chat_link.c:512-530, 884-885 と muse_chat_session.cpp:812-813, 945 で一致を確認）：`POST /chat/subscribe`、ヘッダ `x-request-id: muse-<乱数16進8桁>-<同>`、`x-app-id: hatch-web`、`Content-Type: application/json`、`Accept: application/x-ndjson`。open は end_body=false、直後に body `"{}"` を send（end_body=true、wait 200ms）。これをそのままコピーした。
- **行形式**（tests/apps_vm_chat_harness.c の snapshot_line()）：`{"event":"approvals.snapshot","payload":{"approvals":[{"id":...,"text":"run \"rm\" {x} [y]","status":"pending","detail":{...nested...}},...]},"seq":N,"ts_ms":N,"type":"event"}`。キー順は行により不同（payload が event より前の行もある）。承認要素の中には text／status と同名のキーがネストした深さにも現れる。

### 実装内容

新規ファイル `sdk/esp32/main/approval_watch.c` / `approval_watch.h`（追加のみ。既存ファイルの変更は `main/CMakeLists.txt` への SRCS 追加と、`main/app.c` の include 1行＋ `noise_ctrl_init()` 直後（mg_face_start の隣）への `approval_watch_start()` 呼び出しだけ）。

- **起動と再接続**：専用タスク `approval_watch`（スタック4096、優先度4。app.c の他タスクと同じ）が、セッションが使えるようになるまで open を 10 秒間隔でリトライし（失敗ログは初回と6回ごと）、開けたら `"{}"` を送って常設購読にする。ストリームが終わったら 5 秒後に再接続する（再接続のたびに opening snapshot が来れば、それ自体が U1 の実測データになる）。世代番号で古いストリームのコールバックを無効化（session_image.c のパターン）。`CONFIG_HOMEHUB_DAEMON_REQUESTS` が無効な構成ではヘッダ側で空関数になる。
- **ストリーミングスキャナ**：行を一切バッファしない O(1) メモリのステートマシン。文字列のエスケープを追跡し、コンテナの深さごとに「直前のキー」と役割（payload／approvals 配列／配列要素）を保持する。数えるのは approvals 配列の直接の要素数（total）と、その要素の**直接の** `"status":"pending"`（pending）だけ。要素内のネストしたオブジェクトや、text 文字列の中の `"status":"pending"` の出現は数えない。承認の id・text は保持もログもしない。
- **診断ログ（タグ DIAG）**：`subscribe opening: POST /chat/subscribe`／`subscribe live: HTTP 200`／`subscribe refused: HTTP <code>`／`subscribe ended: <status> (<理由>)`（理由は -2=フレーム過大、-3=セッションなし、その他=リセット／セッション終了）／`subscribe ended: the daemon closed the stream`／`subscribe reopening in 5 s`／`event <イベント名>`／`approvals.snapshot total=<N> pending=<M>`／配列が読めない場合は `approvals.snapshot parse failed`／非イベント行は `event type=<type>`（従来の DIAG 形式と同一）。

### スキャナのホスト検証（ビルド前）

approval_watch.c をスタブヘッダでホストコンパイルし、ハーネスと同じ生成法の snapshot 行（20,105 バイト、要素175件、全件 pending、ネストした detail とエスケープ・括弧入りの text を含む）をチャンクサイズ 1／7／1000／12288／一括で流して検証した。全チャンクサイズで `total=175 pending=175` が一致。その他の確認：resolved と pending の混在＋text 内に `"status":"pending"` を含む行で `total=2 pending=1`、空配列で `total=0 pending=0`、payload が先行する行でもイベント名を正しく取得、ack 行は `event type=ack`。

### ビルド・検証結果

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。`muse-gadget.bin binary size 0x191000 bytes`、アプリパーティション 0x3e0000 に対して 60% 空き。「No SDK token」警告は従来どおり想定内。
- 混入確認：ビルドツリーに `approval_watch.c.obj` が生成され、`libmain.a` と最終 bin の両方に購読まわりの文字列があることを strings で確認した：`approvals.snapshot total=%u pending=%u`、`approvals.snapshot parse failed`、`subscribe opening: POST /chat/subscribe`、`subscribe live: HTTP 200`、`subscribe refused: HTTP %d`、`subscribe ended: %d (%s)`、`/chat/subscribe`（2件）、`application/x-ndjson`、`approval_watch`。注：`"DIAG approvals.snapshot"` は連続文字列としては存在しない（ESP_LOG のタグ `"DIAG"` と書式文字列は別々に格納されるためで、従来パッチ版でも同じ）。タグ文字列 `DIAG` 自体は bin 内に存在する。
- 成果物：`firmware/stage-b-diag/muse-gadget.bin` を本版で上書き（1,642,496 bytes、md5 `e9025852187312e9aa829e3716539f4a`、署名済み）。段階A正式プロファイル版（md5 `55c8411f...`）とは異なることを確認済み。
- フラッシュはしていない（実機書き込みは本人の作業）。

### 実測時のログの読み方（B1〜B4、経路7版）

- 起動後 `subscribe opening` → `subscribe live: HTTP 200` が出れば、ターン外の常設購読がデーモンに受理された（経路7の成立条件2がクリア）。
- `subscribe refused: HTTP <code>` や `subscribe ended: -2 (...)` が繰り返される場合は、そのコード／理由が「受理されない」の実測結果になる。
- 購読が生きている間に `event approvals.snapshot` ＋ `approvals.snapshot total=N pending=M` が出れば B1（承認ゼロで pending=0）を確認できる。承認の発生・解決のたびに新しい snapshot 行が届けば U1 は「再送あり」、届かなければ再接続（5秒後）の opening snapshot で件数が変わるかを見る。
- 他チャット（メイン／サイド）の承認が pending 件数に反映されれば U2 は「含まれる」。

---

## 追記（2026-11-30）：実機で制御セッションが確立できない不具合の修正

### 症状（実機ログ）

診断版（md5 `e9025852...`）を実機に書き込んだところ、制御セッションが確立せず再接続ループになった：

```
I (...) link.noise_ctrl: WebSocket upgraded to /v1/noise
E (...) link.noise_ctrl: session buffer alloc failed
I (...) link.noise_ctrl: reconnect in 4000 ms (last session 232 ms)
```

（TLS 接続と WebSocket アップグレードまでは成功。`session buffer alloc failed` で毎回落ち、バックオフを伸ばしながら再接続を繰り返した。）

### 原因

`sdk/esp32/main/noise_control.cpp` の `SMALL_CONTROL_SESSION` の条件（145-146行）が `CONFIG_HOMEHUB_LED_BACKEND_CYD_ILI9341` のみで、新バックエンド `CONFIG_HOMEHUB_LED_BACKEND_ESP32_2432S024_ILI9341` が含まれていなかった。そのため通常サイズのセッションバッファ一式が確保され、このボードの内部RAMに収まらず alloc に失敗していた。段階Aの状態表示は制御セッションなしでも描画できるため、段階Aでは顕在化しなかった。

### 修正

- `sdk/esp32/main/noise_control.cpp`：当該 #if 条件に `|| CONFIG_HOMEHUB_LED_BACKEND_ESP32_2432S024_ILI9341` を追加し、CYD と同じ小バッファ構成にした（修正はこの1箇所のみ）。
- あわせて esp32/ 全体で `HOMEHUB_LED_BACKEND_CYD_ILI9341` の参照を全量確認した結果、追加対応が要る箇所は他になかった：
  - `main/CMakeLists.txt:174`：新バックエンドを含む条件で対応済み。
  - `main/Kconfig.projbuild`：637行は CYD 自身の config 定義。`HOMEHUB_DISPLAY` の default（737-738行）は新バックエンド分も対応済み。
  - `main/led_status.c`：新バックエンドを含む条件で対応済み（735行・1752行は継続行側に新バックエンドあり。173行は CYD 専用のパネル定数ブロックで、024 側は別扱い。表示は段階Aで実機確認済み）。
  - `devices/sdkconfig.esp32-2432s028` の選択行は 028 ボード自身のもので変更対象外。`tests/` 配下のホストテスト内の CYD 参照はファームウェアのビルド条件ではないため未変更。

### 再ビルド・検証結果

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。`muse-gadget.bin binary size 0x191000 bytes`、パーティション 60% 空き。「No SDK token」警告は想定内。ビルド側 sdkconfig に `CONFIG_HOMEHUB_LED_BACKEND_ESP32_2432S024_ILI9341=y` があることを確認済み。
- 混入確認：strings で `approvals.snapshot total=%u pending=%u`、`subscribe opening: POST /chat/subscribe`、`/chat/subscribe` が新 bin にあることを確認。
- 成果物：`firmware/stage-b-diag/muse-gadget.bin` を本版で上書き（1,642,496 bytes、md5 `0be4723d7bb63ce86c496730a1acfb79`、署名済み）。従来の診断版（md5 `e9025852...`）とは異なることを確認済み。
- フラッシュはしていない（実機書き込みは本人の作業）。実機でのセッション確立の確認は本人の再書き込み待ち。

## 計装版（diag2）：どのバッファが失敗するか特定する

### 背景

修正版（md5 `0be4723d...`）でも実機で `link.noise_ctrl: session buffer alloc failed` が毎回発生し、制御セッションが確立しなかった。SMALL_CONTROL_SESSION の条件修正は生成 sdkconfig.h で確認済み。ハートビートでは internal free 126K／largest 64K あるのに失敗するため、どのバッファが・どのヒープ状態で失敗するかを切り分ける計装版を作った。

### 計装内容（sdk/esp32/main/noise_control.cpp、run_session のバッファ確保箇所）

- 確保ブロック直前に1行追加：`session bufs: ws=<WS_HEADROOM+WS_BUF_SIZE> rx=<WS_RX_BUF_SIZE> svc=<OUT_SVC_SCRATCH> env=<OUT_ENV_SCRATCH> frame=<SVC_FRAME_SCRATCH> free_int/largest_int/free_8bit/largest_8bit`（heap_caps_get_free_size / heap_caps_get_largest_free_block、MALLOC_CAP_INTERNAL と MALLOC_CAP_8BIT）。
- あわせて `session sizeof: ClientSession=<sizeof(ClientSession)>` を出力（ClientSession は同スコープで使用されており型として見えるため追加できた）。
- 6つの確保（ws / rx / svc / env / tf / sr）それぞれに、失敗時のみ `session buf FAILED: <名前> size=<要求サイズ>` を出す行を追加。既存の総括行 `session buffer alloc failed` はそのまま残した。
- 計装以外の動作変更なし。

### ビルド・検証結果

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。「No SDK token」警告は想定内。
- 混入確認：strings で `session bufs:`、`session sizeof: ClientSession=%u`、`session buf FAILED:`（6種すべて）、`/chat/subscribe` が新 bin にあることを確認。
- 成果物：`firmware/stage-b-diag2/muse-gadget.bin`（1,642,496 bytes、md5 `9e482a44665e4c2f5f48c8124372ae51`、署名済み）。前版 `0be4723d...` と異なることを確認済み。`firmware/stage-b-diag/` は上書きしていない。
- フラッシュはしていない。実機での読み取り手順：起動後に `session bufs:` の行（要求サイズと確保直前のヒープ状態）と、失敗したバッファ名の `session buf FAILED:` 行をセットで確認する。

## 修正版（diag3）：フレームスクラッチを 12KB 構成へ

### 実測値（diag2 の実機ログ、2026-11-30）

```
I (46765) link.noise_ctrl: session bufs: ws=7200 rx=17408 svc=6144 env=6144 frame=17408 free_int=103716 largest_int=55296 free_8bit=75628 largest_8bit=55296
I (46778) link.noise_ctrl: session sizeof: ClientSession=512
E (46779) link.noise_ctrl: session buf FAILED: sr size=17408
```

- 要求合計：7,200 + 17,408 + 6,144 + 6,144 + 17,408 + 17,408 = **71,680 bytes**。
- 確保可能な free_8bit は **75,628 bytes** で、失敗したのは最後の1つ（sr、17,408 bytes）だけだった。

### 原因

要求合計が free_8bit の約95%に達する限界設計で、断片化とアロケータのオーバーヘッドにより最後の確保が落ちていた。個別バッファのサイズ不足ではなく、合計が確保可能量に近すぎることが原因。

### 修正内容（sdk/esp32/main/noise_control.cpp、2箇所のみ）

12KB 構成（AI Passport／AtomS3 向けの分岐）に新バックエンドも加えた：

1. SVC_FRAME_SCRATCH の分岐（`#elif SMALL_CONTROL_SESSION && (CONFIG_MUSE_BOARD_AI_PASSPORT || CONFIG_MUSE_BOARD_M5STACK_ATOMS3)`）に `|| CONFIG_HOMEHUB_LED_BACKEND_ESP32_2432S024_ILI9341` を追加 → SVC_FRAME_SCRATCH は 17,408 → **12,288 bytes**。
2. WS_RX_BUF_SIZE の分岐（`#if SMALL_CONTROL_SESSION && (CONFIG_MUSE_BOARD_AI_PASSPORT || CONFIG_MUSE_BOARD_M5STACK_ATOMS3)`）にも同様に追加 → WS_RX_BUF_SIZE は SVC_FRAME_SCRATCH + 1024 = **13,312 bytes**。

これにより要求合計は 7,200 + 13,312 + 6,144 + 6,144 + 12,288 + 12,288 = **57,376 bytes** となり、free_8bit（75,628 bytes）に対して約18KBの余裕ができる。計装ログ（session bufs: 等）と approval_watch はそのまま残した。上記2箇所以外の動作変更なし。

### ビルド・検証結果

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。「No SDK token」警告は想定内。
- 混入確認：strings で `session bufs:`（1件）、`/chat/subscribe`（2件）が新 bin にあることを確認。
- 成果物：`firmware/stage-b-diag3/muse-gadget.bin`（1,642,496 bytes、md5 `aa376a98f8c289a5c050dae04083dc2f`、署名済み）。diag2（md5 `9e482a44...`）と異なることを確認済み。`firmware/stage-b-diag/`、`firmware/stage-b-diag2/` は上書きしていない。
- フラッシュはしていない。実機での確認ポイント：`session bufs:` 行で frame=12288 rx=13312 と出て、`session buf FAILED:` が出ずに制御セッションが確立し、続いて DIAG の `subscribe opening` → `subscribe live: HTTP 200` が出るか。

## diag4：フレームバッファを 17,408 に戻し、セッションバッファを静的プール化

### 実機で判明した問題（diag3）

diag3（12KBフレーム構成）では制御セッションが確立し、購読も成立してイベント（model_lock.updated / agent.status / task.status）が流れた。しかし approvals.snapshot と思われる **16,424 bytes の WS フレーム**がフレームバッファ 12,288 を超え、セッションが切れた：

```
I (374212) DIAG: subscribe live: HTTP 200
I (374215) DIAG: event model_lock.updated
I (374218) DIAG: event agent.status
I (374222) DIAG: event task.status
E (374243) link.noise_ctrl: WS frame too large: 16424
W (374244) DIAG: subscribe ended: -2 (a reply frame exceeded this board's buffers)
```

つまり snapshot のフレームは 16,424 bytes あり、フレームバッファは SDK の SMALL 構成の既定 **17,408** が必要。一方で 17,408 構成（要求合計 71,680 bytes）は、定常状態の断片化したヒープ（free_8bit 約75K）では最後の sr が落ちる（diag2 で実測）。「17,408 が必要」と「定常状態では確保できない」の両立が課題になった。

### 対応方針

セッションバッファをセッションごとの malloc/free から、**初期化時に静的プールとして確保して使い回す**方式に変更。noise_ctrl_init 直後のヒープは実機ログで free_int 150K／largest 108K と余裕があり、71,680 bytes を一度だけ確保できる。

### 変更内容（sdk/esp32/main/noise_control.cpp のみ）

1. **diag3 の変更を巻き戻し**：SVC_FRAME_SCRATCH と WS_RX_BUF_SIZE の 12KB 分岐条件から `CONFIG_HOMEHUB_LED_BACKEND_ESP32_2432S024_ILI9341` を外した（SMALL_CONTROL_SESSION の条件への追加は維持）。これで frame=17,408、rx=17,408 に戻る（ビルド sdkconfig で `CONFIG_HOMEHUB_DAEMON_REQUESTS=y`・SPIRAM 無効を確認し、分岐の評価結果として両方とも 17,408 になる）。
2. **静的プールの追加**（新バックエンドの `#if` 内のみ。他ボードのコードパスは従来どおり）：
   - ファイル静的ポインタ `s_pool_ws_buf` 等6本と `session_pool_init()` を追加。run_session と同じサイズ・同じ caps（SPIRAM 優先→内部のフォールバック、ws は aligned alloc）で一度だけ確保する。全数確保できなければ確保分を全て解放してポインタを null に戻す（all-or-nothing）。
   - 確保結果を `session pool: ok/FAILED free_int=%u largest_int=%u` としてログする。二重初期化ガード付き。
   - `noise_ctrl_init()` の末尾（reserve_stack() の直後）から `session_pool_init()` を呼ぶ。
   - run_session はプールのポインタを借りる（計装ログ `session bufs:` と個別 `session buf FAILED:` は維持。プール失敗時はポインタが null のため従来どおり "session buffer alloc failed" で終わる）。
   - cleanup ではプールの6バッファを解放しない（次回セッションで再利用）。`free(identity.body)` 等の他の解放は従来どおり。

### ビルド・検証結果

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。「No SDK token」警告は想定内。
- 混入確認：strings で `session pool:`（1件）、`session bufs:`（1件）、`/chat/subscribe`（2件）が新 bin にあることを確認。
- 成果物：`firmware/stage-b-diag4/muse-gadget.bin`（1,642,496 bytes、md5 `4b14d4cf4991d34c6d1463e0e11f380f`、署名済み）。diag3（md5 `aa376a98...`）と異なることを確認済み。diag〜diag3 は上書きしていない。
- フラッシュはしていない。実機での確認ポイント：起動時に `session pool: ok` が出ること、`session bufs:` 行で frame=17408 rx=17408 と出て `session buf FAILED:` が出ないこと、購読成立後に 16,424 bytes のフレームで切れず `DIAG approvals.snapshot total=... pending=...` が出ること。

## diag5：プール確保の遅延化（diag4 の TLS メモリ不足への対処）

### diag4 の実機結果（失敗の切り分け）

- `session pool: ok` は出たが、その直後の `HEAP after noise_ctrl_init` が **int=80K/48K**（diag3 時代は 150K/108K）。プール約70KBの初期化時先取りで、後続処理の使えるヒープが激減した。
- vm_api の TLS が繰り返し失敗：`mbedtls_ssl_handshake returned -0x008D`、後段では `mbedtls_ssl_setup returned -0x008D`。**-0x008D = -141 = PSA_ERROR_INSUFFICIENT_MEMORY**（ローカルの psa/crypto_values.h で確認済み）であり、ネットワーク要因ではなくメモリ不足が正体。AP再起動後も再現したことで確定した。
- ハートビートでも min=27K まで低下。制御セッション以前に VM 取得自体が成立しない状態だった。

### 変更内容（sdk/esp32/main/noise_control.cpp、新バックエンドのコードパスのみ）

1. **プール確保の遅延化**：`session_pool_init()` の呼び出しを `noise_ctrl_init()` から外し、run_session のバッファ借用直前（初回セッション時）に移した。TLS 2接続が立ち上がった後のヒープ状態（diag2 実測で free_8bit=75,628）で確保し、確保できれば従来どおり解放せず全セッションで再利用する。all-or-nothing は維持（部分確保は全解放し、その回は従来どおり "session buffer alloc failed"）。ついでに成功時のみラッチするよう変更し、初回確保に失敗しても次回セッションで再試行できるようにした。プールのログ行（`session pool: ok/FAILED free_int=... largest_int=...`）は確保時点で出る。
2. **sr_scratch のサイズ削減は見送り（調査結果）**：sr_scratch はアウトバウンド専用ではなかった。根拠：`ClientSession::ProcessInboundWebSocketPayload`（components/noise_core/src/ClientSession.cpp）で第2引数 `serviceResponseScratch` として `OrderedTransportFramer::DecodeInboundFrame(decrypted, serviceResponseScratch, message)` に渡され、その実体は DecodeInbound の `messageOut`（components/noise_core/src/TransportFrameCodec.cpp）＝**インバウンドのメッセージ再組み立て先バッファ**。16,424 bytes の snapshot フレーム本体がここに入るため、17,408 のまま維持した。tf_scratch（復号用）も 17,408 のまま。

### ビルド・検証

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。「No SDK token」警告は想定内。
- 混入確認：strings で `session pool:`（1件）、`session bufs:`（1件）、`/chat/subscribe`（2件）が新 bin にあることを確認。
- 成果物：`firmware/stage-b-diag5/muse-gadget.bin`（1,642,496 bytes、md5 `9854f7b0d355ee203e75fefd852bc2ba`、署名済み）。diag4（md5 `4b14d4cf...`）と異なることを確認済み。diag〜diag4 は上書きしていない。
- フラッシュはしていない。実機での確認ポイント：起動直後の `HEAP after noise_ctrl_init` が diag3 並み（int=150K前後）に戻ること、vm_api の TLS が成功して `HTTP 200` が出ること、初回セッション時に `session pool: ok` が出て `session buf FAILED:` が出ないこと、購読成立後に `DIAG approvals.snapshot total=... pending=...` が出ること。

## diag6：プール確保の失敗箇所の特定と、大きい順確保＋アウトバウンド縮小

### diag5 の実機結果（失敗の切り分け）

- 確認ポイント1・2は回復：`HEAP boot scan skipped int=146K/108K`（diag3 並みに戻った）、`link.vm_api: HTTP 200`（TLS 正常）。
- 初回セッションでプール確保が失敗：`session bufs: ws=7200 rx=17408 svc=6144 env=6144 frame=17408 free_int=103580 largest_int=51200 free_8bit=75492 largest_8bit=51200` の直後に `session pool: FAILED`、続いて run_session 側の6行の `session buf FAILED:`（プールが null のための表示で、実際の失敗箇所はプール確保内にあるが、diag5 ではその内訳がログに出なかった）。
- 数値の読み：要求合計 71,680 に対し free_8bit=75,492／largest_8bit=51,200。diag2（セッション毎 malloc で sr のみ失敗）と同型の限界点で、断片化により最後まで取り切れない。

### 変更内容（sdk/esp32/main/noise_control.cpp、新バックエンドのコードパスのみ）

1. **プール確保の失敗箇所を個別ログ**：`session_pool_init()` の各確保の直後に、失敗時のみ `session pool FAILED: <名前> size=<サイズ>`（名前は rx／tf／sr／svc／env／ws）を ESP_LOGE で出す。all-or-nothing と次回セッションでの再試行は維持。
2. **確保順序を大きい順に変更**：rx → tf → sr（各17,408）→ svc → env → ws。断片化したヒープで大きなブロックを先に取るための順序変更で、確保ロジック自体（サイズ・caps フォールバック）は不変。
3. **アウトバウンド側を Cardputer 級に縮小（実施）**：新バックエンドでは `TINY_OUTBOUND_SESSION` を立て、OUT_SVC_SCRATCH／OUT_ENV_SCRATCH を 6,144→**3,072**、CTRL_BODY_CHUNK_MAX を 4,096→**2,048** にした（CARDPUTER_CONTROL_SESSION の値と同一）。プール合計は 71,680 → **65,536**。
   - 根拠（コード）：送出 JSON は全て `send_json_body_chunk()`（main/noise_control.cpp）を通り、CTRL_BODY_CHUNK_MAX ごとに分割してから svc/env スクラッチへフレーミングされる。link.register も `control_tx`（pending_json_body）経由で同関数を使うため、2,171 bytes の JSON は「長さプレフィックス4B＋2,044B」と「127B」の2チャンクに分かれ、各フレームは 2,048＋フレーミング分で 3,072 のスクラッチに収まる（define 直上のコメント「Kept well under the outbound scratch above so the ServiceFrame/envelope always fit」という設計関係も、Cardputer 値の組ではそのまま成立する）。
   - 根拠（前例）：AI Passport（ESP32-C3）と Cardputer ADV はどちらも `CONFIG_SPIRAM=n` の量産プロファイルで CARDPUTER_CONTROL_SESSION=1、すなわち 3,072／3,072／2,048 の組で link.register を含む同一の送出経路を動かしている。
   - 注意点として残るもの：WS_BUF_SIZE は 7,168 のまま（`static_assert(WS_BUF_SIZE >= CTRL_BODY_CHUNK_MAX)` は 7,168 ≥ 2,048 で成立）。受信側（rx／tf／sr の 17,408）は snapshot フレーム 16,424 bytes を受けるため変更なし。

### ビルド・検証

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。「No SDK token」警告は想定内。
- 混入確認：strings で `session pool FAILED:`（6件＝6バッファ分）と `/chat/subscribe`（2件）が新 bin にあることを確認。
- 成果物：`firmware/stage-b-diag6/muse-gadget.bin`（1,642,496 bytes、md5 `9f9a87ff2c56f391f0c33286616739ec`、署名済み）。diag5（md5 `9854f7b0...`）と異なることを確認済み。diag〜diag5 は上書きしていない。
- フラッシュはしていない。実機での確認ポイント：初回セッションで `session pool: ok` が出ること（`session bufs:` 行が svc=3072 env=3072 と出るはず）。失敗する場合は `session pool FAILED: <名前>` で失敗ブロックが特定できること。その後 `DIAG approvals.snapshot total=... pending=...` が出ること。

## diag7：受信バッファの共有化（rx と tf を1本化）

### diag6 の実機結果と構造的な制約

- diag6 でもプール確保が失敗し、個別ログで **sr（3本目の 17,408）** と特定された。diag2（順序違い）でも3本目が落ちており、セッション開始時点のヒープでは **17,408 bytes のブロックは2本まで**しか取れないことが順序非依存に確定した。数KBの削減や確保順序では解決しないため、17,408 の本数自体を3→2に減らす共有化を行った。

### 共有化の安全判定（コードの読み書き順序に基づく）

受信経路は `ClientSession::ProcessInboundWebSocketPayload`（components/noise_core/src/ClientSession.cpp:364-429）：①`Transport::Open(WSペイロード=rx, tf)` で復号、②`OrderedTransportFramer::DecodeInboundFrame(tf, sr, message)` で再組み立て、③message（ビュー）から封筒／サービスフレームをデコード。

**(a) rx と tf の共有（採用）**：WS ペイロードのあるバッファへインプレースで復号する案。安全と判定した根拠は、このイメージにリンクされる復号実装の両経路とも「出力で入力を上書きする前に、タグ検証に必要な暗号文を読み終える」順序がコードで保証されること：

- SDK 層：`Transport::Open`（components/noise_core/src/Transport.cpp:185-243）は入力スパンと出力スパンをそのまま `PsaCryptoBackend::Aes256GcmOpen`（PsaCryptoBackend.cpp:678-）へ渡す。対になる Seal 側は `IsExactInPlacePrefix` で同一オフセットのインプレースを明示的に許可しており（PsaCryptoBackend.cpp:622-668）、`Transport::SealInPlace` という一級の API も存在する（送信側は ws_buf のペイロードを実際にインプレースで封緘している）。
- ESP ドライバ経路（ELF にリンクあり、classic ESP32 では `CONFIG_MBEDTLS_HARDWARE_GCM` 無効のため partial-HW 経路）：`esp_aes_gcm_update`（esp-idf/components/mbedtls/port/aes/esp_aes_gcm.c:482-484）は「出力が入力より後ろで部分的に重なる」場合のみを拒否し、同一アドレスは許容。復号モードでは入力（暗号文）全体の GHASH を取ってから（同 499-501）CTR 変換で出力に書く（同 504）。ドライバ入口 `esp_crypto_aes_gcm_decrypt`（components/mbedtls/port/psa_driver/esp_aes/psa_crypto_driver_esp_aes_gcm.c:283-）はタグを暗号文末尾に位置取りし、出力は暗号文長−タグ長しか書かないためタグ領域は上書きされない。
- ソフトウェア経路（同じく ELF にリンクあり）：`mbedtls_gcm_update`（esp-idf/components/mbedtls/mbedtls/tf-psa-crypto/drivers/builtin/src/gcm.c:591-593）も同一の重なり規則で同一アドレスを許容し、`gcm_mask`（同 548-554）は復号時に暗号文ブロックを GHASH 状態へ吸収してから出力へ XOR 書込みする。
- 呼び出し側の寿命：noise_control.cpp の受信ループ（3351-3400）はフレームを同期的に処理し終えてから次フレームを受信する。単一チャンクのメッセージのビューは従来も tf を指していたため、ビューが指すメモリの寿命（次の復号まで）は変わらない。ハンドシェイクは ws_buf のみを使い rx／tf／sr は使わない。

**(b) tf と sr の共有（不採用）**：`DecodeInbound`（TransportFrameCodec.cpp:635-715）には単一チャンク時に messageOut へ書かず tf 内のビューを返す近道があり（676-681）、現行トラフィックでは sr に触れないため一見動く。しかし複数チャンクの再組み立てでは、蓄積先が messageOut（sr）で状態（inboundBytes_ 等）が呼び出しをまたいで保持される一方、次のチャンクは先に tf へ復号される。tf==sr では次のチャンクの平文が蓄積済みプレフィックスを上書きしてから追記されるため、複数チャンクのメッセージが壊れる。「相手が複数チャンクを送らない」という送信側の振る舞いへの依存はコード上の保証ではないため、安全と断言できず不採用とした。

### 変更内容（sdk/esp32/main/noise_control.cpp、新バックエンドのプール部分のみ。他ボードのコードパスは不変）

- `session_pool_init()` で tf の個別確保をやめ、`s_pool_tf_scratch = s_pool_rx_buf` として rx ブロックを借用させる。前提条件 `static_assert(WS_RX_BUF_SIZE >= SVC_FRAME_SCRATCH)` を追加（このバックエンドでは両方 17,408 で等しい）。
- all-or-nothing の失敗時解放では、tf が rx と同一ポインタの場合は二重解放しないようガードした。セッション終了時の cleanup は従来どおりプールを解放しない（借用側の扱いに変更なし）。run_session の借用・FAILED ログも従来どおり（tf の null チェックは rx と連動）。
- 確保順序は大きい順のまま（rx → sr → svc → env → ws）。`session pool FAILED:` の個別ログは残る確保5件分を維持。
- プール合計：65,536 → **48,160 bytes**（ws 7,200＋rx/tf 共有 17,408＋sr 17,408＋svc 3,072＋env 3,072）。17,408 のブロックは2本となり、実測上限に一致する。

### ビルド・検証

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。「No SDK token」警告は想定内。
- 混入確認：strings で `session pool FAILED:`（5件＝確保5件分。tf の確保が無くなったため diag6 の6件から5件が正しい）と `/chat/subscribe`（2件）が新 bin にあることを確認。
- 成果物：`firmware/stage-b-diag7/muse-gadget.bin`（1,642,496 bytes、md5 `e8cfef5abe44be4b875b8ca57c9d5e2b`、署名済み）。diag6（md5 `9f9a87ff...`）と異なることを確認済み。diag〜diag6 は上書きしていない。
- フラッシュはしていない。実機での確認ポイント：初回セッションで `session pool: ok` が出ること、その後に制御セッションが維持され（復号がインプレースでも壊れないことの実証として）link.register の応答やハートビートが継続すること、購読成立後に `DIAG approvals.snapshot total=... pending=...` が出ること。失敗する場合は `session pool FAILED: <名前>` でブロックが特定できる。

## diag8：snapshot 行の構造計装（キー名と値の型のみ）

### 背景

- diag7 の実機結果：`session pool: ok`・`link.register acked`・購読成立・`approvals.snapshot` イベント受信まで到達したが、件数集計が `parse failed`。調査（research/stage-b-snapshot-parse.md）の結論は、スキャナのバグではなく「payload.approvals は配列」という形式仮定（根拠は SDK テスト用フィクスチャ1件のみ）と実物の乖離。最有力仮説は approvals の値がオブジェクト（IDキーのマップ H1、または状態別グループ H5）。
- diag8 は形を決め打ちせず、1回の実機実行で H1〜H8 を一意に特定するための構造計装を入れたもの。修正（件数の数え方の変更）は形が確定してから別途行う。

### 変更内容（sdk/esp32/main/approval_watch.c のみ。noise_control.cpp は diag7 のまま不変）

スキャナに構造レコーダを追加し、approvals.snapshot 行の処理完了時に parse の成否によらず DIAG タグで構造ダンプを出す。値・承認ID・本文は一切出さない：

- `struct root:` 深さ0（ルート）のキー名と値の型（object/array/string/number/bool/null）を出現順に。
- `struct payload:` payload キーの有無と値の型。オブジェクトなら `struct payload keys:` に直下のキー一覧と型。
- `struct L1:` 深さ1の全キーを `<親キー>.<キー>:<型>` で出現順に。`struct deep:` 深さ2〜3の記録キーも同形式（ラッパや要素フィールドの判別用）。
- `struct approvals: L<深さ> under <親>: <型>` 深さ3以内で照合できた "approvals" キーの位置と値の型（複数あれば全て）。無ければ `struct approvals: not seen`。
- approvals の値がオブジェクトの場合、その直下キーは承認IDの可能性があるため名前を出さず、`struct approvals map: members=<数> object=<n> array=<n> string=<n> number=<n> bool=<n> null=<n> unknown=<n>` の件数と型の要約のみを出す（H1 は object 多数、H5 は array が並ぶことで判別できる）。approvals 配下のコンテナのラベルも `<appr>` とし、IDキーをラベル経由で漏らさない。
- `struct line: bytes=<行バイト数> maxdepth=<最大深さ> enddepth=<行末の深さ> keys=<深さ0/1/2/3のキー数> badkeys=<照合不能キー数>[ overflow]`。長すぎ／エスケープ含みで照合できなかったキーは `<unmatched>` と表示し badkeys に数える。
- 既存の件数集計（total/pending）と `parse failed` ログはそのまま残した。記録は深さ0〜3のキー最大48件（超過時は overflow フラグ）。実装は既存スキャナへの per-level の pending スロット追加で、値の開始（文字列／コンテナ／スカラ）の各経路で型を確定する。

### ホスト検証（ビルド前）

- 調査時のハーネス（research/aw_scan_host_test.c）に新スキャナを逐語抽出して差し替え、全13ケース（対照群＋H1〜H11）が従来どおり "as-expected"（件数集計の挙動は不変）。
- 構造ダンプ専用のドライバで対照（配列）／H1（IDマップ）／H5（状態別）／H3（ラッパ）を流し、期待どおり判別できることを確認：H1 は `approvals:object`＋`members=2 object=2` で ID 文字列は一切出力されず、H5 は `members=2 array=2` で区別できた。H3 は `struct approvals: L2 under snapshot: array` と位置が出た。

### ビルド・検証

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。「No SDK token」警告は想定内。sdkconfig は diag7 から不変（同一プロファイル）。
- 混入確認：strings で `struct root:`／`struct payload`／`struct approvals`／`struct line:` 等の書式文字列と `/chat/subscribe`（2件）が新 bin にあることを確認。
- 成果物：`firmware/stage-b-diag8/muse-gadget.bin`（1,708,032 bytes、md5 `217ddb0fcecd1bb70a60f775dbcada1f`、署名済み）。diag7（md5 `e8cfef5a...`）と異なることを確認済み。diag〜diag7 は上書きしていない。サイズは diag7 比 +65,536（ちょうど64KB。sdkconfig 不変で、イメージのセグメント配置境界を跨いだためのパディング増とみられる。factory パーティション 0x3E0000 に対して余裕あり）。
- フラッシュはしていない。実機での確認ポイント：snapshot 受信時に `approvals.snapshot parse failed`（または total/pending）の直後に `struct root:` から `struct line:` までの構造ダンプが出ること。その内容で実物の形（H1〜H8 のどれか）が特定できる。

## diag9：実形式に合わせた件数集計（pending_approvals／recent_approvals）

### 実形式の確定（diag8 の実機構造ダンプ、2026-12-01）

- ルートは `{event: string, payload: object}`。payload 直下は `emitted_at_ms:number`、`pending_approvals:array`、`recent_approvals:array` の3キーで、**"approvals" というキーは存在しない**（`struct approvals: not seen`）。diag7 までの「payload.approvals 配列＋要素の status が pending」という仮定は、キー名・構造の両方で実物と乖離していた。
- 行全体は 105,548 bytes（`struct line: bytes=105548 maxdepth=10`）。大半は recent_approvals の履歴で、要素は approval_id／status／decision／decided_at_ms／display／payload／process／scope 等を持つオブジェクト。保留中の承認が無くても行が巨大になる理由はこの履歴だった。

### 変更内容（sdk/esp32/main/approval_watch.c のみ。noise_control.cpp は diag7 のまま不変）

- 件数集計を実形式に変更：payload 直下の `"pending_approvals"` 配列の要素数を pending、`"recent_approvals"` 配列の要素数を recent として数える。数え方は従来どおり配列の直下の深さでの値の開始回数で、要素がオブジェクトでなくても（文字列・数値・配列・null・bool でも）1件として数える。要素内の status による判定は廃止した。
- snapshot 行の完了時に `DIAG: approvals.snapshot pending=%u recent=%u` を出す。pending_approvals 配列が開かれなかった行は従来どおり `approvals.snapshot parse failed`。
- 構造ダンプは短いものだけに整理：`struct root:`／`struct payload:`＋`struct payload keys:`／`struct line:` を残し、`struct L1:`／`struct deep:` の列挙と `struct approvals:`／`struct approvals map:` を削除した（105KB級の行でログが氾濫するため）。あわせて approvals マップ用の配慮コード（メンバー集計・`<appr>` ラベル）も削除し、構造レコードの記録は深さ0〜1のみに絞った。ストリーミング性（O(1)メモリ）は維持。

### ホスト検証（ビルド前）

- 調査時のハーネス（research/aw_scan_host_test.c）を diag9 の期待値に書き直し、新スキャナを逐語抽出（research/aw_scanner_extract.inc を再生成）して検証。全9ケースがチャンク分割（whole／1／7／1024 bytes）によらず "as-expected"：
  - 実形式：pending=2／recent=3、キー順入替（recent 先行・追加キー）でも一致、pending 空配列で pending=0。
  - 混在要素（文字列・数値・配列・オブジェクト・null・bool）で pending=6 と全型を数える。
  - 旧形式（payload.approvals）は parse failed に倒れる。pending_approvals 欠落、pending_approvals が配列でない場合も parse failed。
  - 約114KB の合成行（pending 2件＋recent 200件、エスケープや括弧を含む長い文字列入り）で pending=2／recent=200 が一致。

### ビルド・検証

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。「No SDK token」警告は想定内。sdkconfig は diag7 から不変。
- 混入確認：strings で `approvals.snapshot pending=%u recent=%u`（1件）と `struct root:`／`struct payload keys:`／`struct line:` の残存、`struct L1:` の消滅（0件）を確認。
- 成果物：`firmware/stage-b-diag9/muse-gadget.bin`（1,642,496 bytes、md5 `123efae9ecc5ab43481cb5f0851e9338`、署名済み）。diag8（md5 `217ddb0f...`）と異なることを確認済み。diag〜diag8 は上書きしていない。
- フラッシュはしていない。実機での確認ポイント：snapshot 受信時に `DIAG: approvals.snapshot pending=... recent=...` が出ること（parse failed にならないこと）。その後の B2〜B4（承認発生時の再送＝U1、他チャットの承認が見えるか＝U2）の実測に進める状態になった。
