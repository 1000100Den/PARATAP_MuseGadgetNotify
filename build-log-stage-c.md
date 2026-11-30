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

## display2 実機確認（2026-12-01）
- 写真09-pending-banner-red.jpg：赤帯＋白文字「PENDING: 1」を確認。色参照（写真08）で確定した BGR 順序への対処（このバックエンドのみ格納値 0x1F00 を直接指定）が実機で正しく効いた。
- 段階Cの画面表示はこれで完了。残る段階C項目はブザー（本人の決定で保留中）とスヌーズ用ボタン・通知ポリシー。

## touchprobe：タッチ版判別の診断ビルド

### 目的と設計根拠

- 目的：実機 ESP32-2432S024 のタッチ版（R版＝抵抗膜 XPT2046／C版＝静電容量 CST816S・CST820／N版＝タッチなし）を判別する。スヌーズ入力は「タップした事実」だけでよいので、座標は読まず押下信号だけを監視する（調査の詳細は `research/stage-c-touch-snooze.md` 案A）。
- 対象は esp32-2432s024 バックエンドのみ。変更は `sdk/esp32/main/led_status.c` に閉じている（プローブ本体は `CONFIG_HOMEHUB_LED_BACKEND_ESP32_2432S024_ILI9341` ガード内。他バックエンド向けには i2c_master.h の include が増えるだけで挙動不変）。approval_watch と保留バナー（PENDING 表示）は従来どおり動作する。

### ピン割り当て

| 信号 | GPIO | 設定 | 備考 |
|---|---|---|---|
| C版 RST | 25 | 出力、通常 High | 起動時に Low 10ms→High→60ms 待ちのパルスを出してから I2C を試す。R/N 版では未接続のため無害 |
| C版 SDA | 33 | I2C（ポート0、内部プルアップ有効） | R版では XPT2046 の CS だが、SPI クロックを送らない限りチップは反応しない。バスは常駐させ、プルアップが CS を非選択に保つ |
| C版 SCL | 32 | I2C | R/N 版では未接続 |
| C版 INT | 21 | 入力、内部プルアップ有効 | アクティブ Low（オープンドレイン）。R/N 版では未接続の通常 GPIO |
| R版 PENIRQ | 36 | 入力、プル設定なし | **GPIO36 は入力専用で内部プルアップ／プルダウンが無い**ため、基板側プルアップ前提でそのまま読む（コードにコメント明記）。通常 High、押下で Low |

- 競合チェック：GPIO 21／25／32／33／36 は現行 024 ファームウェアで未使用（使用中は LCD 系・BL27・BOOT0 のみ）。LCD SPI バスは変更なし（PENIRQ だけなら MISO=12 の追加も不要）。

### 判定ロジック

1. 起動時（表示初期化の直後、専用タスク `touch_probe`、優先度1）：RST パルス→I2C アドレス **0x15** をプローブ（最大3回、間隔200ms）。ACK があれば **C版候補**（verdict=CAP で確定扱い）。
2. PENIRQ(36) と INT(21) を 50ms 周期でポーリングし、3回連続で同じ値になったら確定値とする（デバウンス 150ms。C/N 版では PENIRQ が未接続でフローティングになり得るため、瞬時変化では判定しない）。
3. verdict の決定：I2C ACK あり→`CAP`。ACK なしで PENIRQ が一度でも Low になったら→`RES`（R版候補、ラッチ）。どちらも無ければ→`---`（未検出）。
4. 押下状態：PENIRQ=Low または INT=Low で `PRESS`。
5. ログ：状態が変化するたびに DIAG タグで出す。起動時はスキャン結果（`touch probe: i2c 0x15 ACK -> capacitive (C) candidate` または `no ACK`）と両ピンの初期値（`touch probe: initial PENIRQ(36)=x INT(21)=x`）を別途出す。遷移時は `touch probe: PENIRQ(36)=x INT(21)=x PRESSED/released verdict=...`。

### 画面表示の設計

- 場所：上部バー（y0..9）とタイトル（y22..37）の間の空き行 **y11..20（10行）**、接続ドット（x218..233、y6..21）を避けて **x0..211**。既存要素（上下バー、ドット、タイトル、アニメーション y42..277、保留バナー y282..305）のどれとも重ならない（static_assert でタイトルとの非重なりを保証）。
- 内容：pixel_font 1倍・左寄せで1行 `TCH:<判定> <押下> 36:<H/L> 21:<H/L>`（例：`TCH:CAP PRESS 36:H 21:L`、`TCH:--- UP 36:H 21:H`）。通常は白文字／黒背景、**押下中は緑背景／黒文字に反転**するので、離れた場所からでも押下が目視できる。緑・白・黒はこのパネルの BGR 入れ替わり（display2 の色問題）の影響を受けない色だけを選んだ。
- 描画方式：専用バッファ（212×10）＋`s_lcd_lock` で描く（画像描画と同じ流儀。`s_bar_buf` は LED タスク専有なので使わない）。画像表示中はスキップし、アニメーション復帰後に再描画する。保留バナーの dirty 描画経路には一切触れていない。

