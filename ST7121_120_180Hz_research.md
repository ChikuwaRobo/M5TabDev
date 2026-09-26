# Tab5 ST7121 の 120/180 Hz 設定調査と実機試験

## 結論

Bulk の座標生レポートではこの実機のタッチ FW version は **1**。Tab5 BSP は FW 1 を **ST7121 表示パネル**と判定する。FW 3 が ST7123 であり、以前の ST7123 という記述は誤りだった。Sensing Counter から測った走査レートは無接触・接触中とも **57～58 Hz**。ST7121 と共通で使われる公開 ST7123 ホスト I²C プロトコルに 120/180 Hz の選択レジスタはない。近縁の **ST7121P** データシートにはタッチ報告 60/120/180 Hz 対応とあるが、末尾 P のない ST7121 への互換設定方法は示されない。現時点でこの実機を 120/180 Hz に設定できたとは言えない。

公開された唯一の関連モード設定として Smart Wake Up bit 7 をオフにする試験を実施した。値は `0x84 → 0x04` に変化し、接触中は `Normal`、無接触時は主に `Idle` を示したが、走査は 57～58 Hz のままだった。これは 120/180 Hz の設定ビットではない。タッチ入力は取得でき、I²C エラーも 0。効果がなかったため、現行ファームでは bit 7 を変更していない。ファームは INT 優先・50 ms の予備読み取りを維持している。

## 調べた資料と得られた情報

