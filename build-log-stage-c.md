# 段階C ビルドログ（通知の本実装）

## display1：保留件数の画面表示（警告バナー）

### 調査：現行の表示経路（esp32-2432s024、CONFIG_HOMEHUB_DISPLAY=y）

- 描画は `sdk/esp32/main/led_status.c` の LCD セクション。240×320 ILI9341（SPI2、BL=GPIO27）。レイアウトは上部バー（10行＝状態色）／下部バー、アニメーション（happy_anim 56×59セル×4倍＝224×236px、x=8..232、y=42..278）、タイトル（y=22..38、中央）、接続ドット（右上16×16、接続時）。
- テキスト／数字描画あり：`pixel_font`（5×8、ASCII 0x20..0x7E）をタイトル描画 `led_hw_set_title()` が最大2倍で描く。数字もそのまま描ける。
- 未使用の空き領域：アニメーション下端（y=278）と下部バー（y=310）の間の32行。タイトル（上部）・ドット（右上）・上下バーと一切重ならない。
- スレッド安全性の既存パターン：タイトルは「セッタが `s_mutex` 下で文字列＋dirtyフラグを置き、LEDタスクが `s_bar_buf`（LEDタスク専有）で描く」方式。approval_watch の集計はセッションタスク（Noise のコールバック）で走るため、同じ方式で結線するのが最小かつ安全と判断した。

### 表示方式の決定

- **警告バナー**：全幅×24行の帯を y=282..306（アニメーション下、4行空けて下部バーの上）に描く。背景は状態色体系の赤（COLOR_RED を全スケール化）、文字は白の pixel_font 2倍で `PENDING: n` を中央表示。件数が増えて幅が要る場合はタイトル方式に倣い倍率を1倍まで落とす。
- 選定理由：①既存要素（状態バー＝接続状態、タイトル＝エージェント名、ドット）と競合しない、②数字が描けるため件数そのものを示せる、③パネルは描画保持型なので静的表示で視認性が保てる（点滅不要）。
- pending=0 でバナーは黒に戻り消える。snapshot のたびに（値が変わった場合のみ）dirty が立ち、LEDタスクが再描画する。parse failed の snapshot では表示を変えない（前回値を保持）。
- 画像表示中（led_status_draw_rect の image mode）はタイトルと同様に描画をスキップし、アニメーション復帰時（led_status_show_animation）に再描画する。

### 変更ファイル

| ファイル | 変更 |
|---|---|
| `sdk/esp32/main/led_status.h` | `led_status_set_alert_count(int)` の宣言を追加（Any task、表示バックエンド以外は無視） |
| `sdk/esp32/main/led_status.c` | `s_alert_count`／`s_alert_dirty`（s_mutex ガード）、セッタ（値が変わったときだけ dirty）、LEDタスクでの dirty 消費、`led_hw_draw_alert()`（CONFIG_HOMEHUB_DISPLAY 内、s_bar_buf のストライプ描画）、バナー定数 `LCD_ALERT_Y/H`＋アニメーションとの重なり static_assert、show_animation での再 dirty |
| `sdk/esp32/main/approval_watch.c` | snapshot の集計成功時に `led_status_set_alert_count(pending)` を呼ぶ。DIAG ログ（pending/recent、構造ダンプ）は従来どおり残置 |
| `sdk/esp32/main/epaper_status.c` | リンク互換のための no-op スタブ（e-paper の挙動は不変） |
| `sdk/esp32/main/matrix_status.c` | 同上（matrix の挙動は不変） |

変更は esp32-2432s024 の表示コードパスと main/ 側に閉じており、他ボードの挙動は変えていない（他バックエンドではセッタは値を保持するだけで描画しない／スタブは no-op）。

### ビルド・検証

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。「No SDK token」警告は想定内。sdkconfig は diag9 から不変。
- 混入確認：strings で `PENDING: %d`（1件）と `approvals.snapshot pending=%u recent=%u`（1件、DIAG ログ残置）を確認。
- 成果物：`firmware/stage-c-display1/muse-gadget.bin`（1,708,032 bytes、md5 `d79c6bf5b82e31ad0fb6cf65820d19e6`、署名済み）。diag9（md5 `123efae9...`）と異なることを確認済み。過去の diag は上書きしていない。
- フラッシュはしていない。実機での確認ポイント：
  1. 起動→購読成立後、保留ゼロならバナーが出ないこと。
  2. 承認を発生させると（B2 と同じ手順）、snapshot の `pending=1` とほぼ同時に画面下部（アニメーションの下）に赤帯＋白文字で `PENDING: 1` が出ること。
  3. 承認を解消すると `pending=0` の snapshot でバナーが消えること。
  4. 上下の状態バー、タイトル（エージェント名）、接続ドットの表示が従来どおりであること。
