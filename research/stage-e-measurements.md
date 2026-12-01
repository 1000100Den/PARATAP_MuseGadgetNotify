# 段階E 実測メモ（作業中インジケータ）

## 第1回（2026-12-01、statusprobe、ログ stage-e-log-20261201-0951.txt）
- 購読開始直後：model_lock.updated、agent.status（activity_code=online）、task.status（status=completed）、approvals.snapshot（pending=0 recent=10）が一括で届く。
- agent.status の payload キー：activity_code, activity_text, agent_id, decoration, is_thread, session_id。
- task.status の payload キー：active_subagent_count, agent_id, is_thread, root_agent_id, session_id, status, task_id。
- その後の約10分間、agent.status／task.status は一度も来なかった。この間、サイドチャットでの往復×3と部下エージェント実行（約100秒）があった。
- 代わりに sessions.updated がユーザーのメッセージ送信に3/3で対応し、tasks.updated が部下エージェント起動時に2件届いた（payload は未読）。

## 第2回（2026-12-01、ログ stage-e-log-20261201-0956.txt）— メインチャット往復
- メインチャットの往復（09:55:14送信）で一連のイベントが届いた：
  task.status running ×2 → message.user → agent.status working → agent.status responding
  → delta.message_start／delta.text_append（返信ストリーミング）→ agent.status working
  → agent.status online → delta.message_done → task.status completed。
- ターン終了時の activity_code は idle ではなく online。
- 結論：無スコープ購読（body "{}"）の agent.status／task.status はメインチャットのセッションのライブ状態。サイドチャットのターンは sessions.updated／tasks.updated のみを発生させる。
- 副次：chat.seen（チャット閲覧）、node.connected も届く。

## 未確認
- sessions.updated／tasks.updated の payload 構造と中身（アカウント横断の活動が取れるか）。
- メインチャットから部下エージェントを起動した場合に task.status の active_subagent_count が動くか。

## 第3回（2026-12-01、statusprobe ラウンド2、ログ stage-e-log-20261201-1012.txt）
- sessions.updated の payload が判明：{change:string, session:object, session_id:string, updated_at_ms:number}。
  session の中身：archived, can_send_actions, can_send_messages, created_at, is_primary, is_thread,
  pinned, session_id, snippet, status, title, unread_count, updated_at。
  サイドチャットのターン開始時に status=running で届いた（event-extra で捕捉）。
- ターン終了を知らせる sessions.updated は観測されず（第1回・第2回とも、ターン終了後 数分間の
  ログに無し）。OFF にはタイムアウトが必要。
- tasks.updated はこの回の部下エージェント起動・完了では 0 件。第1回の2件は再現せず、
  エージェント実行の信号としては使えないと判断。
- メインチャットのターンでは sessions.updated は来ず、agent.status／task.status のみ（第2回と同型）。
- model_lock.updated の payload は {locked:bool, version:number}。
- SDK 内に sessions.updated／tasks.updated の処理は存在しない（research/stage-e-updated-events-sdk.md）。
