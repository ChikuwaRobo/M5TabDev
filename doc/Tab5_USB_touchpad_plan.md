# M5Stack Tab5 を USB タッチパッドとして使うための初期調査・実装案（履歴）

この文書は実機入手前の計画を記録したものです。現在の実装仕様、実測結果、ビルド手順は [プロジェクト README](../README.md) と [技術資料一覧](README.md)を参照してください。

調査日: 2026-09-23 / 対象 PC: Windows 11 Home 64-bit

## 結論

実現可能性は高い。Tab5 のタッチ座標を ESP32-P4 で読み、USB HID の相対座標マウスとして USB Type-C から PC に送れば、Windows 側の専用アプリや独自ドライバーなしでカーソル操作できる見込み。M5Stack は Tab5 の USB-C Full Speed HID キーボード動作を公式に案内し、Espressif は ESP32-P4 用 TinyUSB HID キーボード・マウス例を提供している。ただし、この PC に Tab5 は接続されていないため、実機の表示・タッチ IC、USB 列挙、電源供給は未確認。

「タッチパッドのように」は、まずデバイス側でジェスチャーをマウス移動・ボタン・ホイールへ変換する方式とする。Windows Precision Touchpad として認識させる方式は、別の HID ディスクリプタ、複数接点の報告、Feature Report、ホストとのモード交渉が必要になるため第 2 段階の検討事項。

## 根拠となるハードウェア構成

| 項目 | 確認結果 | 設計上の意味 |
| --- | --- | --- |
| 本体 | ESP32-P4、5 インチ 1280×720 タッチ画面 | タッチ取得と USB HID 処理を本体だけで実施可能 |
| PC 接続 | USB Type-C は USB 2.0 OTG。M5Stack 公式の Tab5 Keyboard HID モードでは `USBC OTG (FS)` を PC に USB-C 直結している | 本件の接続先は Type-C、Full Speed コントローラ |
| 別の USB 端子 | USB Type-A は High Speed USB PHY 側の例もある | USB-C と混同しない。Type-A オス同士の接続は本案で使わない |
| タッチ IC | GT911、ST7123、ST7121 など製造版で異なる | BSP または実機検出に基づく初期化が必要 |
| USB 実装 | ESP32-P4 は FS と HS の OTG コントローラを持つ。`esp_tinyusb` は既定で HS ポートを使う版がある | USB-C には FS ポートを明示して初期化する |

注意: M5Stack の Arduino 版 USB HID Keyboard サンプルは、そのページ内で Tab5 の USB Type-A 端子だけで動くと注記されている。USB-C 案の参考にする場合は、そのまま移植しない。

## 主なボトルネックと対処

| 優先 | 要因 | 発生時の見え方 | 対処・最初の検証 |
| --- | --- | --- | --- |
| 高 | USB ポートの選択ミス。P4/TinyUSB の既定は HS の場合がある | Windows に HID が現れず、従来の COM ポートだけ見える | FS ポートを明示。まず USB-C で公式 HID サンプルの列挙を確認 |
| 高 | Tab5 の画面・タッチ IC の個体差 | 画面が出ない、タッチ座標が取れない | GT911 と ST7123/ST7121 を実機で識別。Espressif BSP の公開依存一覧は ST7121 を明記していないため、その個体では M5Stack UserDemo の ST7121 実装を採用・移植する |
| 中 | USB-C の書き込み・ログと HID 列挙の切り替え | ファーム書き込み後に COM 番号や USB デバイス名が変化 | ダウンロードモードへの入り方を確認し、HID 動作中のログは画面表示または別経路を用意 |
| 中 | タッチ誤検出・接点 ID の入れ替わり | カーソル飛び、誤クリック、スクロールの暴発 | 接点状態機械、移動閾値、タップ判定、接点数が変わった際の基準点リセット |
| 中 | Windows のポインタ加速・ホイール設定 | 感度やスクロール量が想定と違う | デバイス側のゲイン・デッドゾーンを調整可能にし、実機で測定 |
| 低 | 画面更新がタッチ・USB 送信を妨げる | カーソル遅延・周期むら | 描画は状態変更時だけ、タッチ処理と USB レポートは独立タスク/キューで処理 |

