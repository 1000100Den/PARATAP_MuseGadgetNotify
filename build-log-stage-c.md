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

### 実機確認結果（2026-12-01、本人）

- 確認ポイント1〜4は概ね達成：保留ゼロでバナーなし、保留発生で `PENDING: 1` 表示、解消で消去、他要素の乱れなし。
- ただし「帯の色が青に見える」との報告あり（赤の指定のはず）。→ display2 で切り分けを実施。

## display2：バナーの色（青く見える件）の切り分け

### 全量対比の結果：コード上の相違なし

`sdk/esp32/main/led_status.c` の全描画経路と `led_hw_draw_alert` を、色の生成・バッファ・転送で対比した：

| 経路 | 色の生成 | バッファ | 転送 |
|---|---|---|---|
| 上下バー（`led_hw_set_color`） | `lcd_px(to_full_scale(c))` | s_bar_buf | `lcd_draw` |
| 接続ドット（`lcd_draw_dot`） | `lcd_px(to_full_scale(COLOR_GREEN))` | s_bar_buf | `lcd_draw` |
| タイトル（`led_hw_set_title`） | `lcd_px({0xff,0xee,0xde})` | s_bar_buf | `lcd_draw`（8行ストライプ） |
| アニメーション | `lcd_from_be(palette[i])`（パレットは BE 格納。生成コメント `#181429`→`0xa518` が規約の裏付け） | s_anim_buf | `lcd_draw` |
| バナー（`led_hw_draw_alert` L939〜942） | `lcd_px(to_full_scale(COLOR_RED))`／`lcd_px({0xff,0xff,0xff})` | s_bar_buf | `lcd_draw`（8行ストライプ） |

- パネル初期化（MADCTL は MX ミラーのみ、`rgb_ele_order=RGB`）は全経路共通。`lcd_px`／`lcd_from_be`／`happy_anim_palette` は上流から無変更（git diff で確認）。バナーは display1 で追加された唯一の色の新規利用箇所だが、変換は既存経路と同一。
- display1 の実バイナリ（`sdk/esp32/build-esp32-2432s024/muse-gadget.bin`、成果物と md5 一致）の逆アセンブルでも確認：バナーの bg は定数 `0x00F8` に畳み込まれており、`led_hw_set_color` が COLOR_RED（全スケール {255,0,0}→ネイティブ RGB565 `0xF800`）に対して生成する格納値と一致する。バナーのコード内に青の格納値 `0x1F00` は存在せず、バナーが青いピクセルを書く経路自体がない。描画座標も y=282..306 で仕様どおり。

### 結論と次の手

- 「バナーだけ色の渡し方が違う」という仮説は、ソース・機械コード・パネル設定の全レベルで否定された。推測に基づくコード変更は行わず、display2 のビルドは見送った（変更すべき相違が無いため）。
- 残る可能性はコード外：①下部バー（状態色）など隣接要素との見間違い／観察条件、②実行時にバナー領域へ別経路が上書きしている、③個体側の色再現の癖（ただしバー／アバターが正常なため可能性は低い）。
- 切り分けの推奨：次にバナーが出たときに写真で記録する（段階Aの色確認と同じ方式）。写真でも青い帯が写る場合は、`lcd_px` で作った純色（赤／緑／青／白）の参照帯をバナー位置に描く診断ビルドで、パネル側の色対応を直接測る。

### 写真での確定（2026-12-01）

- 実機写真 `docs/board-photos/07-pending-banner-blue.jpg` で、バナーは青く写ることが確定した（主観の見間違いではない）。コード対比では相違が無いため、推測で直さず色参照の診断ビルドで実測する。

## colorref：色参照の診断ビルド

### 内容

- `sdk/esp32/main/led_status.c` に `led_hw_draw_alert_colorref()` を追加（`CONFIG_HOMEHUB_LED_BACKEND_ESP32_2432S024_ILI9341` ガード内のみ）。`led_hw_draw_alert()` は、このボードでは pending>0 のときに通常のバナー（`PENDING: n`）の代わりに色参照を描く。他ボードのコードパスは不変。
- 色参照はバナー領域（y=282..306、全幅240）を縦4分割（各60px幅）し、左から順に下表の4通りで塗る。各帯の中央に pixel_font 2倍で番号（1〜4）を白で描く。pending=0 で帯が消える挙動と DIAG ログは従来どおり。
- raw 値の2帯は、描画バッファ `s_bar_buf` への uint16 直接代入で実現した（特別な経路は不要だった）。

### 4帯の対応表

| 番号 | 色の作り方 | バッファ格納値 |
|---|---|---|
| 1 | `lcd_px({255,0,0})`（現行バナーの赤の作り方。display1 のバナーは `lcd_px(to_full_scale(COLOR_RED))` ＝これと同一） | 0x00F8 |
| 2 | raw の uint16 値 `0xF800` を直接書く（ネイティブ RGB565 の赤、そのまま） | 0xF800 |
| 3 | raw の uint16 値 `0x00F8` を直接書く（バイトスワップした赤、そのまま） | 0x00F8 |
| 4 | `lcd_px({0,0,255})`（青の作り方） | 0x1F00 |

