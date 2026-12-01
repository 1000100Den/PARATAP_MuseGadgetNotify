# 段階B 経路調査：approvals.snapshot は ESP32-2432S024 に届くか

- 日付：2026-11-30
- 目的：段階B（approvals.snapshot の配信実測）の前提が崩れた（現行プロファイルのファームウェアにチャット購読が含まれない）ことを受け、このボード（ESP32、4MBフラッシュ、PSRAMなし）に approvals.snapshot を届ける経路が存在するかを一次情報で確認する。コード変更はしていない。
- 前提資料：`build-log-stage-b.md` 末尾「再ビルド未反映の原因特定」

## 結論（先に）

**既存の CONFIG を有効化して届く経路は存在しない。** チャット購読の実装は3系統あるが、いずれもこのボードではコンパイル対象にできない（PSRAM 前提、またはフルUI前提）。

**唯一残る経路は、main/ のデーモンリクエスト機構（`noise_ctrl_req_*`、現行ビルドで有効）を使い、`/chat/subscribe` の常設購読を main/ 側に新規実装すること。** トランスポート自体は現行ファームウェアに既に組み込まれており、CONFIG 変更もハードウェア変更も不要。ただし「VM デーモンが Link セッション上のデーモンリクエストとして購読を受理するか」は未検証で、これが段階Bの実測対象になる。

| 経路 | 可否 | 決定的な根拠 |
|---|---|---|
| 1. リンクプロトコル（制御ストリーム） | 不可 | VM→ガジェットのイベントは `link.unpaired` のみ。approvals はコマンドにもイベントにも無い |
| 2. muse_chat_link.c（Link経由チャット） | 不可 | `MUSE_ENABLED && !MUSE_HATCH` でのみ編入。仮に編入できても snapshot は破棄される |
| 3. CONFIG_MUSE_HATCH | 不可 | 「Needs PSRAM」（Kconfig 明記）。ボード定義も無く、フラッシュ配置も不適合 |
| 4. CONFIG_HOMEHUB_VOICE | 不可 | `depends on SPIRAM` で選択自体が不可能。音声ボード必須 |
| 5. muse_chat_session.cpp のトランスポート | 経路は実在するが編入不可 | VM 直結の Noise 接続＋購読。編入条件が経路3/4のため |
| 6. muse_apps_chat.c（WASMアプリ） | 不可 | PSRAM 予算前提。現行ビルドで WAMR 無効 |
| 7. デーモンリクエストで新規実装 | **可能（本命）** | `CONFIG_HOMEHUB_DAEMON_REQUESTS=y` が現行ビルドで有効。main/ に購読クライアントを足すだけ |

## 前提の確認（現行プロファイルの実態）

`sdk/esp32/build-esp32-2432s024/sdkconfig` の実測値：

- `CONFIG_MUSE_BOARD_NONE=y` → `CONFIG_MUSE_ENABLED` は無効
- `CONFIG_SPIRAM` 無効（ボードのモジュール ESP32-WROOM-32 N4XX に PSRAM なし）
- `CONFIG_HOMEHUB_TUNNEL=n`（ホームネットワークトンネルなし、制御 API のみ）
- `CONFIG_HOMEHUB_DAEMON_REQUESTS=y`（デーモンリクエストは有効）
- `CONFIG_HOMEHUB_DISPLAY=y`、`CONFIG_MUSE_APPS_WAMR="n"`
- `CONFIG_MUSE_HATCH`、`CONFIG_HOMEHUB_VOICE` はいずれも未設定

また `approvals` の文字列は、`sdk/esp32/main/`、`sdk/esp32/components/muse/`、`sdk/protocols/` 全体で、`muse_chat_session.cpp`（段階Bの DIAG パッチを含む）と `muse_apps_chat.c` のコメントにしか存在しない。**承認を処理する既存コードは SDK のどこにも無い。**

---

## 経路1：リンクプロトコル側（mg_glue.c / vm_api.c / muse_glue.c と制御ストリーム）

### 各ファイルの役割