### ビルド・検証

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。「No SDK token」警告は想定内。sdkconfig は display2 から不変。
- 混入確認：strings で `touch probe:` を含む DIAG ログ文字列3件、`PENDING: %d` 1件、DIAG の `approvals.snapshot pending=%u recent=%u` 1件を確認（プローブ追加とバナー・購読の残置を両立）。
- 成果物：`firmware/stage-c-touchprobe/muse-gadget.bin`（1,708,032 bytes、md5 `2941a42c10626a8d5c87d2b6cf2f2f8d`、署名済み）。display2（md5 `b4aaecf7...`）と異なることを確認済み。過去の成果物は上書きしていない。
- フラッシュはしていない。実機での確認手順：
  1. アプリ単体書き込み（手順は従来どおり）→起動する。
  2. 起動直後の画面上部（タイトル「Muse」の上）に出る1行表示 `TCH:...` を見る。あわせてシリアルログの `DIAG: touch probe:` で始まる2行（I2C スキャン結果と初期ピン値）を送る。
  3. 画面を数秒間押し続け、その状態で画面表示（`PRESS` 表示と緑反転、`36:`／`21:` の H/L）を写真で撮るか文字で伝える。離した状態で `UP` に戻ることも確認する。
  4. 返してもらう情報：①起動ログの DIAG 2行、②押したときの表示（写真可）、③離したときに表示が戻ったか。これで R／C／N の判定と「タッチ検出が実際に効くか」が確定する。
  5. ついでに保留バナー（承認発生時の `PENDING: n` 赤帯）が従来どおり出ることも確認する。

## touchprobe 実機結果（2026-12-01）：R版（抵抗膜）と確定
- 起動時：`DIAG: touch probe: i2c 0x15 no ACK (bus: ok)`、`PENIRQ(36)=1 INT(21)=1 released verdict=---` → 静電容量コントローラなし。
- 押下時：`PENIRQ(36)=0 INT(21)=1 PRESSED verdict=RES`、解放時：`PENIRQ(36)=1 released verdict=RES`（ラッチ維持）。
- 結論：実機は R 版（XPT2046 抵抗膜）。PENIRQ（GPIO36）の監視だけでタップ検出ができ、座標ドライバなしでタッチスヌーズが実装可能。

## snooze1：タッチスヌーズ入り本実装

### 仕様（正本は docs/notification-policy.md）

- 保留中は赤バナー「PENDING: n」を常時表示（display2 の挙動を継承）。
- 保留中に画面をタップすると10分間のスヌーズ。スヌーズ中はバナー領域に暗色の帯＋白文字で「SNOOZED m:ss」（残り時間カウントダウン）を表示。
- スヌーズ解除は3通り：①10分経過（時間切れ）、②pending が 0 になった（全解消）、③pending 件数が増えた（新規承認）。いずれも赤バナー表示へ戻る（②は帯自体が消える）。
- pending=0 のときのタップは無視。スヌーズ中のタップも無視（延長・解除はしない）。

### 実装設計（`sdk/esp32/main/led_status.c`、esp32-2432s024 のコードパスのみ）

状態管理は既存の `s_alert_count` と同じ流儀に揃えた：共有状態は `s_mutex` ガード、描画は LED タスク専有（`s_bar_buf`）。

- **状態遷移の置き場所**：スヌーズの残り時間消化と解除判定は LED タスク側の新関数 `led_alert_step(count, count_dirty)` に集約した。LED タスクは毎ループ（接続中は約200ms周期）この関数を呼び、「いま帯に何を出すべきか」（なし／PENDING／SNOOZED＋残り秒）を決めて、表示内容が変わったときだけ再描画する。カウントダウンは残り秒が変わるたび（＝1秒ごと）に再描画される。従来の `s_alert_dirty` 消費は `count_dirty` としてこの関数に取り込み、画像表示からの復帰時（show_animation の re-dirty）も従来どおり再描画される。
- **スヌーズ状態**：`s_snooze_until_us`（esp_timer 時刻、0＝スヌーズなし）と `s_snooze_last_count`（前回ステップ時点の件数）を `s_mutex` ガードで保持。解除判定は step 内で「count==0 → 全解消」「count > last_count → 件数増加」「now >= until → 時間切れ」の順に評価し、理由を DIAG ログに残す。件数増加の基準を「スヌーズ開始時の件数」ではなく「前回ステップの件数」としたのは、保留が一部解消された後に新しい承認が来た場合（例：3→2→3）も新規到着として検出するため。
- **タップ判定**：touchprobe の PENIRQ 監視を流用し、専用タスク `touch_snooze`（優先度1、50ms ポーリング＋3回一致＝150ms デバウンス）に置いた。150ms 以上安定した押下への遷移でタップ1回とし、押下が続く間は再発しない（解放→再押下が必要）。タップ処理 `snooze_on_tap()` は `s_mutex` 下で「pending=0 なら無視／スヌーズ中なら無視／それ以外は開始（期限＝現在＋600秒、last_count＝現在件数）」を判定し、開始・無視の両方を DIAG ログに残す。touchprobe の TCH デバッグ表示・I2C プローブ・INT/RST 監視は全て除去した（実機は R 版と確定済みのため PENIRQ のみ）。
- **表示仕様**：描画は `led_hw_draw_alert()` を `led_hw_draw_banner(mode, count, remain_s)` に一般化。PENDING は従来どおり（このボードでは背景に実測済み格納値 0x1F00、文字は白）。SNOOZED は背景が暗グレー（lcd_px で {0x30,0x30,0x30}：等チャンネルなのでこのパネルの BGR 入れ替わりの影響を受けない）、文字は白、pixel_font 2倍で「SNOOZED m:ss」を中央表示。残り秒は切り上げで、開始直後は 10:00、最後は 0:01 まで表示して時間切れで赤バナーに戻る。
- **変更範囲**：`led_status.c` のみ。他バックエンドの表示経路は step 関数が従来の dirty 描画と等価に振る舞い（スヌーズ部分は 024 ガード内）、approval_watch・購読・件数結線は無変更。

