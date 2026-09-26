# Tab5 タッチ性能調査（2026-09-26）

## 結論

- この実機の BSP 判定は ST7121 系（FW 識別値 1）。公開されている **ST7121P** データシートは、60/120/180 Hz のタッチ報告、最大 10 接点、I²C 最大 400 kHz、SPI 対応を記載する。ただし Tab5 搭載品と資料の型番末尾・タッチ FW が完全に一致すること、現在の FW が 180 Hz で動くことは未確認。
- 現行 `esp_lcd_touch_st7123` 1.0.2 と Tab5 BSP 1.3.1 の組合せは **100 kHz I²C** で、タッチデータ更新時に最大接点数 × 7 バイトを毎回読む。搭載品の最大接点数が 10 なら座標本体だけで 70 バイト、I²C のデータビットと ACK だけで最低約 6.3 ms を要する。4 ms 周期で呼んでも 250 Hz の有効な新規サンプルは得られない。
- 現行 ST712x ドライバは接点スロットの番号を捨て、`get_track_id` を提供しない。共通 API が返す `track_id` は全接点 0 のままなので、現行ジェスチャー処理は 2 接点の重心を正しく求められない。これは速度とは別の精度上の修正点。
- 400 kHz 化と GPIO23 のタッチ割り込み利用には価値がある。400 kHz は転送時間を短縮し、割り込みは新しいフレームに合わせた読み取りを可能にする。ただし最終的な更新速度はタッチ FW の走査・報告レートが上限。基板の I²C 品質を含む実機検証が必要。
- **現在の USB HID マウス版は Windows Precision Touchpad ではない。** IC の公称性能には実現の可能性があるが、Windows PTP の必須条件を満たすかは、実機の報告レート・座標分解能・接点 ID 安定性・誤差・ジッタを測るまで判定できない。

## 根拠とボトルネック

| 項目 | 分かったこと | 判定 |
| --- | --- | --- |
| タッチ IC | M5 は Tab5 の 5 インチ 1280×720 画面に ST7123 / ST7121 を記載。実機は BSP の FW 識別で ST7121 系。 | 型番末尾と FW 詳細は未確認 |
| IC 報告能力 | ST7121P 資料に 60/120/180 Hz、10 指、最大 18×32 電極。 | 180 Hz が使えれば PTP の単指 125 Hz 条件に届く可能性。現在値は不明 |
| I²C | ST7121P および ST7123 プロトコルは最大 400 kHz。BSP のタッチ IO は 100 kHz。 | 400 kHz 化を優先して実験 |
| 読み取り量 | ドライバは 0x0010 を 1 バイト、0x0009 を 1 バイト、0x0014 から最大接点数×7 バイト読む。 | 最大接点数が 10 なら 100 kHz では 4 ms 周期を超える可能性が高い |
| 割り込み | Tab5 BSP のタッチ割り込み線は GPIO23。ST712x ドライバはコールバック登録に対応するが、BSP は渡していない。 | 割り込み駆動は実装可能。必ず解放イベントも取得できるか確認 |
| 接点 ID | Sitronix プロトコルは固定スロットごとに有効ビットと座標を持つ。現行ドライバは有効な点を詰めて返す際にスロット番号を捨てる。 | 安定 ID を保持するドライバ改修が必要 |
| SPI | IC 資料は SPI をサポートするが Tab5 BSP は I²C 配線・ドライバを使用する。 | 基板で SPI 配線が使える証拠はなく、候補にしない |

数値 6.3 ms は `70 バイト × 9 ビット / 100,000` の**理論下限**。アドレス指定、I²C 開始・停止、他デバイスとのバス共有、ドライバ処理がさらに加わる。400 kHz なら同じ 70 バイトの理論下限は約 1.6 ms。実効遅延が 4 分の 1 になるという意味ではない。

公開 ST7123 ホストプロトコルには、0x0005–0x0009 に最大 X/Y 座標と最大接点数、0x000A–0x000B に走査カウンタがある。カウンタは新しい走査フレームごとに増える。ST7121 系の実機が同じレジスタ配置であることは、現行 ST7123 互換ドライバの動作から強く示唆されるが、これらの値はまだ読み出していない。公開レジスタ表に報告レートを 60/120/180 Hz へ切り替える設定は見当たらない。したがって単純なレジスタ書き換えで 180 Hz 化できるとは言えない。

## Windows Precision Touchpad との照合

