# K210 チップ依存部

Kendryte K210 (Maixduino) 向けの FMP3 チップ依存部です。PolarFire SoC
版をベースに、K210 のハードウェアに合わせて変更しています。

## 前提

- CPU: RV64GC, 2 hart (本ポートは **シングルコア** のみ使用)
- コンソール: UARTHS (IO4=RX, IO5=TX), 115200 8N1
- 割込み: PLIC (64 ソース), CLINT (MSIP / mtimecmp / mtime)
- メモリ: 0x8000_0000 からキャッシュ可能 SRAM

## hart と ID の対応

| ハードウェア | mhartid | TOPPERS prcid | PLIC context |
|---|---|---|---|
| hart0 | 0 | PRC1 (1) | 0 |
| hart1 | 1 | 未使用 | 1 |

- `TNUM_PRCID=1`
- `get_my_prcidx()` / `get_my_plic_cidx()` は `mhartid`
- `sil_get_pid()` は `mhartid + 1` (TOPPERS の prcid は 1 オリジン)
- `clint_ipi.h` と `mtimer` の CLINT インデックスは `prcid - 1`

## hart1 の停止

K210 の Boot ROM は hart0 と hart1 の両方を 0x8000_0000 から起動
します。`target/k210_gcc/target_kernel_impl.c` の
`hardware_init_hook()` で `mhartid != 0` の hart を `wfi` ループに
入れています。`start_sync[TNUM_PRCID]` や `p_pcb_table` の範囲外を
触らないよう、hart1 は `start.S` のマスター/スレーブ分岐より前に
停止します。

## シリアル

- `chip_serial.c` が UARTHS の SIO ドライバを提供します。
- 送信は FIFO 空き待ちのポーリングです。K210 の TX ウォータマーク
  割込みは Phase 0 で動作確認できなかったため、送信は割込みに依存
  しません。
- 受信は PLIC ソース 33 (UARTHS) と `sio_isr()` を使います。
- `sio_opn_por()` は同じポートを `target_fput_log` と serial ドライバ
  が共有できるよう、`exinf` を再オープン時に更新します。

## タイマ

CLINT の mtime は CPU クロックの 1/50 で進みます。FMP3 の
`MTIMER_FREQ_MHZ` は整数のため、本ポートでは 1 を設定しています。
タイマ値は実時間より約 1.9 倍遅く進みますが、起動には影響しません。

## 既知の制約

- K210 の非キャッシュ SRAM では AMO / LR-SC が壊れており、キャッシュ
  共有もコヒーレントでないため、FMP3 SMP は使用できません。
- 本ポートはシングルコア専用です。
