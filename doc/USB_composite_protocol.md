# USB 複合デバイス仕様（試作 v1）

## HID

- USB FS、VID `303A` / PID `4026`、HID Interrupt IN `0x81`、1 ms、64 バイト。VID/PID は試作用です。製品化には使用権のある ID が必要です。
- Report ID 1: Touchpad。5 接点を並列に持つ 29 バイトの本体。各接点は Confidence 1 bit、Tip 1 bit、Contact ID 4 bit、X/Y 各 16 bit。末尾は Scan Time 16 bit（100 µs 単位）、Contact Count 8 bit、常時 0 のボタン 3 bit とパディング 5 bit。論理座標範囲は横 0–4095、縦 0–2303。センサー座標 1280 × 720 から線形変換します。この変換でセンサー本来の分解能は向上しません。Contact Count は Tip=0 の解除接点を含みます。
- Report ID 2: Device Capabilities。最大 5 接点、Non-Clickable（Discrete-pad）。
- Report ID 3: Certification Status。256 バイト。現在は未認証の試作用データです。Windows 8.1 は対象外です。
- Report ID 4: Input Mode Feature。0=互換マウス、3=PTP。起動・USB 再接続時は 0。
- Report ID 5: Selective Reporting Feature。ビット 0 をタッチ面有効として扱う。
- Report ID 6: 互換マウス。左右ボタンと相対 X/Y・ホイール。

接点が消えたフレームでは同じ ID と直前の座標を Tip=0 で一度報告します。最大 5 接点を超える入れ替わりは旧接点の終了と新接点の開始を 2 報告に分割します。モード変更と OTA 開始時は入力を解除し、すべての指が離れるまで新しい入力を抑制します。

## Vendor Bulk

インターフェース 1 は Bulk OUT `0x02` / IN `0x83`、各 64 バイトです。Microsoft OS 2.0 記述子で WinUSB と Device Interface GUID `{C0318E6E-32E5-4DB7-BA72-56391EA65B7F}` を公開します。要求・応答は以下の小端形式です。

| オフセット | サイズ | 内容 |
| --- | ---: | --- |
| 0 | 4 | ASCII `TPAD` |
| 4 | 1 | プロトコル版 `1` |
| 5 | 1 | コマンド。応答は `command | 0x80` |
| 6 | 2 | ペイロード長。要求上限 1024 バイト |
| 8 | 4 | シーケンス番号。応答で同じ値を返す |
| 12 | 可変 | ペイロード。応答の先頭 1 バイトは状態コード |

| コマンド | 要求データ | 成功時の応答データ |
| --- | --- | --- |
| `0x01` INFO | なし | protocol u8、input mode u8、updating u8、ready u8、running partition subtype u8、partition size u32、boot partition subtype u8、ota0/ota1 state 各 u8、reset reason u8、HID SetFeature/USB reset 回数 各 u32、直近 SET の ID/type/value 各 u8、HID GetFeature 回数 u32、直近 GET の ID u8、OTA 起動段階 u8、タッチ IC 種別 u8（1=GT911、2=ST712x） |
| `0x02` STATS | なし | uptime ms、I²C Hz、reads、frames、errors、last read µs、max read µs、IC 走査 Hz、Sensing Counter（各 u32）。続いて公開レジスタ `0x0001` Status、`0x0002` Device Control、`0x00F0` Misc Info、`0x00F1` Misc Control、各読取成功を示す valid ビット（順に bit 0–3）を各 u8。合計 41 バイト。旧版の 28/36 バイト応答もクライアントは受け付ける |
| `0x03` SET_MODE | 0 または 3 の u8 | なし。診断用の入力モード強制切替 |
| `0x04` TRACE | 次に読む記録番号 u32。`0xffffffff` は最新 | 記録番号 u32、時刻 ms u32、接点数 u8、最初の 2 接点の ID u8・X/Y i16、最初のマウスイベントの X/Y i16・イベント数 u8・ボタン u8、高速経路フラグ u8、GT911 生 ID 2 個を各 4 bit で格納した u8（`0xff` は未取得）。記録がなければ状態コード 6 |
| `0x05` TRACE_RAW | 有効化 1 / 無効化 0 の u8 | なし。GT911 経路のみ診断中に追加の I²C 読み取りを行う |
| `0x06` TOUCH_RAW | 次に読む記録番号 u32。`0xffffffff` は最新 | ST712x の座標レポート原本。レコードがなければ状態 6、ST712x 以外なら状態 7 |
| `0x07` MATRIX_CONTROL | 0=停止、1=有効の u8 | なし。ST712x の差分データ取得要求。1 は 3 秒以内に再送する |
| `0x08` MATRIX_INFO | なし | state u8、package count u8、base address u16、sequence u32、timestamp µs u64、read duration µs u32、error count u32、Prox.Raw support u8 |
| `0x09` MATRIX_PACKET | sequence u32、package index u8 | 指定 package の 101 バイト。古い sequence なら状態 6 |
| `0x0a` MATRIX_PROFILE | sequence u32 | 1D Prox.Raw の 145 バイト（header と最大 72 word）。古い sequence なら状態 6 |
| `0x10` OTA_BEGIN | image size u32、SHA-256 32 バイト | なし。空きスロットの消去を開始 |
| `0x11` OTA_DATA | offset u32、画像データ 1～1020 バイト | なし。offset は直前までの転送長 |
| `0x12` OTA_END | なし | なし。長さ・SHA-256・ESP-IDF イメージを検証し起動先を設定 |
| `0x13` REBOOT | なし | なし。応答後に再起動 |
| `0x14` OTA_ABORT | なし | なし。進行中の更新を中止 |

