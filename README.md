# M5Stack Tab5 USB Touchpad

Tab5 を USB-C の Full Speed 端子から標準 USB HID マウスとして Windows PC に接続する ESP-IDF v6.1 プロジェクトです。PC 側の専用ソフトは不要です。現行の USB 記述子はマウスで、Windows Precision Touchpad の HID Collection はまだ実装していません。実機 rev v1.3 / ST7121 で起動・表示とタッチ IC の初期化を確認しました。Windows で USB HID マウスとして列挙され、カーソル移動・左クリック・2 本指スクロールが動作しました。

## 操作仕様

| 操作 | HID マウスへの変換 |
| --- | --- |
| 1 本指移動 | 相対 X/Y 移動 |
| 1 本指短押し | 左クリック |
| 2 本指短押し | 右クリック |
| 2 本指上下移動 | 縦ホイール。指を下へ動かすと負方向 |
| 1 本指ダブルタップ後、2 回目を保持・移動 | 左ボタンを押したままドラッグ。離すと解除 |

タップは 180 ms 以内、開始点から X/Y 各 12 px 以内。ダブルタップの間隔は 300 ms 以内で、開始位置も各 12 px 以内です。2 本指スクロールは縦移動 8 px で開始し、32 px ごとに 1 ホイール単位を送ります。定数は [gesture.h](main/gesture.h) にまとめています。1 本指感度は初期値 1:1 です。3～5 接点は読み取りますが操作には割り当てません。接点数や ID が変わると移動基準を取り直します。ST712x の高速ドライバーは元の接点スロット番号を ID として渡します。詳細は [タッチ性能調査](Tab5_touch_performance_assessment.md) を参照してください。

画面は 1280×720 の横向きで、USB 接続状態だけを表示します。タッチの読み取り元は [app_main.c](main/app_main.c) の `read_touch` 一箇所です。実機で両軸が逆だったため、横向き座標への変換で X/Y をそれぞれ反転しました。LVGL へタッチ入力デバイスは登録しません。BSP 1.3.1 の表示 IC 判定には ILI9881C/GT911、ST7123、ST7121 の分岐があり、ST7121 の DSI ビットレート 965 Mbps を選ぶため、起動時に同じ ST712x ファームウェア識別値を確認しています。

以前の [調査メモ](Tab5_USB_touchpad_plan.md) にある「公開 BSP は ST7121 未対応」という記述は、今回取得した BSP 1.3.1 のソース確認結果で更新されました。この README と実装を現行仕様とします。

チップ資料、割り込み条件、他のドライバーとの比較は [タッチ IC 資料・実装例調査](Tab5_touch_chip_references.md) にまとめています。

## 構成と環境

- Target: `esp32p4`、ESP-IDF v6.1。
- 実機の ESP32-P4 は rev v1.3。IDF v6.1 の既定値は rev v3.1 以降・400 MHz のため、`sdkconfig.defaults` で rev 1.x 系、最小 rev v1.0、360 MHz を選択。rev 3.x 系とは互換ビルドではありません。
- 画面の MIPI DSI フレームバッファを確保するため、Tab5 内蔵の 32 MB PSRAM を有効化。ESP32-P4 の 16-line（HEX）モード、200 MHz を使用します。
- 直接依存: `espressif/m5stack_tab5 ==1.3.1`、`espressif/esp_tinyusb ==2.3.0`。[manifest](main/idf_component.yml) と [依存ロック](dependencies.lock)。
- USB: `TINYUSB_PORT_FULL_SPEED_0` を明示選択。Tab5 の USB-C 配線に合わせ、初期化後に FS OTG を PHY 0（GPIO24/25）へソフトウェアで切り替えます。この時点で USB Serial/JTAG の COM ポートは切断されます。単一 HID マウス、相対 X/Y、左右ボタン、縦ホイール、1 ms ポーリング。キーボード・CDC は追加しません。
- 遅延対策: FreeRTOS tick 500 Hz、USB HID の 1 ms ポーリング。ST7121/ST7123 では [高速ドライバー](main/st712x_fast.c) が I²C 400 kHz で全接点を一括読みし、GPIO23 の立下りで処理タスクを起こします。4 ms の監視周期と 50 ms ごとの再同期を残します。I²C エラーが連続 3 回起きると 100 kHz に戻します。GT911 は BSP の読み取りを 4 ms 周期で継続します。IC の走査周期と改修版の操作感は実機で測定します。
- この PC: EIM の v6.1 が `C:\esp\v6.1\esp-idf` と `C:\Espressif\tools` に導入済み。ホストテストには Visual Studio 2022 の MSVC C コンパイラを使用。

