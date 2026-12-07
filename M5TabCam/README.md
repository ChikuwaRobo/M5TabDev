# M5TabCam

M5Stack Tab5の内蔵カメラからUSBで映像を受け取り、PC側でオレンジ色のボールを検出するテスト実装です。PCのプレビューで映像、検出枠、色マスクを確認しながらHSVしきい値を調整できます。Tab5単体で検出するモードと、全画面の最大輝度点灯・消灯を使う光学遅延計測もあります。

## PCで映像と検出結果を確認する

ESP-IDFモニターなど、Tab5のCOMポートを使っているアプリを閉じてから実行します。uvがスクリプトの依存パッケージを用意します。USB Serial/JTAGが1台ならCOMポートを自動で選択します。

~~~powershell
uv run tools\tab5_camera.py --port COM40
~~~

高速モードは160×90、詳細モードは320×180です。詳細モードには `--resolution detail` を指定します。詳しい操作とUSB形式は[PC側の操作とUSB映像](doc/usb-video.md)にあります。

## ファームウェアのビルドと書き込み

WindowsのESP-IDF v6.1環境で実行します。

~~~powershell
$env:PYTHONUTF8 = '1'
. 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1'
idf.py build
~~~

- 初回書き込みはTab5をダウンロードモードにして `idf.py -p COMx flash` を実行します。起動後のCOM番号はUSB Serial/JTAGの番号です。
- M5TabPadが動作中なら、M5TabPadの `tools\tabpad_usb.py update <m5tabcam.binの絶対パス>` で空きOTAスロットに書き込めます。有効なカメラフレームを取得した時点で新しいスロットを確定します。以前のイメージに戻すには、ストリーミングと計測を終了した状態でUSBシリアルから小文字の `r` を送ります。

Tab5単体の検出と光学遅延の操作は[計測手順](doc/measurement.md)、接続機で確認した転送速度・検出結果・光学遅延は[実機評価](doc/results.md)にあります。