- **`vm_api.c`**：Muse クラウド API への HTTPS クライアント専用。エンドポイントは `GET /fetch_vms`、`POST /device_token/mint`、`POST /device_token/refresh` の3つだけ（vm_api.c:33-35）。リクエスト／レスポンス型で、インバウンドのイベント受信は無い。approvals なし。
- **`muse_glue.c`**：ワイヤプロトコルの受信側ではなく、フルUI（components/muse）へ Link 機能を提供するコールバック表（`muse_link_ops_t`：Wi-Fi 管理、VM 資格情報 `hatch_vm`、`req_open/send/cancel` の `noise_ctrl_req_*` への転送など）。`CONFIG_MUSE_ENABLED` のときだけ main のビルドに入る（main/CMakeLists.txt:148）。独自のメッセージ／イベント種別を持たない。approvals なし。
- **`mg_glue.c`**：musegadgets BLE（スマートフォン相手、`protocols/mgcommands.h`）のプラットフォーム glue。内容はトークンプルーフ、デバイスセッション資格情報、スピーカー／マイク／ハプティクス／ビデオ、バッテリー・電源・時刻のデバイスアクション、Nordic UART コンソールワード等。`assistant_state` コールバックは `CONFIG_MUSE_ENABLED` 時（`muse_voice_assistant_state`、mg_glue.c:677）か `CONFIG_HOMEHUB_VOICE` 時（`voice_assistant_state`、mg_glue.c:697）しか設定されず、**現行ビルドでは assistant_state すら配線されていない**（段階Aで見えた状態表示は led_status.c が app.c のリンク状態機械から描くもの）。approvals なし。

### 実際の VM リンクプロトコル（Noise 制御ストリーム）

VM とのリンクプロトコル本体は `main/noise_control.cpp` と `main/app.c`：

- ガジェット→VM：`link.register`（`commands_v2` の広告）、`link.heartbeat`
- VM→ガジェット：メソッドは **`link.invoke` のみ**（noise_control.cpp:2346）。その中でコマンドをディスパッチする：
  - noise_control.cpp 側：`device.health`、`device.guide`（noise_control.cpp:2379-2383）
  - app.c のコマンドハンドラ（app.c:2901-3041）：`device.list_vms`、`device.set_vm`、`device.reset_vm`、`device.unpair`、`device.discover`、`bug.report`、`net.forward`（トンネル有効時）、`display.draw_url`、`display.draw_file`、`display.draw_gray4_url`、`display.draw_gray16_url`、`display.show_animation`、`display.show_image`、`face.set`、`camera.capture`、`voice.configure`、`sensors.read`、`wakeword.disable`
  - 広告されるコマンド集合は noise_control.cpp:1749-2064 の `add_command` 群と一致する
- イベント（`type:"event"`）：処理されるのは **`link.unpaired` / `node.unpaired` のみ**（noise_control.cpp:2330-2336）。それ以外のイベントは受け入れつつ無視される（BLE セッション有効時のみ「unhandled control message」としてログ）。

つまり制御ストリームは「ペアリングした VM の Muse がデバイスを操作するコマンドチャネル」であって、チャットのイベントフィードではない。**approvals.snapshot がこのストリームを流れることは構造上ない。**

### protocols/DEVICE.md との突き合わせ

`protocols/DEVICE.md` はリンクプロトコルのメッセージ定義文書ではなく、`link.register` の identity 契約（`device_family`、`model_id`）と `device.guide` コマンドの契約だけを定めた文書。承認やチャットイベントの定義は無い。`protocols/mgcommands.h`（BLE 側）にも approvals は無い（grep 0件）。

**判定：不可。**

---

## 経路2：muse_chat_link.c

- **有効化条件**：`components/muse/CMakeLists.txt:103-113`。`CONFIG_MUSE_ENABLED` の中で、`CONFIG_MUSE_HATCH` がオフのときだけ `muse_chat_link.c` が編入される（オンなら `muse_chat_session.cpp`）。現行ビルドは MUSE_ENABLED 自体がオフなので不在。
- **何に接続し何を購読するか**：ファイル冒頭コメント（muse_chat_link.c:18-25）のとおり、PSRAM のないボード向けに、Home Link の既存セッション（`muse_link_req_*` → `noise_ctrl_req_*`）へ相乗りし、`POST /chat/subscribe`（NDJSON）と `POST /chat/stream` をデバイス トークンで開く。返信はテキストのみ。
- **approvals.snapshot を受けるコードがあるか**：無い。購読行のパーサ `subscription_event()`（muse_chat_link.c:432-459 相当）は `delta.message_start`、`delta.text_append`、`delta.message_done`、`message.assistant`、`message.user` の5種だけを通し、さらにメッセージ ID（`s_row.msg[0]`）が必須。approvals.snapshot はどちらの条件にも合わず、**ストリームが開いていても黙って破棄される**。
- **追加の制約**：購読は音声ノートのターンの間だけ開かれる（`muse_hatch_turn_end()` で開き、`end_turn()` で閉じる）。常設購読ではない。