## 提案する実装仕様

### 第 1 段階: USB HID マウス

- 接続: Tab5 USB Type-C ⇔ Windows PC のデータ対応 USB ケーブル。Tab5 は USB Device、PC は USB Host。
- USB: ESP-IDF + `esp_tinyusb`。対象ポートを Full Speed に固定。標準 HID マウスのディスクリプタを使用し、相対 X/Y、左/右ボタン、垂直ホイールを報告。初期段階はキーボード機能を付けない。
- タッチ処理: 画面の操作領域を使い、1 接点の移動差分をカーソルの相対移動へ変換。指を置いた瞬間と接点数が変わった瞬間は移動レポートを送らず基準点を更新。HID の符号付き移動範囲を超える差分は分割またはクリップする。
- ジェスチャー: 1 本指の短いタップで左クリック。2 本指の同方向移動で縦スクロール。右クリックは画面端の明示ボタンから開始し、2 本指タップは安定後に追加する。ドラッグは左ボタン領域を押したまま 1 本指で移動する方式から始める。
- 判定パラメータ初期案: タップ上限 180 ms、移動許容 12 px、スクロール開始閾値 8 px、タッチ取得 60 Hz 以上を目標。いずれも実測で調整する仮値。
- UI: 操作領域、左/右ボタン、USB 接続状態、感度を表示。タッチ位置のデバッグ表示は開発時だけ有効化。画面の回転と座標変換を一致させる。
- 切断時: ボタン押下状態を解除し、再接続後の最初の接点を新しい基準点として扱う。電源投入直後に意図しない移動やクリックを送らない。
- PC 側: Windows 標準 HID ドライバーを使用。追加アプリは不要。

### 第 2 段階の候補

- 2 本指タップ右クリック、横スクロール、ダブルタップ後のドラッグ、感度・加速度の保存。
- Windows Precision Touchpad としての認識は別仕様。Windows のネイティブ多指ジェスチャーやタッチパッド設定との統合が必要な場合だけ着手する。

## この PC の現状

| 項目 | 確認値 |
| --- | --- |
| OS | Windows 11 Home 64-bit、ビルド 26200 |
| Git | 2.47.1 |
| VS Code | 1.138.0、C/C++・CMake 拡張、`espressif.esp-idf-extension` 2.2.0 あり |
| ESP-IDF / EIM | ユーザーが EIM で v6.1 を導入済み。`C:\esp\v6.1\esp-idf`、ツールは `C:\Espressif\tools`。有効化後の `idf.py --version` は `ESP-IDF v6.1` |
| CMake / Ninja | 通常の PATH では 3.28.1 / 1.11.1（STM32CubeCLT 由来）。IDF 環境では 4.0.3 / 1.12.1（EIM 由来） |
| Python / コンパイラ | 通常の `python` は別プロジェクトの `.venv` 内 3.13.5。IDF 環境では `C:\Espressif\tools\python\v6.1\venv` が有効になり、RISC-V コンパイラも解決できる |
| Arduino | Arduino15 に Espressif `esp32` コア 3.2.0 あり。この版のローカル実装は P4 の TinyUSB Device に HS ポートを使う。`M5Tab5` 専用ボード定義は見つからず、汎用 `ESP32P4 Dev Module` はある |
| Tab5 接続 | 現在列挙中の M5Stack/Espressif またはシリアルポートは見つからないため、実機確認は未実施 |

## 追加セットアップ案

