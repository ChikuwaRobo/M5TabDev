# PaperS3 / Paper v1.1 のタッチパッド用途評価

調査日: 2026-09-26。ここでの「v1.1」は **M5Paper v1.1 (K049-B)** と解釈する。PaperS3 にも基板版 v1.1 があるため、候補名を混同しない。

## 結論

- **USB 接続を優先する試作なら PaperS3。** ESP32-S3 の USB Full Speed デバイス機能を USB-C から使い、標準 HID マウスと Vendor Bulk 診断インターフェースを構成できる見込み。現行のジェスチャー処理、HID/Bulk のプロトコル、PC 側 GUI は移植候補になる。
- **Paper v1.1 は BLE HID マウスとしてなら使用可能。** 本体 USB-C は USB-UART 変換器に接続されており、ファームから直接 USB HID デバイスとして振る舞えない。USB-C は給電・書き込み・シリアル診断に使い、PC へのポインタ入力は BLE HID over GATT にする。
- **Windows Precision Touchpad 準拠が最優先なら、現時点では両方とも選定しない。** M5Stack は両製品のタッチを 2 点対応と公称する一方、Microsoft の仕様は同時 3 点以上を求める。GT911 単体は最大 5 点を扱えるが、搭載パネルが 3 点以上を安定して出せる根拠にはならない。GT911 データシートの公称報告レートも 100 Hz で、Precision Touchpad の単点 125 Hz という性能目標を満たす保証がない。

## 比較

| 項目 | M5PaperS3 | M5Paper v1.1 |
| --- | --- | --- |
| SoC | ESP32-S3R8 | ESP32-D0WDQ6-V3 |
| PC への入力 | USB-C のネイティブ USB Full Speed HID を第一候補。BLE HID も選択可能 | BLE HID を第一候補。本体 USB-C は USB-UART |
| 診断・更新 | USB HID + Vendor Bulk 複合構成を検討。通常の USB Serial/JTAG とアプリ USB は内部 PHY を共有するため、書き込み手順は別途設計 | USB-UART で書き込みとログ取得。BLE 接続中も独立して使用可能 |
| タッチ | GT911、製品公称 2 点。I²C SDA=GPIO41、SCL=GPIO42、INT=GPIO48 | GT911、製品公称 2 点。I²C SDA=GPIO21、SCL=GPIO22、INT=GPIO36 |
| 画面 | 4.7 型、960×540 EPD | 4.7 型、540×960 EPD、表示領域 58.32×103.68 mm |
| 実装上の負担 | `esp32s3` 用の新規基板層、GT911 ドライバ、EPD 初期化、USB/電源制御 | `esp32` 用の新規基板層、GT911 ドライバ、EPD 初期化、BLE ペアリング・再接続 |

