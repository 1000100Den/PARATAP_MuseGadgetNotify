# 段階A ビルドログ（VM側）

- 開始：2026-11-30 17:38 JST頃
- 担当：ビルド環境構築（部下エージェント）
- 目的：Muse Gadgets SDK 標準ファームウェア（esp32-2432s028 プロファイル、トークンなし）がこのVMでビルドできることの確認

## 事前確認（期待値と実測値）
| 項目 | 期待 | 実測 |
|---|---|---|
| ディスク空き | ESP-IDF＋ツールチェーン（数GB）に十分 | 146GB空き（/dev/mapper/rv 150GB中）→ 十分 |
| python3 | あり | 3.12.3 ✅ |
| cmake | あり | 3.28.3 ✅ |
| git | あり | 2.43.0 ✅ |
| ninja（システム） | あり | **なし**（command not found）。ESP-IDF の install.sh が専用ツール一式（ninja含む）を ~/.espressif 等へ導入する想定で進める |

## 進行記録
- 17:38 事前確認完了。SDK clone を開始。
- SDK clone 自体は完了（`sdk/`、73MB、HEAD は d47b5746c8f8707ddae14083b9391a5469d1a53b と表示された）。
- **中断（セキュリティチェック）**：clone の実行結果が実行リスクチェックに抵触した旨のシステム通知を受けた。これにより、取得した SDK の内容を実行する操作（ESP-IDF のインストール、board.sh 等のスクリプト実行、ビルド）は、ユーザーの明示的な承認があるまで行わないことになった。
- 未実施：ESP-IDF v6.0.3 の取得・install.sh esp32、esp32-2432s028 向けビルド、.bin の生成確認。
- 次の一手：ユーザーが「取得済み SDK を使ってビルドを進めてよい」と明示的に承認すれば、ESP-IDF 取得から再開する。

## 再開（2026-11-30 17:49 JST、ユーザー承認済み）
- ユーザーが本チャットで「SDKのスクリプト実行とビルドを承認する」と明示的に承認 → 再開。
- 手順の一次確認：`sdk/esp32/AGENTS.md`（前提は ESP-IDF v6.0.3、ビルドは `tools/board.sh esp32-2432s028 build`、成果物は `sdk/esp32/build-esp32-2432s028/muse-gadget.bin`）、`devices/sdkconfig.esp32-2432s028`（esp32 / ILI9341 240x320 / 4MB / PSRAMなし / BOOT=GPIO0）を確認済み。
- トークンについて：AGENTS.md は「ビルドにトークンが必要、無しだと警告」としつつ、README の正式手順ではトークンなしビルド後にシリアル（`>sdk_token=...`）または Web Flasher で投入できる。本プロジェクトの方針どおりトークンなしでビルドする（トークンは使用しない）。
- ESP-IDF 取得開始：`git clone -b v6.0.3 --recursive --shallow-submodules https://github.com/espressif/esp-idf.git esp-idf`（プロジェクト直下）。回線が遅く、取得に時間がかかっている（開始約12分で457MB）。完了待ち。
- **再中断（セキュリティチェック、2026-11-30 18:07 JST頃）**：取得途中の esp-idf（863MBまで取得、チェックアウト進行中）に対する読み取り操作の結果が実行リスクチェックに抵触した旨のシステム通知を受けた。これにより、ESP-IDF の内容の実行・インストール・ビルド（install.sh の実行を含む）は、この対象について改めてユーザーの明示的な可否確認があるまで行わないことになった。進行中だった clone プロセスは停止した（esp-idf/ は中途の状態で残置）。
- 未実施：ESP-IDF の install.sh esp32、esp32-2432s028 向けビルド、.bin の生成確認。
- 次の一手：ユーザーが「ESP-IDF v6.0.3（espressif/esp-idf）のインストールと、それを使った SDK ファームウェアのビルドを進めてよい」と対象を明示して承認すれば、clone の再開／やり直しから再開する。

