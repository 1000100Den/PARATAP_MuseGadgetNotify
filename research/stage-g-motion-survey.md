# 段階G調査：SDKモーションエンジン（方式3）の成立可否

目的：画面のアバターの動きを WORKING／PENDING 等の表示状態に連動させる。要望側の指定は「方式3＝SDKモーションエンジン（muse_avatar_motion）の利用」。2026-12-03に一次情報調査を3件並列で実施（フレーム経路／クリップ選択API／パック実態）。本メモはその統合。

## 結論

**方式3（エンジンをそのまま使う）はこのボード（ESP32-2432S024、classic ESP32・PSRAMなし）では成立しない。** 構造的なブロッカーが3件あり、いずれもコード改変だけでは解けない。

## ブロッカー（すべてコード・ビルド成果物で確認した事実）

1. **PSRAM不在（ハードウェア）**：エンジンはパック読込に「空きPSRAM ＞ パック＋1MiB予約」を要求し（muse_avatar_motion.c:140,157）、デコード開始にも空きPSRAM ≥ 1MiB＋768KiB のゲートがある（同:196）。フレームは240×240 RGB565＝115,200バイトをPSRAMに確保。当ボードは PSRAM なし（devices/sdkconfig.esp32-2432s024、生成sdkconfigでも SPIRAM 未設定）。内部RAM（約520KB）への収容は絶望的。
2. **Kconfigゲート（ターゲット制限）**：`MUSE_AVATAR_ANIMATIONS` は `MUSE_AVATAR_SYNC && (IDF_TARGET_ESP32S3 || ESP32S31)` に依存し（components/muse/Kconfig:36-40）、`MUSE_AVATAR_SYNC` は SPIRAM 必須。classic ESP32 では選択自体ができない。実ビルドの ELF/map にもエンジンと avatar_sync／avatar_motion_console のシンボルは0件（現行ファームの画面は led_status の anim_task が happy_anim を無条件ループしているのみ）。
3. **供給側に waiting クリップが無い（API仕様）**：Gadget API の identity が供給する video_variants は idle＋working の2種が実測上限（SDKドキュメント sdk/esp32/docs/avatar-sources.md、検証済みパックは2クリップで401,067バイト）。waking を加えても3種まで。waiting_for_subagents／making_something／milestone_level_up は名前だけ存在し、API経由では供給されない。つまり対応表の「PENDING→waiting」は公式アセットではそもそも組めない。

## 副次的な事実

- エンジンに「表示クリップの永続指定」APIはない。外部指定は preview（IDLE中のみ・8秒間）だけ。tick が毎フレーム s_want を再計算して上書きし、自動選択は BOOT→waking／THINKING+working→working／他は idle のみ。WAITING等は tick では決して選ばれない。
- pose の供給源は muse_ui（音声・通話状態）で、当ボードには muse_ui 自体がない。
- フレーム受け渡し形式自体は良好（RGB565完成フレーム、最新1枚のみ保持、参照カウント方式）。ただし led_status へ接続するにはリサンプリング（240×240→縦224×236／横112×118、いずれも非整数比）とピクセル毎バイトスワップ（パネルはハイ
...[truncated 1909 chars]