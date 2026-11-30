# 段階B 実測手順（approvals.snapshot の配信確認）

対象ファームウェア：`firmware/stage-b-diag/muse-gadget.bin`（md5 `0be4723d7bb63ce86c496730a1acfb79`、esp32-2432s024 プロファイル＋approval_watch。初版 `e9025852...` は SMALL_CONTROL_SESSION の条件漏れでセッション確立に失敗したため差し替え済み）

## 準備

1. アプリ単体書き込み（BOOTを押しながらUSB挿入でダウンロードモード）：
   `py -m esptool --chip esp32 --port COM5 --baud 921600 write-flash 0x20000 muse-gadget.bin`
2. RSTで通常起動し、シリアルモニタを開く：
   `py -m serial.tools.miniterm COM5 115200`
3. 実測を始める前に、保留中の承認カードが無い状態にしておく（あれば先に承認／却下で解消する）。

## 起動直後の期待値（判定点1：常設購読が受理されるか）

接続後に次の2行が出ること：

```
I (...) DIAG: subscribe opening: POST /chat/subscribe
I (...) DIAG: subscribe live: HTTP 200
```

（ログのタグは `approval_watch` ではなく `DIAG`。）

- `subscribe live: HTTP 200` が出れば、ターン外の常設購読が VM デーモンに受理された（経路7の成立）。
- エラー行が出て再試行を繰り返す場合は、そのログ行が「受理されなかった」実測結果になる。

続いて購読開始時の snapshot が来るはず：

```
I (...) DIAG: approvals.snapshot total=<要素数> pending=<件数>
```

## B1：承認ゼロの確認

- 保留中の承認が無い状態で、opening snapshot の `pending=0` を確認する。

## B2：承認発生時の再送と遅延（U1）

- 合図に合わせて Muse 側で承認を発生させる（このチャットで承認が必要な操作を実行する）。
- 見る点：同じ接続のまま新しい `approvals.snapshot` 行が来るか。来ればプッシュ再送あり＝U1クリア。発生からログ到着までの秒数も記録する（ゴー基準：10秒以内）。
- 何も来ない場合は「プッシュ再送なし」が実測結果（段階Cの定期再購読で代替する判断材料）。

## B3：解決で消えるか

- 発生させた承認をアプリ側で承認（または却下）して解消する。
- 見る点：`pending` が 0 に戻る snapshot が届くか、届くまでの秒数。

## B4：他チャットの承認が含まれるか（U2）

- 別チャット（メイン等）で承認を発生させる。
- 見る点：その承認が snapshot の pending に現れるか。現れなければ「ガジェットが購読している範囲は限定的」という結果で、事前に決めた基準では SDK 経路は不成立（ノーゴー）。

## 異常パターンの読み方

- `TOO_LARGE`（-2）を含む終了ログが繰り返される：応答フレームが受信バッファ（17KB）を超えている。承認が少ない状態で起きるなら別途対処が必要。
- snapshot 行が来ないまま `subscribe live` だけ出ている：購読は成立しているが snapshot が流れていない（B2 の結果と合わせて判断）。
- ログには承認の id・本文は出ない（件数とイベント名のみ）。

## ゴー／ノーゴー基準（事前に合意済み）

メインチャットの承認が、プッシュ10秒以内またはポーリング60秒以内に検知でき、解決で消えること。U2 が限定的なら通知専用でも不成立として SDK 経路を終了する。

## 実測結果（2026-12-01、diag9）

- B1：達成。opening snapshot で `pending=0 recent=10`（行は 105,548 bytes、recent_approvals の履歴込み）。
- snapshot の実形式（diag8 の構造ダンプで確定）：`payload.pending_approvals`（配列）と `payload.recent_approvals`（配列）。pending 件数は pending_approvals の要素数。当初想定の `payload.approvals` は存在しなかった。
- 転送の前提（diag7 で解決）：16,424 bytes 級のフレームを受けるため、受信バッファ 17,408 を rx/tf 共有（インプレース復号）で2本に抑えた構成が必須。セッションバッファのプールは 48,160 bytes。
- B2（第1回、GitHub プッシュの承認）：承認発生で新しい snapshot が再接続なしに届き `pending=1`、承認後に `pending=0` の snapshot も届いた。**U1＝プッシュ再送あり、が確定**。保留ウィンドウが約9秒と短く、遅延の切り分けは第2回で実施する。