- 読み方：写真で帯1と帯3は同じ色になるはず（格納値が同一）。帯1が青く写るなら、パネル側は格納値 0x00F8 を青として表示していることになり、`lcd_px` の二重スワップ前提（パネルはハイ Byte 先行）と実パネルの解釈が食い違っている、という切り分けになる。帯2（0xF800）が赤く写れば、修正は「格納値をネイティブ順にする」方向で確定できる。

### ビルド・検証

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。「No SDK token」警告は想定内。
- 混入確認：DIAG ログ文字列 `approvals.snapshot pending=%u recent=%u` が残存（strings で1件）。`PENDING: %d` は strings で0件だが、これは本ボードでは count>0 が色参照側へ早期 return するため、コンパイラがテキスト描画側の snprintf をデッドコードとして除去した結果（display1 では1件）。オブジェクトの逆アセンブルで literal pool に raw 定数 0xF800／0x00F8 の混入を確認済み。
- 成果物：`firmware/stage-c-colorref/muse-gadget.bin`（1,708,032 bytes、md5 `090b29716416c2367b7637f58c7db96e`、署名済み）。display1（md5 `d79c6bf5...`）と異なることを確認済み。過去の成果物は上書きしていない。
- フラッシュはしていない。実機での確認ポイント：
  1. 保留ゼロでは帯が出ないこと。
  2. 承認を発生させると、バナー位置に番号付きの4帯が出ること。その状態を写真で記録する（帯ごとの色を写真で判定する）。
  3. 承認を解消すると帯が消えること。

### 色参照の実測結果（2026-12-01、写真 `docs/board-photos/08-colorref.jpg` で確定）

| 番号 | 色の作り方 | バッファ格納値 | 写真での色 |
|---|---|---|---|
| 1 | `lcd_px({255,0,0})`（現行バナーの赤の作り方） | 0x00F8 | **青** |
| 2 | raw `0xF800`（ネイティブ RGB565 の赤） | 0xF800 | **赤** |
| 3 | raw `0x00F8`（バイトスワップした赤） | 0x00F8 | **青**（帯1と一致） |
| 4 | `lcd_px({0,0,255})`（青の作り方） | 0x1F00 | **赤** |

- 結論：この個体のパネルは、`lcd_px` の想定と赤／青が入れ替わって表示される（BGR 順序）。display1 のバナーが青く出たのはこのためで、コード経路の相違ではなかった（先の全量対比の結論と整合）。
- 赤を出すには格納値 `0x1F00`（帯4＝lcd_px が青として作る値）が必要と実測で確定した。なお帯2（raw 0xF800）も赤になるが、これは R チャンネルが対称位置にあるためで、緑を含む色では lcd_px と等価にならない。バナーは純赤のみが対象なので、実測で赤になる 0x1F00 を直接指定する方式を採った。

## display2（改）：バナー背景色の修正

### 変更内容（`sdk/esp32/main/led_status.c`、esp32-2432s024 のコードパスのみ）

- 色参照の診断分岐を削除：`led_hw_draw_alert_colorref()` 関数と、`led_hw_draw_alert()` 内の colorref への分岐を除去し、通常の `PENDING: n` バナー表示に戻した。
- バナー背景色を、このバックエンド（`CONFIG_HOMEHUB_LED_BACKEND_ESP32_2432S024_ILI9341`）では格納値 `0x1F00` を直接指定するよう変更（他バックエンドは従来どおり `lcd_px(to_full_scale(COLOR_RED))`）。コードには根拠コメントを付けた：このパネルは BGR 順序で lcd_px の赤（格納値 0x00F8）が青に出るため、実測（`docs/board-photos/08-colorref.jpg`）で赤になる格納値を直接指定する旨。文字色（白）は不変。

### ビルド・検証

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。「No SDK token」警告は想定内。
- 混入確認：strings で `PENDING: %d`（1件、colorref ではデッドコード除去で0件だったものが復活）と DIAG ログ `approvals.snapshot pending=%u recent=%u`（1件）を確認。
- 成果物：`firmware/stage-c-display2/muse-gadget.bin`（1,708,032 bytes、md5 `b4aaecf7f21b24150753e0127cfc1c0c`、署名済み）。display1（md5 `d79c6bf5...`）・colorref（md5 `090b2971...`）の双方と異なることを確認済み。過去の成果物は上書きしていない。
- フラッシュはしていない。実機での確認ポイント：
  1. 保留ゼロではバナーが出ないこと。
  2. 承認を発生させると、バナー位置に**赤帯**＋白文字で `PENDING: 1` が出ること（写真で色を確認できると確実）。
  3. 承認を解消するとバナーが消えること。
