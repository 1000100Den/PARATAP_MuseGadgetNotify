# 段階E調査：sessions.updated／tasks.updated の SDK 内での扱い

調査日：2026-12-01
対象：`~/workspace/PARATAP_MuseGadgetNotify/sdk/` 配下の全実装（esp32、linux、python、apps、テスト、フィクスチャ、ドキュメント）。ビルド成果物ディレクトリを除く全文検索＋主要クライアントのイベント振り分けコードの通読。

## 結論（確定）

**`sessions.updated` と `tasks.updated` は SDK のどこにも現れない。** コード、テスト、フィクスチャ、コメント、ドキュメントのいずれにも無い。唯一の出現は自作の診断コード `esp32/main/approval_watch.c` のコメント（ラウンド2で自分たちが書いたもの）のみ。

したがって、この2イベントは **SDK の想定外のイベントであり、payload の意味はサーバ側のみが知る**。SDK クライアントから意味を読み取ることはできない。ガジェット側で構造ダンプを取る実測が、形を知る唯一の手段になる。

## 根拠

### 1. 文字列の出現箇所

- `sessions.updated`：`esp32/main/approval_watch.c:61`（自作コメント）のみ。
- `tasks.updated`：`esp32/main/approval_watch.c:61` と `:354`（いずれも自作コメント）のみ。
- `.updated` という接尾辞で探しても、SDK 全体で無関係の `result.updated_ms`（`esp32/docs/avatar-sources.md:88`、アバター画像の更新時刻フィールド）しか出てこない。`.updated` 接尾辞でイベントを汎用処理するコード（endswith 等）も存在しない。

### 2. イベント振り分けは「既知の名前への完全一致」のみ

- ESP32 `esp32/components/muse/muse_chat_session.cpp`：処理するのは `agent.status`、`task.status`（L1842、L1956）、`message.assistant`（L1964）、`approvals.snapshot`（L2119）、`widget.state_updated`（L2146）、`delta.message_start／text_append／message_done`（L2187-2190）。未知のイベント名に対する分岐はなく、一致しなければ素通りする。
- Linux `linux/src/musegadget/muse_turn.py`：`_STATUS_EVENTS = ("agent.status", "task.status")`（L51）で、それ以外の状態イベントは扱わない。
- つまり SDK クライアントは、この2イベントが流れても **無言で捨てる** 設計である。

### 3. フィクスチャの実例

- 唯一の完全なワイヤフィクスチャ `esp32/tests/apps_vm_chat_harness.c` に現れるイベント名は `agent.status`、`task.status`、`approvals.snapshot`、`message.assistant`、`message.user`、`delta.message_start／text_append／message_done` のみ。`sessions.updated`／`tasks.updated` の実例は無い。

## 参考（ついでに分かったこと）

- 実機ストリームで同じく観測された `model_lock.updated` も SDK 内に一切現れない（`model_lock` で検索してゼロ件）。`.updated` 系はまとめて SDK の契約外とみられる。
- 対照的に `sessions.updated` がユーザーのメッセージ送信に 3/3 で対応したという実測（research/stage-e-measurements.md）は、サーバが「セッション一覧に変化があった」ことを通知しているという名前からの推測と矛盾しないが、payload に何が入っているかは SDK からは裏付けられない（推測の域を出ない）。
