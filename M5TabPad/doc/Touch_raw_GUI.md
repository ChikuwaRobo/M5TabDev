# タッチ IC 座標レポート表示

Tab5 の ST7121/ST7123 が返したレジスタ `0x0010` からの座標レポートを、既存の WinUSB Vendor Bulk インターフェース経由で表示します。HID 処理が読んだバイトを複製するため、診断のための I²C 転送は増えません。

```powershell
C:\Python313\python.exe tools\touch_debug_gui.py
```

GUI は自動接続・再接続します。画面上に現在の有効接点、slot ID、横向き画面座標、IC の生 X/Y、レジスタの全バイト、I²C 読み取り時間を表示します。直近 1 秒の I²C 取得回数、座標を含むレポート回数、差分マトリクス取得回数を Hz で常時表示します。「IC 走査」はレジスタ `0x000A–0x000B` の Sensing Counter 差分を約 1 秒ごとに測った値です。I²C 取得・座標レポートは同じ走査フレームの再読を含み得るので、真の走査レートとは区別します。最大 20,000 座標レポートの履歴を CSV 保存できます。`gaps` は Bulk 側リングまたは GUI 側で取りこぼしたレポート数です。

座標レポートは 4 バイトのヘッダーと、slot ごとに 7 バイトです。各 slot の第 5 バイトは **Touch Area**、第 6 バイトは **Touch Intensity**、第 7 バイトは予約領域です。これは ST7123 の公開プロトコルで定義された名称です。Area は接触面積の単一指標であり、X/Y 別の幅は定義されていません。Intensity は信号強度の指標として扱い、力の単位を持つ押圧値とは扱いません。`result=1` は IC が座標変化なしを示したレポートで、この場合の接点表示は直前の座標を維持します。

座標画面では Touch Area を円の大きさ、Touch Intensity を色で示します。生値 0～255 の固定スケールで、円の半径は `5 + 27√(Area/255)` ピクセル、色は 0=青、128=黄、255=赤の補間です。画面下部に凡例を表示し、各接点の数値も併記します。表示円の大きさは診断用であり、接触面積の物理単位ではありません。

類似例として、[Microchip maXTouch の T100 報告](https://developerhelp.microchip.com/touch%3Atouchscreen-interface-with-maxtouch-studio-lite)も接点の Area と信号ピークを分けて示します。これは ST712x の Intensity の較正方法を保証するものではなく、GUI で両者を別の生値として表示する根拠です。[Linux multitouch protocol](https://docs.kernel.org/input/multi-touch-protocol.html) でも接触サイズと圧力は別の量で、X/Y の幅には明示的な major/minor 軸が必要です。ST712x の単一 Area バイトから幅や形状を復元しません。

「マトリクス／X・Y 分布を取得」は初期状態ではオフです。オンにすると、まず IC が公開する 7×7 ノードの差分 package を試み、Tx/Rx 番号に配置したヒートマップを表示します。この実機のファームウェアが差分 package を返さない場合、Prox.Raw の 1D チャンネル分布に切り替えます。電極番号と画面の向き・ピクセル座標の対応は未校正です。1D の X/Y チャンネル境界は公開レジスタから取得できないため、GUI の仮境界を調整してください。オンの間は I²C が律速となって HID の応答が鈍る可能性があります。オフに戻すと IC の差分報告／近接モードを解除し、追加の I²C 読み取りを止めます。GUI 異常終了時にも 3 秒の期限で解除します。履歴は最大 100 回分を CSV 保存できます。

**この実機での結果:** 指を動かしても2D差分の package 数は 0、`0x00F0` の `SupportProximity` ビットも 0 でした。したがって、この個体の現行タッチ IC ファームウェアからは公開レジスタ経由で2Dマトリクスも1D Prox.Raw も取得できません。GUI は `unsupported` と表示します。座標レポートの取得には影響せず、マトリクスをオフにした後の診断状態も停止に戻ることを確認しました。別のタッチ IC ファームウェアで差分報告または Prox.Raw が有効なら、同じ GUI で表示できます。起動時の `0x00F0` 能力確認は1回だけで、オフの間にマトリクス用の I²C 読み取りは発生しません。

GUI は Bulk コマンド `STATS` を 1 秒ごとに読み、IC の走査カウンタ差分と PC に届くレポート数を別々に示します。IC の実走査は無接触・接触中とも 57～58 Hz でした。ホスト側だけを約 4 ms 周期で取得する試験では I²C 取得が約 200～260 回/秒になったものの、操作感が悪化したため取り消しました。現行ファームは INT 通知を優先し、50 ms の予備読み取りを行います。詳細は[更新レート調査](Touch_scan_rate.md)を参照してください。

資料: [Sitronix ST7123 Interface Protocol V01.11](https://dl.espressif.com/AE/esp-iot-solution/ST7123%2BTDDI%2BInterface%2BProtocol%2BV01.11.pdf) の Reporting Table（Touch Area/Intensity）と Reporting Differ table（ExDiffEn、7×7 ノード）。

GUI と `tools/tabpad_usb.py` の他のコマンドは、同じ Bulk 応答を競合して読むため同時に起動しないでください。ファーム更新後の実機で GUI 表示、接点の追従、CSV、取りこぼしを確認します。