## 再開2（2026-11-30 18:08 JST、ユーザー承認済み：SDK＋ESP-IDF の両方）
- ユーザーが「SDKのスクリプト実行とビルドを承認する」「ESP-IDFのインストールとビルドを承認する」の2件を明示承認 → 最後まで実施する。
- esp-idf の状態確認：HEAD は v6.0.3（76f5dedd995）で作業ツリーは存在するが、サブモジュールが未初期化6件・HEADずれ14件の中途状態。削除せず `git submodule update --init --recursive` で修復する方針にした。
- サブモジュール修復を開始したが、実行中にランタイム再起動が発生し結果未確定で中断。再確認時点では未初期化4件（openthread / protobuf-c / spiffs / unity）・HEADずれ16件、サイズは1017MBまで増加（mbedtls等は初期化済み）。`git submodule update --init --recursive` は冪等なので、そのまま再実行して修復を続ける。
- サブモジュール修復完了（再実行分：18:17:46→18:50:40 JST、約33分、EXIT=0）。`git submodule status --recursive` で全件クリーン（未初期化・HEADずれなし）を確認。esp-idf は2.6GB。特に esp_wifi/lib の履歴取得（約760MBのパック）が時間の主因。
- 次に `install.sh esp32` を実行する。
- install.sh esp32 開始（18:51:03 JST）。ツール群のダウンロードは進み、esp-rom-elfs の展開まで完了、「Installing Python environment and packages」の段階で **システムの権限確認カード待ちで停止中**：espressif.com（およびサブドメイン）へのネットワークアクセス許可（18:51:53 JSTに発行）。チャットでの承認とは別に、このカード自体はユーザー本人のタップが必要。承認されれば install が再開される見込み（install.sh は冪等なので、仮にセッションが切れても再実行で継続可能）。
- install.sh esp32 **完了**（18:51:03→19:01:41 JST、約10.6分、EXIT=0、「All done!」）。上記の権限カードはユーザーが承認済み。Python環境（esptool 5.7.0 等）と esp32 用ツールチェーンが ~/.espressif に導入された。
- 次に SDK 本体のビルド：`sdk/esp32/` で `tools/board.sh esp32-2432s028 build` を実行する。

## ビルド完了（2026-11-30 19:06 JST）★段階AのVM側作業は完了
- コマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s028 build`（board.sh は IDF_PATH か ~/esp/ 配下から ESP-IDF を探すため、プロジェクト内の esp-idf を IDF_PATH で指定）
- 結果：**成功（EXIT=0）**、所要 19:01:52→19:06:43 JST（約4.9分）
- 成果物：`sdk/esp32/build-esp32-2432s028/muse-gadget.bin`（1,642,496 bytes、署名済み。アプリ本体 0x191000 bytes / パーティション 0x3e0000 に対して60%空き）。あわせて bootloader.bin（26,304 bytes）、partition-table.bin（3,072 bytes）、phy_init_data.bin が生成済み
- 警告：実質的なものは「SDKトークン未設定」の警告のみ（想定どおり。トークンは書き込み後に本人がシリアル／Web Flasher で投入する方式）。他は CMake の private include ディレクトリに関する注意（noise_core が mbedtls の内部ヘッダを参照）と Kconfig の備考レベルで、ビルド結果に影響なし。エラーは0件
- ディスク使用量：sdk 291MB（ビルドディレクトリ・取得コンポーネント含む）、esp-idf 2.6GB、~/.espressif 1.6GB。残り143GB
- 所要時間まとめ（今回の再開分）：サブモジュール修復 約33分／install.sh 約10.6分（権限カード待ち含む）／ビルド 約4.9分
- フラッシュはしていない（実機はユーザー手元）。書き込み時は build-esp32-2432s028 内の flash_args 参照、または esptool で 0x1000=bootloader.bin、0x10000=partition-table.bin、0x17000=phy_init_data.bin、0x20000=muse-gadget.bin（--flash-mode dio --flash-freq 80m）

## テストビルド：バックライト GPIO27 化（2026-11-30 19:46 JST頃）※切り分け用の一時パッチ
- 背景：ESP32-2432S024 実機に上記ファームウェアを書き込んだところ、起動・ペアリングは成功したが画面が無表示でバックライトも非点灯だった。公開されている同ボードの設定情報ではバックライトは GPIO27（028 の GPIO21 とは異なる）ため、バックライトピンのみを変えたテストビルドで切り分ける。
- **注意：この変更は切り分け用の一時パッチであり、恒久対応ではない。** 結果を見て正式な対応（ボード別 overlay 化など）を別途判断する。
- 変更差分（`sdk/` の git diff、対象は `esp32/main/led_status.c` の CYD ILI9341 セクションのみ・1行）：

```diff
diff --git a/esp32/main/led_status.c b/esp32/main/led_status.c
index dd4cd4f..4cb1186 100644
--- a/esp32/main/led_status.c
+++ b/esp32/main/led_status.c
@@ -181,7 +181,7 @@
 #define LCD_PIN_CS       15
 #define LCD_PIN_DC       2
 #define LCD_PIN_RST      -1
-#define LCD_PIN_BL       21
+#define LCD_PIN_BL       27
 #define LCD_PCLK_HZ      (40 * 1000 * 1000)
 #define LCD_H_RES        240
 #define LCD_V_RES        320
```

- ビルドコマンド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s028 build`（前回と同一手順）
- 結果：**成功（EXIT=0）**、所要約35秒（増分ビルド）。エラー0件。警告は前回同様「SDKトークン未設定」のみ（想定どおり）
- 成果物：`sdk/esp32/build-esp32-2432s028/muse-gadget.bin`（1,642,496 bytes、署名済み。前回ビルドと同サイズ）を `firmware/stage-a-2432s024-bl27/muse-gadget.bin` にコピー済み（md5: bee4c3cc9a7bfd2039e461dd53fb860a、コピー元と一致を確認）。bootloader／partition-table／phy_init_data は前回と同一のため同梱していない
- 書き込み方法（実機側）：アプリ単体の書き換えで足りる。esptool で 0x20000 に当該 muse-gadget.bin のみを書き込む
- フラッシュはしていない（実機はユーザー手元）

