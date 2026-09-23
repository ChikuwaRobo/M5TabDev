# M5Stack Tab5 USB Touchpad

Tab5 を USB-C の Full Speed 端子から標準 USB HID マウスとして Windows PC に接続する ESP-IDF v6.1 プロジェクトです。PC 側の専用ソフトは不要です。Windows Precision Touchpad プロトコルは対象外です。実機はまだないため、USB 列挙と表示・タッチ・給電は未検証です。

## 操作仕様

| 操作 | HID マウスへの変換 |
| --- | --- |
| 1 本指移動 | 相対 X/Y 移動 |
| 1 本指短押し | 左クリック |
| 2 本指短押し | 右クリック |
| 2 本指上下移動 | 縦ホイール。指を下へ動かすと負方向 |
| 1 本指ダブルタップ後、2 回目を保持・移動 | 左ボタンを押したままドラッグ。離すと解除 |

タップは 180 ms 以内、開始点から X/Y 各 12 px 以内。ダブルタップの間隔は 300 ms 以内で、開始位置も各 12 px 以内です。2 本指スクロールは縦移動 8 px で開始し、32 px ごとに 1 ホイール単位を送ります。定数は [gesture.h](main/gesture.h) にまとめています。1 本指感度は初期値 1:1 です。3～5 接点は読み取りますが操作には割り当てません。接点数または ID が変わると移動基準を取り直します。

画面は 1280×720 の横向きで、USB 接続状態だけを表示します。タッチの読み取り元は [app_main.c](main/app_main.c) の `read_touch` 一箇所です。LVGL へタッチ入力デバイスは登録しません。BSP 1.3.1 の表示 IC 判定には ILI9881C/GT911、ST7123、ST7121 の分岐があり、ST7121 の DSI ビットレート 965 Mbps を選ぶため、起動時に同じ ST712x ファームウェア識別値を確認しています。

以前の [調査メモ](Tab5_USB_touchpad_plan.md) にある「公開 BSP は ST7121 未対応」という記述は、今回取得した BSP 1.3.1 のソース確認結果で更新されました。この README と実装を現行仕様とします。

## 構成と環境

- Target: `esp32p4`、ESP-IDF v6.1。
- 直接依存: `espressif/m5stack_tab5 ==1.3.1`、`espressif/esp_tinyusb ==2.3.0`。[manifest](main/idf_component.yml) と [依存ロック](dependencies.lock)。
- USB: `TINYUSB_PORT_FULL_SPEED_0` を明示選択。単一 HID マウス、相対 X/Y、左右ボタン、縦ホイール、4 ms ポーリング。キーボード・CDC は追加しません。
- この PC: EIM の v6.1 が `C:\esp\v6.1\esp-idf` と `C:\Espressif\tools` に導入済み。ホストテストには Visual Studio 2022 の MSVC C コンパイラを使用。

PowerShell でこのディレクトリを開き、次を実行します。最初の行のポリシー変更は現在の PowerShell プロセス内だけです。

```powershell
Set-ExecutionPolicy -Scope Process Bypass -Force
$env:PYTHONUTF8 = '1'
. 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1'
idf.py set-target esp32p4
idf.py build
```

実機入手後の書き込みは、正しいシリアルポートを確認して `idf.py -p COMx flash monitor` を実行します。USB-C 端子は HID Device 接続にも使うため、初回書き込み時のブートローダーへの入り方とポートの切り替わりを確認してください。データ対応 USB-C ケーブルを使います。

ホスト側ジェスチャーテスト:

```powershell
cmake -S host-tests -B host-tests/build -G "Visual Studio 17 2022"
cmake --build host-tests/build --config Release
ctest --test-dir host-tests/build -C Release --output-on-failure
```

2026-09-23 時点で、この PC の EIM v6.1 環境で `idf.py build` に成功し、`build/m5tabpad.bin` を生成しました。上記の MSVC テストも全件成功しています。これらは実機動作の確認とは区別します。

## 実機確認項目とボトルネック

1. USB-C 接続で Windows のデバイス マネージャーに HID 準拠マウスとして列挙されること。抜き差し後も再接続し、押下が残らないこと。USB Type-A 側へ誤配線・誤選択していないこと。
2. Tab5 の基板世代ごとに画面の向き・描画、GT911 / ST7123 / ST7121 の検出、タッチの座標軸と接点 ID を確認すること。特に 90 度回転と ST7121 の DSI 設定は実機で確認すること。
3. PC の USB-C 給電だけで表示・タッチ・USB が安定すること。USB 設定記述子は現時点で最大 500 mA としており、消費電流の実測後に見直すこと。
4. タップ誤認識、ドラッグ開始待ち 180 ms、スクロール方向・量、移動感度、Windows のポインタ加速を操作して確認し、[gesture.h](main/gesture.h) の値を調整すること。
5. USB サスペンド・復帰、連続した素早い操作、長時間動作で HID レポートが詰まらないこと。レポート待ちキューが溢れるとジェスチャー状態をリセットします。

ビルドとホストテストは物理 USB 列挙や給電、表示・タッチの動作を証明しません。実機試験で上記を合格条件とします。