| 条件 | Microsoft の資料 | Tab5 / 現行ファーム |
| --- | --- | --- |
| 接点数 | 3～5 同時接点を HID で報告 | IC 公称最大 10、現行アプリは最大 5 点を読む。ただし HID はマウスで接点を報告しない |
| 単指報告レート | 125 Hz 以上 | IC 公称 60/120/180 Hz。実機の現在値と I²C 実効レートは未測定 |
| 複数指報告レート | 少なくとも 100 Hz の設計目標 | 未測定 |
| 分解能 | 300 DPI 以上の**実分解能** | 最大座標レジスタと有効センサ面積が未測定。画面の 1280×720 だけでは判定不可 |
| 接点 ID | 接触している間、接点ごとに一意で安定した ID | IC 側にスロット ID がある見込み。現行ドライバは ID を失うため不適合 |
| 入力形式 | Contact ID、X/Y、Tip、Confidence、Scan Time、Contact Count などを持つ Digitizer/Touchpad HID | 現行は相対 X/Y とボタン・ホイールのみの Mouse HID。PTP としては不適合 |
| 位置品質 | 接点間距離、0.5 mm 級の線形性、端 2 mm 以内の検出、静止時ジッタ等 | 仕様書や手動操作では合否を出せない。治具を用いた計測が必要 |

5 インチ対角の 16:9 表示面をそのままタッチ有効面積と仮定すると、幅約 110.7 mm・高さ約 62.3 mm で、PTP の最小サイズ 64×32 mm は超える。一方、座標範囲が表示画素と同じ 1280×720 なら約 **294 DPI** となり、300 DPI をわずかに下回る。画面サイズは公称値であり、**実際のタッチ座標上限と有効面積を測るまでは合否に使えない**。ソフトウェアで座標を単に拡大しても実分解能は増えず、Microsoft の入力分解能試験では各論理座標が実際に報告されるか確認される。

## 次の実機計測と実装順

1. **読み取り専用診断**: タッチ IO から 0x0005–0x000B を読む。最大 X/Y、最大接点数、走査カウンタを記録し、指なし・単指・2 指でカウンタ差分を 10 秒ずつ測る。`esp_timer_get_time()` で各 `esp_lcd_touch_read_data()` の所要時間、最大値、エラー数も記録する。計測結果は画面に表示し、診断後は通常画面に戻す。
2. **ドライバ改修**: 既存 ST712x ドライバをローカルで管理し、各スロットの ID・面積・強度を保持する。最大接点数を初期化時に一度読む。バッファ長を必ず 10 点以下に制限する。
3. **I²C 400 kHz 比較**: 100 kHz と 400 kHz で読み取り所要時間、I²C エラー、ポインタの追従を比較する。400 kHz は IC の規格内だが、Tab5 基板での安定性を確認してから既定値にする。
4. **割り込み比較**: GPIO23 の新規フレーム通知で読み、指を離したときの解放と USB 再接続を含めて試験する。ポーリングを残して異常時の復帰路を確保する。
5. **PTP 判定**: 125 Hz 単指、100 Hz 複数指、300 DPI 実分解能、ID 安定性が揃った場合だけ Digitizer HID 試作へ進む。線形性・ジッタ・接点分離・端検出・遅延は Microsoft の HLK/PTLogo と測定治具で検証する。

## 参照

- [M5Stack Tab5 製品仕様](https://docs.m5stack.com/en/core/Tab5)
- [Sitronix ST7121P データシート（公開ミラー、Touch Feature と I²C Timing）](https://www.display-lcd.com/data/upload/admin/202509/68b935053144a.pdf)
- [Sitronix ST7123 ホストインターフェース資料（Espressif 配布）](https://dl.espressif.com/AE/esp-iot-solution/ST7123%2BTDDI%2BInterface%2BProtocol%2BV01.11.pdf)
- [Microsoft: PTP モジュール設計と性能要件](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-module-design-for-windows-hck-requirements)
- [Microsoft: PTP HID Collection](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-windows-precision-touchpad-collection)
- [Microsoft: 入力分解能試験](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-input-resolution)
- [Microsoft: 物理サイズ](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-device-integration)
- 実装: `managed_components/espressif__m5stack_tab5/src/bsp_display.c`、`managed_components/espressif__esp_lcd_touch_st7123/esp_lcd_touch_st7123.c`、`managed_components/espressif__esp_lcd_touch/esp_lcd_touch.c`、`main/app_main.c`。