## 正式プロファイル化：ESP32-2432S024 ボードプロファイル追加（2026-11-30 20:23 JST頃）
- 背景：上記 BL27 テストビルドで実機表示が成功したため、一時パッチを正式なボードプロファイルに整備した。進め方は `sdk/esp32/devices/AGENTS.md` のレシピ（§3 命名、§5 ステータス画面バックエンド、§7 ツール配線、§8 検証）に従った。
- まず一時パッチを復元：`git checkout -- esp32/main/led_status.c`（CYD セクションの LCD_PIN_BL は 21 に戻ったことを確認）。
- 変更内容（`sdk/` の git diff：4ファイル変更 +45/-11、新規1ファイル）：
  - `esp32/main/Kconfig.projbuild`（+9/-2）：LED backend choice に `HOMEHUB_LED_BACKEND_ESP32_2432S024_ILI9341`（bool "ESP32-2432S024 ILI9341 (status bars)"、depends on IDF_TARGET_ESP32）を追加。choice の help に ESP32-2432S024 を追記。`HOMEHUB_DISPLAY` に `default y if HOMEHUB_LED_BACKEND_ESP32_2432S024_ILI9341` を追加。
  - `esp32/main/led_status.c`（+35/-7相当）：新バックエンド用 #define ブロックを追加（CYD ILI9341 ブロックのコピーで LCD_NAME="ESP32-2432S024 ILI9341"、LCD_PIN_BL のみ 27、他は同一：SPI2、SCLK14/MOSI13/CS15/DC2、RST=-1、240x320、BAR_ROWS 10、ANIM_SCALE 4、DOT_MARGIN 6、DMA）。CYD と同じ扱いの分岐すべてに新バックエンドを追随：インクルード（esp_lcd_ili9341.h）、タイトル寸法の #if、lcd_draw/lcd_from_be 系の複合条件（2箇所）、lcd_panel_init の対象条件、パネル生成（esp_lcd_new_panel_ili9341 側）、mirror(true,false) 側。
  - `esp32/main/CMakeLists.txt`（+1/-1）：`esp_lcd_ili9341` を GADGET_REQUIRES に追加する条件に新バックエンドを OR で追加（idf_component.yml 側は target==esp32 条件のみで変更不要）。
  - `esp32/devices/sdkconfig.esp32-2432s024`（新規）：028 のコピーを元に、ヘッダコメント、CONFIG_MUSE_DEVICE_MODEL_ID="muse-gadget-esp32-2432s024"、CONFIG_MUSE_DEVICE_MODEL_NAME="ESP32-2432S024"、バックエンド行のみ変更。BLE名サフィックス "-Disp"、BOOT=GPIO0、4MB単一スロット partitions（partitions_cyd_4mb.csv）、フラッシュ設定等は 028 と同一（diff で差分が上記のみであることを確認済み）。
  - `esp32/tools/board.sh`（+10/-1）：board.sh は case に無いボード名をエラーにするため、`esp32-2432s024` ケース（TARGET=esp32、DEFAULTS に devices/sdkconfig.$BOARD を追加、CH340 の PORTS）を追加。usage コメントに2行追加し、usage() の sed 範囲を '16,60p' から '16,62p' に拡大。
- ビルド：`cd sdk/esp32 && IDF_PATH=$HOME/workspace/PARATAP_MuseGadgetNotify/esp-idf tools/board.sh esp32-2432s024 build`
  - 結果：**成功（EXIT=0）**、所要約4.9分（新規ビルドディレクトリ build-esp32-2432s024）。muse-gadget.bin は 0x191000 bytes、最小アプリパーティション 0x3e0000 に対して 60% free。警告は「SDKトークン未設定」のみ（トークンなしビルド方針どおり、想定内）。エラー0件。
  - overlay 適用チェック（devices/AGENTS.md §8.2 のスクリプト）：未適用行ゼロ。生成 sdkconfig で MODEL_ID/MODEL_NAME、新バックエンド=y、HOMEHUB_DISPLAY=y を確認。
  - 回帰確認：変更した led_status.c を使う既存プロファイル esp32-2432s028 の再ビルドも**成功**（増分、約79秒）。CYD 側の動作は不変。
- 成果物：`sdk/esp32/build-esp32-2432s024/muse-gadget.bin`（1,642,496 bytes、署名済み）を `firmware/stage-a-2432s024/muse-gadget.bin` にコピー済み（md5: 55c8411f9e2609f0a826d4106676a507）。BL27 テストビルドと同サイズ。md5 が異なるのはモデル ID/名称と LCD_NAME の文字列差分によるもので、表示まわりの設定（バックエンド分岐・BL27・形状）はテストビルドと等価。
- フラッシュはしていない（実機はユーザー手元）。このプロファイル版の実機動作確認は未実施だが、表示成功済みテストビルドとの差分はプロファイル化と識別文字列のみ。
