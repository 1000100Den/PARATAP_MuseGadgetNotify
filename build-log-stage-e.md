# 段階E ビルドログ：Muse 作業中インジケータ（WORKING 表示）

将来候補6の実装。日常使用版は snooze1 から **working1** へ更新（snooze1 の全機能を含む）。

## 設計（2026-12-01 本人採択）

- 表示：画面の空き行（上部バーの直下 y=11..20、幅212pxで接続ドットを回避）に白文字 `WORKING`（pixel_font 1倍）。承認バナー・スヌーズとは独立。
- ON 条件：①メインセッションの agent.status が作業中、または ②いずれかのセッションから sessions.updated で status=running が届いた直近120秒以内。
- OFF：①は online に戻れば即時、②は120秒更新がなければ自動消灯。購読の切断・再接続時は全消灯。
- 割り切り（本人了承済み）：サイドチャットのターン終了後も最大120秒点いたままになる。数分続く長いターンでは途中で消えることがある（更新が来れば再点灯）。

## 信号の実測（statusprobe 診断版、research/stage-e-measurements.md）

- 無スコープ購読の agent.status／task.status はメインセッション専用。ターン終了は idle ではなく online で届く。
- sessions.updated がアカウント横断の信号（payload.session.status）。ターン開始時に running で届くが、終了を知らせる更新は観測されず、OFF はタイムアウト方式とした。
- tasks.updated は信号として不採用。

## 実装

- approval_watch.c：agent.status から main busy を導出（activity_code 優先、online／idle 以外は busy。無ければ status を広い終端集合で判定）。sessions.updated の深さ2..3の status に running があれば side 期限を now＋120秒に更新。watch タスクの250msループで合成 busy を再計算し、変化時のみ led_status_set_agent_busy() を呼ぶ（DIAG に `busy: on/off`）。診断専用だった status-event／event-extra／deep keys の出力は撤去。
- led_status.c/.h：led_status_set_agent_busy(bool) を追加（set_alert_count と同型）。ESP32-2432S024 バックエンドのみ、空き行に WORKING を描画。追加メモリは静的変数のみ。

## 受け渡し前レビュー

- 独立レビューで描画の字形計算ミス（グリフ列の取り違えで文字が崩れる）を検出。1行修正し、実フォント表でのホスト模擬描画で "WORKING" が判読できることを確認してから再ビルドした。
- 成果物：firmware/stage-e-working1/muse-gadget.bin、md5 `43293a23fbc905daf139f565f236ce7e`

## 実機確認（2026-12-01、本人確認＋ログ research/stage-e-log-20261201-1037.txt）

1. メインの往復：WORKING 点灯 → 返信終了で消灯。ログでも busy: on（90.0s）→ off（95.9s）を確認。
2. サイドの往復：点灯 → 約120秒後に消灯。ログでは on（142.9s）→ off（262.9s）で差は120.0秒。
3. 回帰（承認バナー／スヌーズ）：pending=1 で赤帯表示（441.6s）→ タップで SNOOZED（446.0s、snooze: start ログ）。初回テストではスヌーズ中に2件目の承認が発生せず「件数増加で解除」は未実施と切り分け。再テストで承認を順番に2件発生させ、スヌーズ解除→赤帯 PENDING: 2 復帰→2件とも承認で帯消灯まで確認完了。
