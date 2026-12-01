# 段階A 書き込み手順（Windows）

- 対象ボード：ESP32-2432S024（実物、シルク ESP32-024／HW-950）
- 書き込むもの：SDK標準ファームウェア（esp32-2432s028 プロファイル、トークンなしビルド、SDK main @ d47b574）
- ファイル：`firmware/stage-a-2432s028/` の4ファイル（zipでも配布）
  - bootloader.bin（26,304 bytes）／partition-table.bin（3,072 bytes）／phy_init_data.bin（144 bytes）／muse-gadget.bin（1,642,496 bytes）
- 公式 Web Flasher はこのボード（2432S028系）が対象一覧にないため使わない。esptool で書き込む。

## 手順（この順で）

### 1. 接続とCOMポート確認
1. ボードをUSB-CケーブルでPCに接続する（充電専用でないデータ転送対応ケーブル）。
2. デバイスマネージャーで「ポート (COM と LPT)」に現れるCOM番号を控える。
   - 何も現れない／不明なデバイスになる場合は、USB-UART変換IC（WCH製）用のドライバ（CH340ドライバ）をWCH公式から入れて再接続する。

### 2. esptool の用意
PowerShell で：
```
py -m pip install esptool
```

### 3. チップ検出（A1の期待値確認）
```
py -m esptool --port COMx flash-id
```
（COMx は実際の番号。v4系では flash_id でも可）
- 期待値：チップは ESP32 系、フラッシュ容量 4MB と表示されること。出力は保存しておき、結果共有時に貼る。

### 4. 書き込み
zipを展開したフォルダで：
```
py -m esptool --chip esp32 --port COMx --baud 921600 write-flash --flash-mode dio --flash-freq 80m --flash-size keep 0x1000 bootloader.bin 0x10000 partition-table.bin 0x17000 phy_init_data.bin 0x20000 muse-gadget.bin
```
- 旧バージョンで `write-flash` が通らなければ `write_flash` に読み替える。
- "Connecting..." で止まる／`Wrong boot mode detected (0x13)` が出る場合は、チップが通常起動モードに入っている（ダウンロードモードに入れていない）：
  1. 方法1：コマンド実行後 "Connecting..." と出ている間、背面の BOOT を押し続け、接続が進んだら離す。
  2. 方法2（確実）：BOOT を押しながら RST を1回押し、RST→BOOTの順に離してダウンロードモードに固定してから、`--before no-reset` を付けたコマンドを実行する（リセットで通常起動に戻さない）。例：`py -m esptool --chip esp32 --port COMx --before no-reset --baud 921600 write-flash --flash-mode dio --flash-freq 80m --flash-size keep 0x1000 bootloader.bin 0x10000 partition-table.bin 0x17000 phy_init_data.bin 0x20000 muse-gadget.bin`。flash-id の確認も同様（`--before no-reset flash-id`）。書き込み後に通常起動させるには RST を1回押す。
- 期待値：各ファイルの書き込みとベリファイが進み、最後に "Hard resetting via RTS pin..." で終わること。
- `Invalid head of packet (0xE4): Possible serial noise or corruption` が出る場合：ブートローダでないデータ（通常起動したアプリの出力等）を受けている可能性が高い。対処は順に：
  1. シリアルモニタ等の端末ソフトをすべて閉じる（同じCOMポートを開いていると化ける）。
  2. USBを抜き、**BOOTを押しながらUSBを挿し直し**、BOOTを押したまま `flash-id` を実行する（電源投入時点でGPIO0=Lowが確定し、確実にダウンロードモードに入る）。接続が表示されたらBOOTを離してよい。
  3. それでも出る場合は、USBケーブル交換（データ転送対応・短め）、PC直挿し（ハブ経由を避ける）、書き込み時は `--baud 115200` まで下げる。
  4. COM番号が正しいか（抜き挿しで消えて現れるポートか）も確認する。

### 5. 起動確認（A1/A2）
シリアルモニタを開く（手順6の miniterm をそのまま使える。115200 baud）：
- 期待値：起動ログが流れ続け、リブートループにならないこと。
- 画面の期待値：ステータス表示（画面端の状態色バー等）が出ること。**表示が出ない／色が反転している／向きが違う場合は、パネルICやピン前提が 028 と異なるサイン**なので、画面の写真とログを共有してほしい（ここが段階Aの判定ポイント）。

### 6. SDKトークンの投入（必須・あなたの手元でのみ実施）
トークンがないとペアリングできない（ビルド時の警告どおり）。チャットには載せないこと。
1. シリアル端末を開く：`py -m serial.tools.miniterm COMx 115200`
2. 次の1行を送信する（トークンは gadgets.muse.ai で取得したもの）：
   ```
   >sdk_token=（あなたのトークン）
   ```
3. 期待値：`@sdk_token ok` と返り、ガジェットが再起動すること。

### 7. ペアリング（A3）
1. Museアプリで Settings > Devices > Developer mode をオンにする。
2. Settings > Devices > Add Device（右上の＋）。
3. `MuseGadget-Disp-XXXXXX` という名前で現れるのが期待値（CYD構成は -Disp サフィックス）。
4. 画面の案内（ペアリングコード入力、またはボタン確認）に従って完了させる。

### 8. 状態反映の確認（A4）
- Museに何か作業させ、ガジェットの画面表示（状態色バー／エージェント名）が作業中・待機に応じて変わるかを見る。

## 結果の共有方法（期待値と実測値の対比で）
- 手順3の esptool 出力（チップ・フラッシュ容量の行）
- 手順5の起動ログ（先頭から数十行、またはエラーの出ている部分）と画面の写真
- 手順7でアプリに表示されたデバイス名
- うまくいかない手順があった場合は、その番号と表示されたエラーをそのまま