| 資料・実装例 | 分かったこと | この実機への適用 |
| --- | --- | --- |
| [矽創電子の繁体字中国語 TDDI 製品一覧](https://www.sitronix.com.tw/tw/products-service/aiot-device-ddi/)／[簡体字中国語版](https://www.sitronix.com.tw/cn/solutions/aiot-device-ddi/) | ST7123、ST7121P、ST7123P を別型番として掲載。ST7121 はこの一覧に掲載されていない。 | ST7121P の機能値を ST7121 にそのまま適用できない。 |
| [M5Stack Tab5 中国語製品資料](https://docs.m5stack.com/zh_CN/core/Tab5) | Tab5 には ST7123 / ST7121 の表示・タッチ一体型 IC を採用した版がある。 | 実機 FW 1 と BSP 判定を合わせ、対象を ST7121 と特定。 |
| [ST7121P Datasheet V1.0](https://www.display-lcd.com/data/upload/admin/202509/68b935053144a.pdf)、Features | 同品種の表示は 60/90 Hz、タッチ報告は 60/120/180 Hz。タッチ FW のホストダウンロードにも言及。確認できた PDF には、報告レートを選ぶ I²C レジスタや DSI コマンドの手順がない。 | 表示 60 Hz のままタッチ 2 倍・3 倍が技術的にはあり得る例。ただし ST7121 実機の能力や設定手順の証拠ではない。 |
| [ST7123 Touch Controller Interface Protocol A V01.11](https://dl.espressif.com/AE/esp-iot-solution/ST7123%2BTDDI%2BInterface%2BProtocol%2BV01.11.pdf)、§6 | `0x000A–0x000B` は走査ごとに増える Sensing Counter。`0x0001` は状態、`0x0002` は電源・近接、`0x00F1` bit 7 は Smart Wake Up。走査・報告レート選択は掲載されていない。Error Code 6 は Invalid Firmware Parameter Table。 | 本機 FW 1 で座標・状態・制御・走査カウンタの同じレジスタが機能した。ST7121 専用のレート設定表ではない。Parameter Table の形式、場所、更新手順は不明。 |
| [M5Stack の Tab5 標準デモ実装](https://github.com/m5stack/M5Tab5-UserDemo/blob/main/platforms/tab5/components/m5stack_tab5/m5stack_tab5.c)／[Espressif Tab5 BSP](https://github.com/espressif/esp-bsp/blob/master/bsp/m5stack_tab5/src/bsp_display.c) | ST7121 表示は画素クロック 70 MHz、`802 × 1524` 総画素タイミング、DSI 2 lane 各 965 Mbps。BSP は FW 1 を ST7121、FW 3 を ST7123 と判定。公開のタッチ初期化にレート指定がない。 | 表示換算 `70 MHz/(802×1524)=57.3 Hz` と実測走査 57～58 Hz が一致。同期の可能性は高いが、内部構造を証明するものではない。 |
| [Espressif の中国語タッチスクリーン開発ガイド](https://docs.espressif.com/projects/esp-iot-solution/zh_CN/latest/input_device/touch_panel.html)／[Apache NuttX ST7123 ドライバ](https://github.com/apache/nuttx/blob/master/drivers/input/st7123.c) | 共通レジスタを扱う ST7123 使用例は I²C 400 kHz と座標取得。NuttX は open 時に Smart Wake bit 7 をクリアして `Normal` を待つ。レート設定はない。 | 今回の bit 7 オフ試験の実装根拠。 |
| [深圳市鸿佳联合の ST7121 搭載パネル例](https://www.hjoled.com/prosum.html) | 中国の別パネルにも ST7121 を使った 720×1280 In-cell 製品がある。 | Tab5 と同じパネルとは確認できず、レート設定も掲載されていない。 |
| [深圳鑫洪泰の ST7123P 搭載パネル例](https://www.hotlcd.com/productdetail/1946) | 中国の別パネルの公開説明は電源・リセット・Sleep Out・Display On の順序を強調する。 | ST7123P は別型番・別パネル。Tab5 の速度設定として流用できない。 |

補足として、[Sitronix ST1624 のデータシート](https://www.orientdisplay.com/wp-content/uploads/2022/08/ST1624_v1.1.pdf)はタッチ報告 100 Hz と Idle 20 Hz を機能として記載するが、これは独立した旧世代の IC であり、ST7121 のレジスタ表ではない。メーカーの公開機能値は、必ずしもホストが実行時に変更できる値を意味しない。

## 実機試験の手順と結果

診断ファームは公開レジスタ `0x0001`、`0x0002`、`0x00F0`、`0x00F1` を Sensing Counter とともに約 1 秒に 1 回だけ読み、Bulk `STATS` に返す。比較中に差分マトリクス取得は有効にしていない。USB OTA で書き込み・イメージ照合し、Tab5 は通常起動、Bulk `status` は取得可能だった。

| 条件 | `Status` | `Device Control` | `Misc Info` | `Misc Control` | IC 走査 |
| --- | --- | --- | --- | --- | --- |
| 変更前・無接触 | `0x04` Idle | `0x00` | `0xDF` | `0x84` | 58 Hz |
| Smart Wake bit 7 オフ・無接触 | 主に `0x04` Idle、時に `0x00` Normal | `0x00` | `0xDF` | `0x04` | 57～58 Hz |
| Smart Wake bit 7 オフ・接触中 | `0x00` Normal | `0x00` | `0xDF` | `0x04` | 57～58 Hz |
| 現行ファームに戻した後・無接触 | `0x04` Idle | `0x00` | `0xDF` | `0x84` | 57 Hz |

接触中の測定では座標フレームが連続して増加し、I²C エラーは 0。Smart Wake は公開プロトコル上、Power Down 後に省電力でジェスチャー検出を続ける機能である。今回の通常動作中は Power Down ではなかった。`0x00F1` の bit 2 は公開資料では Reserved だが、実機では 1 だったため、変更時に保存した。未公開ビットの意味は推定していない。

以前の 4 ms 常時ホスト読み取り試験では I²C 取得が 200～260 回/秒でも IC 走査は 57～58 Hz のままで、ユーザーの体感が悪化したため取り消した。詳細は [更新レート調査](Touch_scan_rate.md)。

## 120/180 Hz を正しく試すために必要なもの

1. **対象の特定**：Tab5 の ST7121 パネル型番、タッチ FW の revision、メーカーが想定するタッチ報告レートを確認する。FW version 1 は BSP のパネル判定に使う値であり、個別パネルの FW revision ではない。
2. **Sitronix または M5Stack の資料**：ST7121 で 120/180 Hz を選ぶタッチ FW Parameter Table または初期化コマンド、適用可能なパネル/FW 版、チェックサム、反映・復帰手順を入手する。設定が DSI 側なら、表示用 vendor init コマンドとタッチ FW 設定の関係も必要。
3. **段階試験**：元の FW/初期化表と測定値を保存し、120 設定を反映、再起動後に Sensing Counter と INT/座標更新間隔、I²C エラー、表示、操作感を測る。成功した場合のみ 180 を試し、失敗時は元の設定へ戻す。

現在の 965 Mbps × 2 lane と同じ表示タイミングのまま**表示自体**を 120 Hz にすると、必要な DPI 画素クロックは約 147 MHz（RGB565 換算約 2.35 Gbps）となり、現行の 1.93 Gbps の DSI 公称値を超える。タッチだけの 120/180 Hz 設定を表示クロックの倍速化で代用できない。なお、ST7121P の仕様は表示とタッチのレートを区別している。

公開資料だけで候補アドレスに値 `120` や `180` を推測書き込みする方法は導けない。共通ホストプロトコルの I²C 仕様上限 400 kHz を超える変更もレート選択にはならない。
