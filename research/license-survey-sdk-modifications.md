# sdk-modifications/esp32 のライセンス調査（2026-12-04）

対象：当リポジトリの `sdk-modifications/esp32/` 以下15ファイル（上流 facebookincubator/muse-gadget-sdk @ `d47b5746` に対する改変11ファイル＋新規4ファイル）。ローカル SDK クローンの `git diff HEAD` および未追跡ファイル一覧とオーバーレイの収録ファイルが完全一致することを確認したうえで、各ファイルの由来とライセンスを照合した。

## 結論

**各コンポーネントの個別ライセンスへの抵触は見つからなかった。**

## 照合の内訳

### 上流 SDK 本体（Apache License 2.0）
- 上流の `LICENSE` は Apache License 2.0。オーバーレイの全15ファイルは、上流の Meta 著作権表示＋Apache 2.0 ヘッダを保持している（新規作成の approval_watch.c/.h と sdkconfig.esp32-2432s024 系も同じヘッダで統一）。
- Apache 2.0 の再配布条件との照合：
  - §4(a) ライセンス文の同梱：当リポジトリのルート `LICENSE` が Apache 2.0 全文であることを GitHub 上の実物で確認済み。
  - §4(c) 著作権・ライセンス表示の保持：全ファイルで保持。
  - §4(d) NOTICE ファイル：上流 esp32 ツリーに NOTICE は存在しない（リポジトリ内にあるのは android/lc3-kotlin/NOTICE のみで対象外）ため、保持義務の対象なし。
  - §4(b) 変更の明示：sdk-modifications/README.md が全変更をファイル単位で記述し、ファイル内にも段階コメント（Stage I 等）がある。「各改変ファイルへの目立つ変更表示」を README 集約で担保している形で、今回の照合で最も弱い部分（後述の注記参照）。

### 個別ライセンスを持つコンポーネント（SDK esp32 ツリー内）
いずれもオーバーレイはコードの複製を含まず、抵触なし。

| コンポーネント | ライセンス | オーバーレイとの関係 |
|---|---|---|
| esp_lcd_ili9341（Espressif、managed） | Apache 2.0 | led_status.c は `esp_lcd_new_panel_ili9341()` 等の API 呼び出しのみ |
| esp_lcd_gc9107 / led_strip / esp_websocket_client | Apache 2.0 | ヘッダ参照のみ、コードは含まない |
| cJSON（managed） | MIT | ヘッダ参照のみ、本体コードは含まない（MIT の表示義務は cJSON 自体の複製に対するもの） |
| minimp3 | CC0 1.0 | 条件なし |
| libwebp（Google） | BSD 3条項相当 | オーバーレイに含まれない（SDK 側の利用のみ） |
| Twemoji フォント（components/muse/fonts） | CC-BY 4.0 | オーバーレイ対象外。muse_chat_session.cpp はフォントを含まない |
| devices/licenses の4件（Arduino_GFX＝BSD、LovyanGFX＝Adafruit 系 BSD、Seeed_GFX2＝MIT、xiaozhi-esp32＝MIT） | 各個 | 上流 devices/ のボード移植に関するもの。オーバーレイの devices/ は sdkconfig（設定値）のみで、追加コード内にこれらのプロジェクトのコード複製や言及はない。ILI9341 初期化も上記の Espressif コンポーネント経由 |

### 当方の追加コード
ブザー駆動・承認バナー・スヌーズ・approval_watch 等の追加分は本プロジェクトの独自コードであり、上流との差分（git diff、追加行のみ抽出）でも第三者コードの取り込みは見当たらなかった。ピン番号等のハードウェア事実は上流自身の CYD 系プロファイル（sdkconfig.esp32-2432s028）と同じ形式で記述している。

## 注記（抵触ではないもの）
1. §4(b) の変更表示は README 集約方式。より厳密にするなら、各改変ファイルのヘッダ直下に変更注記（変更者と変更内容へのポインタ）を足す方法がある。任意の改善点。
2. approval_watch.c/.h は当方の新規コードだが、SDK の書式に合わせて Meta の著作権ヘッダを付けている。第三者の権利を侵害するものではないが、自作部分の帰属表示としては正確でない。必要なら自名義＋Apache 2.0 表記へ変更できる。
3. 本調査の範囲は公開中のオーバーレイ（ソースコード）まで。ビルド済みバイナリを配布する場合は、組み込まれるコンポーネント（libwebp、Twemoji 等）の表示義務が別途生じうる。現状バイナリはリポジトリに含めず、期限付きリンクでの手渡しのみ。