1. **完了:** VS Code の公式 `Espressif IDF` 拡張を追加。
2. **完了:** EIM で Windows 用 ESP-IDF v6.1 と専用 Python 環境、RISC-V ツールチェーン、CMake/Ninja を導入。通常の PowerShell では `idf.py` は PATH 上に出ず、IDF 環境の有効化が必要。通常の `python` が別案件の仮想環境を指すため、IDF 専用 Python を使用する。
3. **完了:** 新規アプリ用に正式リリース済みの **ESP-IDF v6.1** を導入・選択。Espressif の ESP-BSP は 6.1 をサポート対象とし、Tab5 BSP と `esp_tinyusb` の公開依存条件も 6.1 を除外していない。ただし Tab5 の表示・タッチ・USB-C HID を組み合わせた実機ビルドは未検証。M5Stack の工場ファーム `M5Tab5-UserDemo` をそのままベースにする場合に限り、公式推奨の v5.4.2 を別環境として使う。`esp_tinyusb` の API は世代差があるため、コードと依存コンポーネントの版を固定する。
4. ESP-IDF プロジェクトの target を `esp32p4` に設定し、Tab5 BSP (`espressif/m5stack_tab5`) と `esp_tinyusb` 2 系を依存に追加する。タッチ初期化、USB FS 初期化、HID マウス送信を別モジュールにする。実機が ST7121 なら BSP 対応を確認し、未対応なら M5Stack UserDemo のドライバーを利用する。
5. データ対応 USB-C ケーブルを用意。Windows に標準 USB Serial/JTAG ドライバーが自動適用されるか確認する。書き込み時は Tab5 の Reset ボタンを約 2 秒押して緑 LED が速く点滅するダウンロードモードに入れる。
6. `idf.py --version`、`idf.py set-target esp32p4`、ビルド、USB 書き込み、HID 列挙、タッチ操作の順で確認する。Windows のデバイス マネージャーで HID 準拠マウスが現れることを確認する。

通常の PowerShell では実行ポリシーによって EIM の有効化スクリプトがブロックされた。現在の PowerShell プロセスだけで `Set-ExecutionPolicy -Scope Process Bypass -Force` を実行し、`C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1` を読み込むと `idf.py --version` が成功した。永続的な実行ポリシーの変更はしていない。EIM は Unicode 設定に関する警告も出したが、バージョン確認は成功した。

Tab5 への書き込みと実機 USB HID 動作確認は行っていない。

## 実機での合格条件

1. USB-C だけで起動・HID マウスとして列挙し、再接続しても列挙できる。
2. 指を置くだけではカーソルが飛ばず、1 本指移動、タップ、左右クリック、ドラッグ、2 本指スクロールが動く。
3. 接点数の変化、指の離脱、USB 切断・再接続時にボタン押下が残らない。
4. Tab5 の表示・タッチ IC の実機版で動き、少なくとも Windows のデスクトップと一般アプリで操作できる。

## 参考資料

- [M5Stack Tab5 製品資料](https://docs.m5stack.com/en/core/Tab5)
- [M5Stack Tab5 Keyboard: USB-C FS HID モード](https://docs.m5stack.com/en/guide/input_device/tab5_keyboard)
- [M5Stack Tab5 Arduino Keyboard サンプル: USB-A 制限](https://docs.m5stack.com/en/arduino/projects/tab5/tab5_keyboard)
- [Espressif ESP32-P4 USB Device Stack と HID サンプル](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32p4/api-reference/peripherals/usb_device.html)
- [Espressif esp_tinyusb v2: P4 で FS ポートを明示選択](https://github.com/espressif/esp-usb/blob/master/docs/device/migration-guides/v2/tinyusb.md)
- [ESP-IDF v6.1 リリース](https://github.com/espressif/esp-idf/releases/tag/v6.1)
- [ESP-BSP の ESP-IDF 対応表](https://github.com/espressif/esp-bsp)
- [Tab5 BSP 1.3.1 の依存条件](https://components.espressif.com/components/espressif/m5stack_tab5/versions/1.3.1/dependencies?language=en)
- [Espressif Tab5 BSP](https://github.com/espressif/esp-bsp/blob/master/bsp/m5stack_tab5/README.md)
- [M5Stack UserDemo ビルド手順と推奨 IDF 版](https://docs.m5stack.com/en/esp_idf/m5tab5/userdemo)
- [Espressif VS Code 拡張と ESP-IDF 導入手順](https://docs.espressif.com/projects/vscode-esp-idf-extension/en/latest/installation.html)
- [Microsoft: HID マウスの標準ドライバー](https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/keyboard-and-mouse-hid-client-drivers)
- [Microsoft: Windows Precision Touchpad プロトコル](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-protocol-implementation)