`TOUCH_RAW` 応答は記録番号 u32、取得開始時刻 µs u64、I²C 読み取り時間 µs u32、デコード結果 u8（0=異常、1=変化なし、2=更新）、IC FW u8、slot 数 u8、レジスタ長 u8、IC の X/Y 範囲各 u16、その後にレジスタ `0x0010` からの生バイト列が続きます。長さは `4 + 7 × slot 数` です。最新 64 レポートを保存し、要求した番号が古すぎる場合は最古の残存レポートを返します。取得は HID 用 I²C 読み取りを複製するだけです。走査カウンタ測定のためにファームが約 1 秒ごとに 2 バイトを別途読みます。ST712x の接点 ID は slot 番号です。

`MATRIX_CONTROL` の初期値は停止です。有効時に限り、タッチタスクが IC の `ExDiffEn` を設定し、座標更新に伴う差分 package を読みます。package を返さないファームウェアでは、IC の対応ビットがある場合に 1D Prox.Raw 取得へ切り替えます。1 回の取得後は差分報告／近接モードを解除し、最短 200 ms 間隔で再取得します。GUI が停止や異常終了した場合も、最後の有効要求から 3 秒で解除します。停止中は追加の I²C 読み取りを行いません。`MATRIX_INFO.state` は 0=停止、1=2D 待機、2=2D 取得済み、3=I²C エラー、4=非対応、5=1D 取得済み、6=1D 待機です。2D package は先頭 2 バイトが ID/Tx/Rx、続く 98 バイトが 7×7 ノードの差分値（符号付き 16 bit、上位バイト先）、最後が checksum です。1D Prox.Raw は 1 バイトのモードと最大 72 個の 16 bit 値です。X/Y チャンネル境界は IC の公開資料に記載がないため GUI 側で仮設定します。

状態コードは `0` 成功、`1` 要求形式エラー、`2` 処理中、`3` デバイス I/O エラー、`4` SHA-256 不一致、`5` offset または画像長の不一致、`6` レポートなし／更新開始前、`7` 対象外のタッチ IC です。クライアントは各要求の応答を待ってから次を送ります。現行 CLI は 512 バイト単位で送信します。

初回の USB Bulk 更新には OTA パーティション表を含むシリアル書き込みが必要です。OTA 更新時にイメージは 2 つの 3 MiB スロットを交互に使います。失敗時は ESP-IDF の rollback またはダウンロードモードからのシリアル書き込みで復旧します。Bulk は認証・暗号化されていないため、接続 PC が更新権限を持ちます。

Microsoft 仕様: [Required HID Top-Level Collections](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-required-hid-top-level-collections)、[Touchpad Collection](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-windows-precision-touchpad-collection)、[Configuration Collection](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-configuration-collection)。