製品仕様とピン配置は [PaperS3](https://docs.m5stack.com/en/core/PaperS3) と [Paper v1.1](https://docs.m5stack.com/en/core/m5paper_v1.1) による。PaperS3 の USB デバイス機能と複合デバイス対応は [Espressif の ESP32-S3 USB ガイド](https://docs.espressif.com/projects/esp-usb/en/latest/esp32s3/usb_device.html) による。Paper v1.1 の USB-UART 接続は製品ページの PinMap に記載されている。

## タッチ速度と精度の見込み

現行 Tab5 実機の ST7121 走査は [実測](../ST7121_120_180Hz_research.md)で約 57～58 Hz。GT911 の[データシート](https://www.olimex.com/Products/OLinuXino/LCD/_resources/GT911_Datasheet.pdf)は報告レート 100 Hz、最大 5 点を記載する。**PaperS3 / Paper v1.1 の実機で 100 Hz 出るという測定結果ではない**。タッチ電極とコントローラの構成が Tab5 と異なるため改善の可能性はあるが、遅延・ジッター・接点精度を含めて実測が必要。

[GT911 Programming Guide](https://community.nxp.com/pwmxy87654/attachments/pwmxy87654/imx-processors/177678/1/GT911%20Programming%20Guide_v0.1%20%281%29.pdf)には `0x804C` の最大接点数、`0x8055` の低電力移行時間、`0x8056` の座標報告周期（`5+N` ms）、`0x8057/0x8058` の座標報告しきい値がある。これらは設定可能な**報告条件**であり、パネルの実走査が設定値まで速くなる保証ではない。設定を試す際は元の設定領域を保存し、チェックサムと更新手順を守り、INT 発生間隔と PC 到着間隔を別々に測る。速さのためにフィルタやしきい値を無条件で弱めると、ジッターや誤検出が増える可能性がある。

電子ペーパーの画面更新は遅いが、タッチは別 IC の GT911 が処理する。操作中の表示更新を最小限にすれば、画面描画が毎回タッチ報告を待たせる必要はない。ただし、表示ドライバの長い処理や共有 I²C の競合が実際に起きないかは実装で確認する。

[Microsoft の Precision Touchpad 接点仕様](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-windows-precision-touchpad-collection)は同時 3～5 接点を求める。[HCK 向け性能ガイド](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-module-design-for-windows-hck-requirements)は単点 125 Hz、複数点 100 Hz を目安にする。2 点用パネルで HID の最大接点数だけ 3～5 に偽装することはしない。USB または BLE の HID マウスとして 1 本指移動、タップ、2 本指スクロールなどをファーム側で処理する方針が現実的。

## 移植方針

1. 既存 Tab5 プロジェクトは維持し、PaperS3 は `esp32s3`、Paper v1.1 は `esp32` の別ターゲットとして基板依存部分を分ける。ジェスチャー状態機械とホスト側テストを共用する。
2. タッチ取得は GT911 から ID・座標・面積を直接読み、INT 通知を優先する。受信時刻と IC のフレーム更新を記録し、LVGL や画面描画から独立させる。
3. PaperS3 は USB HID マウスを先に実装し、次に Vendor Bulk 診断を追加する。[ESP-IDF の USB ガイド](https://docs.espressif.com/projects/esp-usb/en/latest/esp32s3/usb_device.html)に従い、アプリ USB とダウンロード時の USB Serial/JTAG の切替を確認する。既存 PTP レポートは最大接点数と性能が実測で満たされるまで移植対象にしない。
4. Paper v1.1 は [Espressif の BLE HID デバイス例](https://github.com/espressif/esp-idf/blob/master/examples/bluetooth/esp_hid_device/README.md)を基礎に、マウス記述子、ペアリング、再接続、切断時のボタン解除を実装する。BLE 接続間隔と Windows 側遅延は PC に左右されるため、USB と同等の応答性は未確認。
5. 画面は静的な操作面と接続状態に絞る。電子ペーパーの更新を入力ホットパスから外す。PaperS3 の表示ライブラリや M5Stack の ESP-IDF サンプルには既存 IDF v6.1 との互換性確認が必要。

## 実機入手後の採否試験

1. GT911 の製品 ID と元の設定領域を保存する。`0x804C` の値を読み、**実際に** 3 本以上の接点が独立した ID・座標で報告されるか試す。公称 2 点を覆すには再現性が必要。
2. 1 点・2 点で 10 秒以上動かし、INT と生座標の新規フレーム数、間隔分布、欠落、接点 ID の安定性を測る。USB/BLE 到着レートとカーソル体感も別々に記録する。
3. GT911 の `0x8055`～`0x8058` を読み、設定を変更する場合は一項目ずつ元値・実測・ジッターを対比する。`0x8056` の最短設定だけから 120/180 Hz 動作を主張しない。
4. PaperS3 は Windows で USB HID マウスの列挙、Bulk 診断、抜き差し、スリープ復帰、給電とダウンロードモードを確認する。Paper v1.1 は BLE ペアリング、再接続、接続間隔、USB-UART 書き込みとの共存を確認する。
5. 単点で安定 125 Hz、複数点で安定 100 Hz、3 点以上の安定報告、精度が確認できなければ Precision Touchpad 化は見送る。単なるマウス用途なら、使用感と遅延の改善を採否基準にする。