**判定：不可。** MUSE_ENABLED の有効化自体がこのボードでは成立しない（経路3参照）。仮に成立しても、snapshot を拾うには subscription_event の改修が別途必要になる。

---

## 経路3：CONFIG_MUSE_HATCH

- **定義**：`components/muse/Kconfig:704-714`。「Muse's own voice session」、`depends on MUSE_ENABLED`、`default y if SPIRAM`、**help に「Needs PSRAM」と明記**。音声セッションは約830KBのバッファを PSRAM に置く（`MUSE_HATCH_COMPACT_BUFFERS` の help、Kconfig:872-885。コンパクト化しても約220KBを PSRAM に置く前提）。
- **有効にすると入るもの**：`muse_chat.cpp` 系一式、`muse_chat_session.cpp`、`muse_account_api.c`、（任意で）写真ノート、リアルタイム音声通話（components/muse/CMakeLists.txt:103-121）。前提としてフルUI（LVGL、ボード定義 `boards/board_*.c`）が要る。
- **このボードで現実的か**：
  - PSRAM が物理的に無い（ESP32-WROOM-32 N4XX）。HATCH の前提を満たせない。
  - 2432S024/028 用の Muse ボード定義（`components/muse/boards/board_*.c`）が存在しない。この2機種は main/ のステータスバックエンド用ボードで、プロファイルは `MUSE_BOARD_NONE` を選んでいる。
  - Muse ビルドは `partitions_muse.csv`（16MBフラッシュ、例外的に8MB）を使う（esp32/AGENTS.md）。このボードは4MBで `partitions_cyd_4mb.csv`（単一スロット）であり、配置が不適合。
  - 参考：クラシック ESP32 の Muse ボード（StickC Plus2、Core2）はどちらもパッケージ内蔵 PSRAM を持つ機種であり、「クラシック ESP32＋PSRAMなし」の Muse ボードは SDK 内に前例がない。

**判定：不可。**

---

## 経路4：CONFIG_HOMEHUB_VOICE

- **定義**：`main/Kconfig.projbuild:752-764`。**`depends on SPIRAM`** であり、PSRAM のないボードでは Kconfig レベルで選択自体ができない。
- **有効化の影響範囲**：音声ボードの選択（`HOMEHUB_VOICE_BOARD` choice）が必須で、選択肢はすべて `IDF_TARGET_ESP32S3` 依存（Voice PE、reSpeaker Lite、XVF3800、Waveshare 154G。main/Kconfig.projbuild:766-799）。有効化すると `muse_chat_session.cpp` を含む音声セッション一式が入る（components/muse/CMakeLists.txt:349-357）が、デバイスは音声ガジェット（マイク／スピーカー／コーデック前提、main/voice.c）になる。
- **このボードで成立するか**：対象チップ（クラシック ESP32）向けの音声ボード定義が無く、ボード自体にマイクもスピーカーも無い。

**判定：不可（設定として選択できない）。**

---

## 経路5：muse_chat_session.cpp のトランスポート

- **接続方式**：ファイル冒頭（muse_chat_session.cpp:18-48）と `connect_once()`（:995-1068）のとおり、Link の制御セッションとは**別の、VM への直結接続**を自分で張る。TLS＋WebSocket アップグレード（`network_proxy_tls_connect(s_host, NOISE_PORT)`）→ Noise ハンドシェイク → その上に HTTP ストリームを多重化し、長寿命の `POST /chat/subscribe`（K_SUB、:945）を開く。接続先 VM の資格情報はアカウント API（`muse_account_api.c`／`app_hatch_vm_credentials`）から得る。
- **受けるイベント**：`on_event` が実際に処理するのは `agent.status`、`task.status`、`message.assistant`、`delta.message_start/text_append/message_done`、`widget.state_updated`（:1842、:1956-2190）。approvals.snapshot はこのストリームに流れてくる（経路6の傍証参照）が、上流コードにそれを扱う分岐は無い（段階Bの DIAG パッチが付けたのは計測用ログのみ）。
- **このボードのネットワーク構成で到達可能か**：`CONFIG_HOMEHUB_TUNNEL=n` はボトルネックではない。トンネルはホームネットワークへの転送（`net.forward`、ネットディスカバリ）専用で、Link の制御セッションも hatch セッションも Wi-Fi から Muse のエッジ経由で VM へ直接到達する。段階Aで制御セッションが成立していることがその証拠。到達可能性ではなく、**編入条件（経路3/4）が成立しない**ことがブロッカー。

