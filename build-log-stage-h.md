# 段階H ビルドログ：表示情報の追加（第1弾）

目的：購読ストリームで既に取得できている Muse の状態情報のうち未活用だったものを画面に出す（検討の経緯と候補評価は research/stage-h-display-survey.md）。第1弾は grade 高の4件。対象ボードは ESP32-2432S024（横向き・縦向き共通のコードで、追加表示は主に横向きの余白を活かす）。

## 実装内容（変更は main/ の3ファイルのみ）

- `approval_watch.c`：状態の受け渡しを拡張。agent.status の activity_code をフェーズへ写像（responding→REPLYING、thinking／researching／planning／processing／generating／executing／listening／speaking は同名、未知のコードは WORKING。status 文字列のみで判定した場合は WORKING）。aw_busy_update は (main busy, side busy, phase) の組が変わったときだけ setter を呼ぶ形に変更（合成 busy の DIAG ログは従来どおり遷移時のみ）。サイドの120秒保持と250ms再評価は不変。
- `led_status.h`：`led_status_set_agent_busy(bool)` を廃止し、`led_status_set_agent_state(main, side, phase)` と `led_agent_phase_t`（11値）を新設。
- `led_status.c`：
  - WORKING帯：文言を合成する形に変更。main 時は「フェーズ語＋（side 時は +SIDE）＋経過」、side のみ時は「SIDE＋経過」。経過は合成 busy が ON になった時点から（出所だけの変化ではリセットされない）。テキストが変わったときだけ再描画するので、busy 中は1秒毎に更新される。幾何（Y=11、H=10、幅はドットの手前まで）は不変。
  - PENDINGバナー：文言に経過を併記「PENDING: n +m:ss」。経過は件数が0から正になった時点からの backlog 年齢で、件数増減では数え直さず、全解消でリセット。スヌーズ中は従来どおり「SNOOZED m:ss」のみ（内部の経過計測は継続）。024以外のバックエンドでは従来文言のまま。
  - 経過の表記は m:ss（1時間以上は h:mm:ss、99:59:59 で頭打ち）。SNOOZED の既存表記に揃え、分はゼロ埋めしない。
  - 経過の起点は LED タスクが状態変化を観測したステップで、実時刻とのずれは最大で LED ループ1周期（接続時200ms周期）。

## ビルドと検証

- 横向き（esp32-2432s024-landscape）・縦向き（esp32-2432s024）ともビルド成功。アプリイメージは各 1,708,032 バイト（0x1a1000）。両ビルドとも SDK トークンは空（従来どおり書き込み後にコンソールで投入）。
- バイナリ内にフェーズ語（REPLYING／RESEARCHING 等）と新文言フォーマット（`PENDING: %d +%s`）が含まれることを確認。
- 独立レビュー（設計仕様5項目との全量対比）を実施し、全項目一致・不一致なし。あわせて段階Fスナップショットとの diff で、変更が上記3ファイルのみで、画面幾何・スヌーズ状態機械・タッチ監視・既存 DIAG 項目が不変であることを確認済み。
- 受け渡しバイナリ：`firmware/stage-h-display1/muse-gadget.bin`（横向き、md5 `86c6ee1ee5a80d0e2638cfe660a98a76`）。

## 実機確認（本人の環境、期待値と実測値の対比で報告）

1. 作業中表示：メインで作業すると帯に「WORKING 0:00」から秒が進む。返信生成中は「REPLYING」に切り替わる（観測できれば）。サイドチャットの作業だけの間は「SIDE」、両方動いている間は「+SIDE」が付く。作業が終わると帯が消える。
2. 保留表示：承認を発生させると「PENDING: 1 +0:00」から経過が進む。2件目を足しても経過は数え直されない。全て承認するとバナーが消え、次に発生したときは経過が 0:00 から始まる。
3. スヌーズ回帰：タップで「SNOOZED 残り m:ss」になる（経過は出ない）。件数増加で即解除され、赤バナー＋経過表示に戻る。
4. 回帰全般：名前・ドット・アニメーション・横向きの向きが段階F時点と変わらないこと。