PowerShell でこのディレクトリを開き、次を実行します。最初の行のポリシー変更は現在の PowerShell プロセス内だけです。

```powershell
Set-ExecutionPolicy -Scope Process Bypass -Force
$env:PYTHONUTF8 = '1'
. 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1'
idf.py set-target esp32p4
idf.py build
```

書き込みは、正しいシリアルポートを確認して `idf.py -p COMx flash` を実行します。この実機ではダウンロードモードの USB Serial/JTAG が COM207 でした。HID 動作のため USB-C を FS OTG へソフトウェアで切り替えると COM ポートは使えません。再書き込み時は、データ対応 USB-C ケーブルを接続したままリセットボタンを緑色 LED が速く点滅するまで約 2 秒長押しして離し、ダウンロードモードへ戻します。ポート番号は再確認してください。

ホスト側ジェスチャー・ST712x フレームデコードテスト:

```powershell
cmake -S host-tests -B host-tests/build -G "Visual Studio 17 2022"
cmake --build host-tests/build --config Release
ctest --test-dir host-tests/build -C Release --output-on-failure
```

2026-09-26 時点で、この PC の EIM v6.1 環境で `idf.py build` に成功し、`build/m5tabpad.bin` を生成しました。MSVC のジェスチャー・フレームデコードテストも全件成功しています。実機ログでは ESP32-P4 rev v1.3、32 MB PSRAM 初期化とメモリテスト、ST7121 の判定、画面およびタッチ IC の初期化を確認しました。以前の版は Windows が `USB\VID_303A&PID_4004\TAB5` を `USB Input Device`、`HID\VID_303A&PID_4004` を `HID-compliant mouse` として認識しました。今回の高速ドライバー版は COM207 への書き込みとハッシュ検証が成功し、通常起動後に画面の `USB connected` 表示、Windows の同じ USB 入力デバイス・HID マウス列挙を確認しました。実機で 1 本指移動・タップ・2 本指スクロールが正常に動作しました。I²C の実速度、割り込み間隔、接点 ID の安定性、操作感の定量比較は未測定です。

## 実機確認項目とボトルネック

1. USB-C 接続で Windows のデバイス マネージャーに HID 準拠マウスとして列挙されること。抜き差し後も再接続し、押下が残らないこと。USB Type-A 側へ誤配線・誤選択していないこと。
2. Tab5 の基板世代ごとに画面の向き・描画、GT911 / ST7123 / ST7121 の検出、タッチの座標軸と接点 ID を確認すること。特に 90 度回転と ST7121 の DSI 設定は実機で確認すること。
3. PC の USB-C 給電だけで表示・タッチ・USB が安定すること。USB 設定記述子は現時点で最大 500 mA としており、消費電流の実測後に見直すこと。
4. タップ誤認識、ドラッグ開始待ち 180 ms、スクロール方向・量、移動感度、Windows のポインタ加速を操作して確認し、[gesture.h](main/gesture.h) の値を調整すること。
5. USB サスペンド・復帰、連続した素早い操作、長時間動作で HID レポートが詰まらないこと。レポート待ちキューが溢れるとジェスチャー状態をリセットします。

ビルドとホストテストは給電やタッチ操作の動作を証明しません。USB 列挙は実機で確認済みです。未確認の項目は実機試験で合格条件とします。