**判定：経路としては実在するが、このボードではコンパイル対象にできない。**

---

## 経路6：muse_apps_chat.c（WASM アプリ用チャット、参考）

- **有効化条件**：`MUSE_WASM_APPS`（components/muse_apps/Kconfig:17-）→ `MUSE_APPS_WAMR`。現行ビルドは `"n"`。アプリは1つあたり2MBの PSRAM 予算を持ち（同 Kconfig の help）、UI は MUSE_ENABLED 前提。
- **重要な傍証**：パーサのコメント（muse_apps_chat.c:49）に「the subscription's **opening approvals.snapshot, 17 KB or more**」とあり、`/chat/subscribe` を開くと**購読開始時に approvals.snapshot が送られてくる**こと、そのサイズが **17KB 以上**になり得ることが分かる。これは2つの意味で重要：
  1. snapshot は購読開始時に確実に流れる（U1 の一部：再送の有無は別途実測）。
  2. 17KB 超の行を内部 RAM だけで受けるには、行全体のバッファリング（muse_chat_link.c の `ROW_MAX` 12288 や、HATCH 側の16KB初期バッファ）では不足し、**ストリーミングに数える実装**が要る。

**判定：経路としては不可（PSRAM／UI 前提）。ただし上記の傍証は経路7の設計条件になる。**

---

## 経路7（本命）：デーモンリクエストによる /chat/subscribe の新規実装

- **根拠**：`main/noise_control.cpp:1176-1540`。`CONFIG_HOMEHUB_DAEMON_REQUESTS`（既定オン、**現行ビルドでも `=y`**）により、ファームウェアは Link の Noise 制御セッション上で VM デーモンへの独自 HTTP リクエストを開ける（`noise_ctrl_req_open/send/cancel`、`main/noise_control.h`）。AGENTS.md「Requests to Muse's VM from your code」にも明記された正規の機構で、経路2の muse_chat_link.c が購読に使っているトランスポートそのもの。
- **現状との差分**：機構は組み込み済みだが、main/ 側に `/chat/subscribe` を開く呼び出し元が無い（呼び出し元は components/muse 内にしかない）。足りないのは main/ 側の小さな購読クライアントだけ。
- **成立条件**：
  1. main/ に購読クライアントを新規実装する。行パースは muse_chat_link.c の方式（cJSON なし、bounded buffer）が流用できるが、snapshot 行が17KB以上になり得るため、行を保持せずに `status:"pending"` の出現を数えるストリーミング処理にする（内部 RAM のみで可能）。
  2. VM デーモンが、Link セッション上のデーモンリクエストとしての `/chat/subscribe`（ターン外・常設）を受理するかは**未検証**。muse_chat_link.c が同じ経路で購読できているのは強い傍証だが、あちらはターンの間のみ。ここが段階Bで実測すべき一点。
  3. U1（開始時以外の再送の有無）、U2（他チャットの承認を含むか）は従来どおり実測事項。再送が無い場合は、購読の定期的な開き直し（開くたびに opening snapshot が来る）で代替できる見込み。

**判定：可能。段階Bを続けるならこの経路。**

---

## まとめ

- 段階Bの当初の前提（既存の購読実装に診断ログを足せば測れる）は、このボード／プロファイルでは成立しない。購読実装はすべて PSRAM かフル UI が前提で、対象ボードにその前提が無い。
- リンクプロトコル（制御ストリーム）にも承認の概念は無く、DEVICE.md にも定義が無い。「ガジェットに承認カードは無い」という SDK の設計どおりであり、snapshot はチャット購読のストリームにだけ流れる。
- 現実的な次手は経路7：現行ファームウェアに既にあるデーモンリクエスト機構を使い、main/ に `/chat/subscribe` の診断用購読を新規実装して実測する。段階Bの DIAG パッチ（muse_chat_session.cpp）はこのプロファイルでは動かないが、件数の数え方とログ方針は経路7の実装にそのまま転用できる。
