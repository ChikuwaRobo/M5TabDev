# M5Stack Tab5 USB Precision Touchpad 試作

ESP-IDF v6.1 / ESP32-P4 向けの USB 複合デバイスです。Tab5 の USB-C Full Speed ポートから、Windows Precision Touchpad 互換の HID インターフェースと、診断・ファーム更新用の Vendor Bulk インターフェースを同時に公開します。タッチ入力は最大 5 接点です。

この実装は Windows Precision Touchpad の HID 仕様を目指す試作であり、Microsoft の認証は受けていません。現在の実機では Windows が自動で PTP モード 3 に切り替え、1 本指移動・タップ・2 本指スクロールが動作しています。接点数の上限、物理寸法、ノイズ・遅延、Windows の全ジェスチャーは引き続き評価が必要です。

## 構成

| USB インターフェース | 内容 |
| --- | --- |
| 0: HID | Touchpad、Configuration、互換 Mouse の各 Top Level Collection。PTP は絶対座標・最大 5 接点・Scan Time、Mouse は相対 X/Y・左右ボタン・縦ホイール。 |
| 1: Vendor Bulk | OUT `0x02` / IN `0x83`、64 バイトパケット。Microsoft OS 2.0 記述子で WinUSB を割り当てる。 |

電源投入時は互換マウスの入力モード 0 で始まります。Windows が Feature Report で入力モード 3 を要求すると、すべての接点が離れた後に PTP 報告へ切り替えます。USB 再接続時はモード 0 に戻します。PTP の画面は横向き 1280 × 720、座標の原点は左上です。マウスモードでは 1 本指移動、短いタップ、2 本指タップ、2 本指スクロール、ダブルタップ保持によるドラッグを使えます。しきい値は [gesture.h](main/gesture.h) にあります。

ST7121/ST7123 は INT 通知を優先し、50 ms の予備読み取りを行い、座標テーブルのスロット番号を接点 ID として使います。IC 自身の走査周波数は `status` または GUI の Sensing Counter 値で確認します。BSP 経路では IC の ID を優先し、ID が重複した場合に限り位置から補います。LVGL にはタッチ入力を登録せず、表示と USB 接続状態に使います。接続した実機は ST712x 経路で 400 kHz I²C、2 接点の ID `(0, 1)` を確認しました。

## ビルドと初回書き込み

この PC では EIM の v6.1 環境を使います。依存は `m5stack_tab5 1.3.1` と `esp_tinyusb 2.3.0` に固定されています。

```powershell
Set-ExecutionPolicy -Scope Process Bypass -Force
$env:PYTHONUTF8 = '1'
. 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1'
idf.py build
cmake -S host-tests -B host-tests/build -G 'Visual Studio 17 2022'
cmake --build host-tests/build --config Release
ctest --test-dir host-tests/build -C Release --output-on-failure
```

初回は OTA 用の [パーティション表](partitions.csv)も必要なので、Tab5 をダウンロードモードにして `idf.py -p COMx flash` を実行します。ダウンロードモードは USB-C 接続のままリセットを緑 LED が速く点滅するまで約 2 秒長押しし、離します。書き込み後、リセットを短く押して通常起動します。COM 番号は Windows で再確認してください。通常起動中の USB-C は HID/Bulk に切り替わり、Serial/JTAG の COM ポートは消えます。

## Windows 側の診断・更新

Windows 標準の WinUSB ドライバーを使い、追加アプリや Python パッケージは不要です。[操作ツール](tools/tabpad_usb.py)は Python 3 で動きます。

```powershell
C:\Python313\python.exe tools\tabpad_usb.py status
C:\Python313\python.exe tools\tabpad_usb.py trace --seconds 15
C:\Python313\python.exe tools\tabpad_usb.py update build\m5tabpad.bin
C:\Python313\python.exe tools\tabpad_usb.py reboot
```

`trace` は接点座標、接点 ID、マウス移動イベントを `touch_trace.csv` に記録します。`status` の OTA boot stage は更新先の起動位置を示します（1: `app_main` 開始、2: 表示初期化完了、3: USB 初期化完了、4: 更新確定）。

`status` は USB 入力モード、OTA スロット・状態、HID Feature Report 回数、I²C 読み取り統計を表示します。`mode 3` / `mode 0` は PTP/互換マウスを診断用に切り替えます。`update` はイメージを SHA-256 で照合して空き OTA スロットへ書き込み、次回起動先を設定して再起動します。実機で新スロット `0x11` の起動、更新確定、再起動後の維持まで確認しました。USB 切断・転送エラー時には進行中の更新を中止します。更新に認証機構はないため、信頼できる PC とケーブルでのみ利用してください。USB 更新が失敗して起動できない場合はダウンロードモードから `idf.py -p COMx flash` で復旧します。

コマンドのバイナリ形式と状態コードは [USB 複合デバイス仕様](USB_composite_protocol.md)に記載しています。

## 実機確認

1. Windows のデバイス マネージャーで HID Touchpad と WinUSB Vendor インターフェースが認識されることを確認する。
2. `status` でモード 3、I²C 読み取り統計を確認する。
3. 1～5 本指の接点追従、指を離したときの解除、Windows のスクロール・ジェスチャー・クリックを確認する。
4. USB 抜き差し、スリープ復帰、OTA 更新と再起動を確認する。
5. IC ごとの座標範囲・接点 ID・読取周期・遅延を計測し、PTP の物理寸法としきい値を調整する。

参照資料: [120/180 Hz 設定調査と実機試験](ST7121_120_180Hz_research.md)、[更新レート調査と実測](Touch_scan_rate.md)、[タッチ性能調査](Tab5_touch_performance_assessment.md)、[タッチ IC 資料](Tab5_touch_chip_references.md)、[初期実装計画](Tab5_USB_touchpad_plan.md)。
