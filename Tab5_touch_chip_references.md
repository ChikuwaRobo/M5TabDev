# Tab5 タッチ IC 資料・実装例調査（2026-09-26）

対象は、この実機で Tab5 BSP がファームウェア識別値 `1` と判定した ST7121 系タッチ IC。現行ファームは Tab5 BSP 1.3.1 と `esp_lcd_touch_st7123` 1.0.2 を使う。チップの公称値と、この個体で実測済みの値を区別する。

## 入手できた資料とサンプル

| 資料 | 得られた情報 | 適用時の注意 |
| --- | --- | --- |
| [ST7121P Datasheet V1.0](https://www.display-lcd.com/data/upload/admin/202509/68b935053144a.pdf)（Sitronix 作成、第三者サイトの写し。Touch Feature は PDF p.8、I²C Timing は p.155） | 60/120/180 Hz の報告レート、最大 10 指、最大 18×32 電極、I²C/SPI、I²C 最大 400 kHz | Tab5 の正確なチップ末尾が `P` か未確認。公称上限であり、現在の動作レートではない。資料は機密表記を含むため転載しない。 |
| [ST7123 TDDI Interface Protocol V01.11](https://dl.espressif.com/AE/esp-iot-solution/ST7123%2BTDDI%2BInterface%2BProtocol%2BV01.11.pdf)（Sitronix 作成、Espressif 配布） | I²C アドレス `0x55`、400 kHz 上限、レジスタマップ、INT 解除条件、走査カウンタ | ST7123 の文書。Tab5 BSP と ST7121 対応ドライバーが共通プロトコルとして使用するが、実機の全レジスタ動作は未確認。 |
| [M5Stack Tab5 製品資料](https://docs.m5stack.com/en/core/Tab5) | 画面・基板概要とハードウェア資料 | タッチ FW の詳細設定値はない。 |
| [Tab5 BSP 1.3.1](https://github.com/espressif/esp-bsp/blob/master/bsp/m5stack_tab5/src/bsp_display.c) | ST7121/ST7123 で共通ドライバーを使い、タッチ INT を GPIO23 に割り当てる | 固定版はローカル `managed_components/espressif__m5stack_tab5/src/bsp_display.c`。現行アプリは INT コールバック未登録。 |
| [Espressif `esp_lcd_touch_st7123` 1.0.2](https://components.espressif.com/components/espressif/esp_lcd_touch_st7123/versions/1.0.2/readme?language=en) | 現行ドライバー。I²C 初期値 100 kHz、状態・最大接点数・全スロットを別々に読む | ローカル `managed_components/espressif__esp_lcd_touch_st7123/` で詳細確認。スロット ID を公開せず、最大接点数を毎回読む。 |
| [ESPHome ST7123 実装](https://api-docs.esphome.io/st7123__touchscreen_8cpp_source) | INT 立下り、最大接点数を起動時に取得、`0x0010` から全スロットを一括読み、スロット番号を ID に使う | ESP-IDF への移植設計の参考。 |
| [Apache NuttX ST7123 ドライバー説明](https://github.com/apache/nuttx/blob/master/Documentation/components/drivers/character/input/st7123.rst)・[実装](https://github.com/apache/nuttx/blob/master/drivers/input/st7123.c) | ST7121 とレジスタマップを共有。割り込み後に 1 回の I²C 読み取り、既定 400 kHz、スロット別 down/move/up | 独立した実装の裏付け。Tab5 での 400 kHz 安定性は別途確認。 |
| [espp ST7123Touch](https://components.espressif.com/components/espp/st7123touch/versions/1.3.1/readme?language=en) | ST7121/7123 共通のタッチプロトコル、FW 識別値 `1`/`3`。Tab5 で単独 TP_RST を操作すると応答しなくなる可能性 | 既存 BSP は `rst_gpio_num = GPIO_NUM_NC`。追加リセット処理を避ける。 |

公開資料の中に、**Tab5 搭載品の正確なタッチ IC 型番・タッチ FW 設定書・60/120/180 Hz 切替手順を示す ST7121 専用アプリケーションノートは見つからなかった**。公開 ST7123 レジスタ表にも報告レートの書き換え項目はない。レジスタ書き込みで 180 Hz 化できるとは判断しない。

## ホスト・プロトコルの重要箇所

出典は [ST7123 Interface Protocol](https://dl.espressif.com/AE/esp-iot-solution/ST7123%2BTDDI%2BInterface%2BProtocol%2BV01.11.pdf) の Report Page Registers（PDF p.12–18）。

| アドレス | 値 | 用途 |
| --- | --- | --- |
| `0x0000` / `0x000C..0x000F` | FW 識別値 / リビジョン | 個体情報を記録 |
| `0x0005..0x0008` | 最大 X/Y 座標 | 生座標範囲を確認 |
| `0x0009` | 最大接点数 | 起動時に読み、`1..10` に制限してバッファ長を決定 |
| `0x000A..0x000B` | 16 bit 走査カウンタ | 時間差分から実走査周期を測定。折り返しを考慮 |
| `0x0010` | 更新フラグ `with_coord`（bit 3）など | 新しい座標の有無を判定 |
| `0x0014 + 7i` | スロット `i` の 7 バイト報告 | 有効 bit、X/Y、接触面積、強度 |

**INT の解除条件:** `with_coord=1` のとき、`0x0010` だけを読んでも座標更新は完了しない。最大接点数 `N` に対する最後の座標スロット末尾 `0x0013 + 7N` まで読む必要がある。`N=10` なら `0x0059`、`N=5` なら `0x0036`。座標更新がない場合は `0x0010..0x0013` の読み取りで INT が解除される。近接 raw data を有効にすると、その末尾まで読む追加条件がある。現行ファームは近接 raw data を使用しない。

ESPHome 方式なら 1 回の読み取り長は `4 + 7N` バイト。`N=10` なら 74 バイトで、データ部と ACK だけでも 100 kHz 時約 6.7 ms、400 kHz 時約 1.7 ms。アドレス転送・開始/停止・バス待ちはさらに加わる。割り込み化だけでは転送時間は消えず、400 kHz 化だけでは IC の走査周期は変わらない。

## 現行実装との差と改善順序

ローカルの [ST712x ドライバー](managed_components/espressif__esp_lcd_touch_st7123/esp_lcd_touch_st7123.c) は `0x0010`、`0x0009`、`0x0014` 以降を分けて読み、有効点を配列に詰め直す。`get_track_id` は設定せず、現行 [アプリ](main/app_main.c) が受け取る `track_id` は ST7121 で全点 `0`。2 指の区別には使えない。最大接点数の値を固定長 `touch_report[10]` に対して検証していない点も改修対象。

1. **読み取り専用の測定を先行:** 起動時に FW 識別値・リビジョン・最大 X/Y・最大接点数を記録。指なし、1 指、2 指で走査カウンタ増分、INT 間隔、I²C 読み取り時間、HID レポート間隔、I²C エラーを測り、遅延要因を分ける。
2. **400 kHz 比較:** IC 資料上は規格内。Tab5 の共有 I²C バスを含め、100 kHz とエラー・復帰を比較し、安定後に固定する。
3. **割り込み駆動:** ST7121/ST7123 分岐のみ GPIO23 の立下りを使用。BSP のハンドルへ `esp_lcd_touch_register_interrupt_callback()` を後から登録できる。ISR はタスク通知のみ、I²C と HID はタスクで処理。通知喪失や指離しに備えて低頻度の監視タイムアウトを残す。GT911 分岐には適用しない。
4. **読み取りを一括化し ID を維持:** 最大接点数を起動時に検証し、全スロットを読む。各点へ元のスロット番号を渡す。指を交差させたときに番号が安定するか実測する。
5. **再測定:** I²C 時間、走査周波数、INT から HID 送信までの分布を比較し、95 パーセンタイルと取りこぼしを確認する。指が触れてから INT までの遅延は別の外部測定が必要。

## 高精度タッチパッドへの判断材料

ST7121P の公称 180 Hz と 10 指は可能性を示すが、**この Tab5 個体で 180 Hz が設定されている証拠ではない**。現行出力は Windows Precision Touchpad ではなく USB HID マウス。Microsoft の [PTP モジュール性能要件](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-module-design-for-windows-hck-requirements)、[入力解像度](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-input-resolution)、[HID Collection](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-windows-precision-touchpad-collection) に照らすには、実効報告レート、物理面積と有効座標から求めた入力解像度、接点 ID の安定性、直線性・ジッタ・端検出・遅延を測る必要がある。表示の 1280×720 ピクセルだけから実タッチ解像度を断定しない。

判断を進めるために必要なものは、実機レジスタと INT の測定、パネルの有効タッチ領域の寸法、Microsoft の測定条件に沿う品質試験、Tab5 向け FW レート設定についての M5Stack/Sitronix からの情報である。