### ビルド・検証

- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
- 結果：**成功**（exit 0）。「No SDK token」警告は想定内。sdkconfig は display2／touchprobe から不変。
- 混入確認：strings で `SNOOZED %d:%02d`（1件）、`PENDING: %d`（1件）、`snooze:` で始まる DIAG ログ6種（start／tap ignored×2／end×3理由）を確認。touchprobe の残滓（`touch probe:`、`TCH:%s`）は0件。購読の DIAG `approvals.snapshot pending=%u recent=%u` も残存（1件）。
- 成果物：`firmware/stage-c-snooze1/muse-gadget.bin`（1,708,032 bytes、md5 `37b48f921dda83571a01d1f371034aef`、署名済み）。display2（md5 `b4aaecf7...`）・touchprobe（md5 `2941a42c...`）の双方と異なることを確認済み。過去の成果物は上書きしていない。
- フラッシュはしていない。実機での確認手順：
  1. アプリ単体書き込み（手順は従来どおり）→起動する。保留ゼロでは帯が出ないこと（従来どおり）。
  2. **スヌーズ開始**：承認を発生させて赤帯「PENDING: 1」が出た状態で、画面をタップ（0.5秒ほどしっかり押して離す）する。帯が暗グレーの「SNOOZED 10:00」に切り替わり、ログに `DIAG: snooze: start (tap) pending=1 duration=600 s` が出ること。
  3. **カウントダウン進行**：そのまま数十秒待ち、「SNOOZED 9:5x」のように残り時間が減っていくこと。スヌーズ中にもう一度タップしても表示が変わらず、ログに `snooze: tap ignored (already snoozed, ...)` が出ること（延長されない）。
  4. **件数増加での即解除**：スヌーズ中にもう1件承認を発生させる（プッシュ等を2件分ける、または別の承認操作）。snapshot の到着とほぼ同時に赤帯「PENDING: 2」に戻り、ログに `snooze: end (pending increased to 2)` が出ること。
  5. **解消での終了**：再度タップしてスヌーズに入ってから、保留を全て解消する。帯が消えて通常表示に戻り、ログに `snooze: end (all pending resolved)` が出ること。
  6. **pending=0 でのタップ無視**：保留がない状態でタップし、表示が変わらず、ログに `snooze: tap ignored (no pending approvals)` が出ること。
  7. **時間切れ（10分）**：その場で10分待てば、スヌーズ満了で赤帯に戻り、ログに `snooze: end (expired after 600 s)` が出ることを確認できる。待たない場合は後日、日常使用の中で「スヌーズしたまま放置した保留が約10分後に赤帯で再表示される」ことと上記ログで確認すればよい（他の項目と独立に後追い確認できる）。

## snooze1 実機確認（2026-12-01、途中経過）
- 確認1：保留ゼロで帯が出ないことを確認。
- 確認2：承認発生で赤帯が出た後、タップで暗グレー帯＋カウントダウン（SNOOZED）へ切り替わることを確認。
- 確認3：スヌーズ中に2件目の承認を発生させると、件数が2に増えた時点でスヌーズが解除され、赤帯「PENDING: 2」に戻った。
- 確認4：両方の承認を解消すると帯が消えた。
- 未確認（軽微）：スヌーズ中の再タップで延長されないこと、保留なしタップの無視、10分の時間切れ。時間切れは日常使用での後追い確認とする。
- 確認A（保留なしタップ）：`DIAG: snooze: tap ignored (no pending approvals)` を確認。画面無反応が正。
- 確認B（スヌーズ中の再タップ）：8:40:00にタップしてスヌーズ開始、約30秒後の再タップでカウントダウンは 10:00 に戻らず、`DIAG: snooze: tap ignored (already snoozed, 561 s left)` を確認。
- 確認C（時間切れ）：10分放置で赤帯へ復帰したことを確認。
- これで snooze1 の確認項目は全て完了。なお確認B/Cで使った承認カードのプッシュは実行側プロセスが再起動で中断され未反映だったため、記録はこの後に再プッシュした。
