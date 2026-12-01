# Muse Gadgets SDK：承認／却下の可否（一次情報確認）

- 日時：2026-11-30
- 対象：facebookincubator/muse-gadget-sdk、main @ d47b5746c8f8707ddae14083b9391a5469d1a53b（2026-11-29）
- 方法：リポジトリ全量を対象に approve/approval/approvals を検索し、protocols/DEVICE.md、protocols/README.md（Skills節）、protocols/UI.md、esp32/AGENTS.md、esp32ファームウェア本体（components/muse、components/muse_apps）、linuxクライアントを精読。エンドポイント一覧も全量抽出した。
- 判定基準：①Museの状態が表示できること ②保留中のMuseアクション（権限承認カード）をガジェットのボタンで承認／却下できること

## 結論

- ① 状態表示：**可（Go）**
- ② 権限承認／却下：**不可（No-Go）**。公式SDKの範囲では、音声なし・ボタンによる承認はできない。ガジェットで承認に応答する公式経路は音声通話中の音声回答のみ。
- 付随：チャットの選択肢質問（options widget）へのボタン／画面での回答は**可**。ただしこれは権限承認とは別物。

## 根拠

### 状態表示が可である根拠
- VMは `/chat/subscribe`（NDJSON）で `agent.status` / `task.status` イベント（`activity_code` 等）を配信する。
- ESP32ファームウェア本体はこれを受けて WORKING/THINKING 等を表示し、状態変化をコンソールにも出す（`muse_chat_session.cpp` の `agent_status` / `on_event`）。
- WASMアプリ向け chat API も `GADGET_CHAT_BUSY` として busy/idle をアプリへ渡し、直近8件のチャットメッセージも保持する（`muse_apps_chat.c` の `chat_apply`）。
- Linuxクライアントにも同等の `AgentStatus` がある（`linux/src/musegadget/muse_turn.py`）。

### 承認／却下が不可である根拠
1. **明文**：`esp32/AGENTS.md`（Realtime voice節）に「Approvals work by voice: Muse asks in the call and you hold to answer; **the gadget has no approval card.**」とある。音声通話中の承認は、保留（push-to-talk）を押して音声で答える方式のみ。`async_handoffs_pending >= 1` は「spoken approval prompt でMuseが発話者を待っている境界」を示す信号に過ぎない。
2. **解決用エンドポイントが存在しない**：リポジトリ全量から抽出したVM向けパスは `/chat/subscribe`、`/chat/stream`、`/chat/history`、`/widgets/state`、`/voice/*`、`/files`、`/fs/*`、`/api/gadget/*` 等のみで、承認を解決するパス（/approvals 相当）はない。`/widgets/state` は options widget の選択保存専用。
3. **snapshotは届くが捨てられる**：チャット購読の開始時に VM は `approvals.snapshot` イベント（`payload.approvals[]`＝`{id, text, status:"pending"}`）を送ることは、テスト用ハーネス（`esp32/tests/apps_vm_chat_harness.c`、約20KBのsnapshot行を構築）が示している。しかしSDK内のどちらの購読実装もこれを処理しない：
   - `muse_apps_chat.c`：コメント通り「bufferせず通過」させ、`chat_apply` は agent.status/task.status とメッセージ以外を破棄する。
   - `muse_chat_session.cpp`：`on_event` が扱うのは `widget.state_updated`（options）、`message.*`、`agent.status` のみ。
   つまり「保留中承認の一覧がワイヤ上には流れる」段階までで、表示・解決の実装もAPIもSDKにない。カスタムファームウェアで snapshot を自前パースして表示することは理論上可能でも、**戻す手段がない**ため承認デバイスにはならない。
4. **権限の付与がない設計**：`protocols/DEVICE.md` は device.guide / capabilities について「It can't override what the user asks or Muse's own rules, and it grants no permissions」「Capabilities add no permissions」と明記。`protocols/README.md` のSkills節も「No skill is privileged yet」。`skills/` カタログ（63件）は他社デバイスを Home Link 経由で制御するスキル群で、Museの承認に関するものはない。

### options（選択肢質問）は承認ではない
- `muse_options`（`muse_options_json.c` / `muse_options.h`）：Museがチャットで出す選択肢ウィジェットをガジェット画面に表示し、選択すると `/chat/stream` に `message_origin.kind="options_widget"` 付きで回答メッセージを送り、`/widgets/state` で選択を保存する。これは実装済みで動作する経路だが、対象はチャットの選択肢質問であり、ランタイムの権限承認カードではない。

### UIミラーリングについて（例外の明記）
- `protocols/UI.md` には、スマホ画面をタッチパネル付きガジェット（M5Stack StopWatch、ESP-Mosaico）へストリーミングし、タッチをスマホへ返す仕組みがある。理論上はスマホ側の承認カードを映してタップする形が考えられるが、これはSDKの承認機能ではなく画面ミラーの流用であり、タッチパネル付きの特定ボード前提・Androidではアクセシビリティサービスの有効化が必要・iOSではアプリ内注入不可（HID経由のみ）等の制約がある。画面もボタンも持たない ESP32-S3 Supermini の最小構成では使えない。未検証。

## 未確認・残余
- Supermini移植差分、esp32/simulator のLinux動作は今回未確認（承認が No-Go のため、着手条件を満たさない）。
- SDKは予告なく変更されうる前提（Gadget SDK Terms）。将来 approvals を解決するAPIが追加されれば結論は変わりうる。現行main（2026-11-29時点）での結論である。

## 次の選択肢
1. 仕様を「状態表示＋選択肢質問への回答」に縮小してプロジェクト化する（音声なしで成立）。
2. 承認はスマホの通知／アプリのカードで行う前提で、ガジェットは「承認待ちが来たことの通知（snapshot自前パース＋LED／ブザー）」専用にする（表示のみ、解決はスマホ）。
3. 公式SDK経路を終了し、当初案（自作GATTリレー等）に戻すか保留する。
