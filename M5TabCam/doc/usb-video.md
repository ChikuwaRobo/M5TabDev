# PC側の操作とUSB映像

## プレビューとしきい値調整

~~~powershell
uv run tools\tab5_camera.py --port COM40
uv run tools\tab5_camera.py --port COM40 --resolution detail
~~~

左にRGB映像と検出枠、右にオレンジ領域のマスクが表示されます。ウィンドウのスライダーでHueの上下限、Saturationの下限、Valueの下限を変更できます。Hueの範囲はOpenCVの0〜179で、SaturationとValueの範囲は0〜255です。`Q` または `Esc` で終了します。

画面なしの計測例です。

~~~powershell
uv run tools\tab5_camera.py --port COM40 --headless --frames 150 --csv ball.csv --snapshot ball.png
~~~

- `--gain {1,2,4,8}` でストリーミング時の固定センサーゲインを選べます。初期値は室内での確認に使った4倍です。
- `--hue MIN MAX --saturation MIN --value MIN --min-area N --roundness N` で検出条件を指定できます。面積の単位は高速モードでの画素数で、詳細モードでは解像度に合わせて換算します。
- 検出処理は`tools/tab5_camera.py` の `detect_ball` 関数にあります。HSVマスクを閉処理し、外部輪郭を面積、縦横比、円形度で評価します。CSVの座標は1280×720のセンサー画像に換算した重心です。
- `ready_us` はTab5がフレームを取得したデバイス時刻、`host_receive_ns` はPCの単調時計、`detect_us` はPCでの色・輪郭処理時間です。2台の時計は独立しているため、1フレームのUSB伝送時間はこの2時刻の差から求められません。

## USBプロトコル

USB Serial/JTAGのCOMポートを使います。`s` が高速モード、`S` が詳細モード、`x` が停止です。開始前の `1`、`2`、`4`、`8` でセンサーゲインを選びます。停止後はセンサーゲインが1倍に戻り、通常のフレームログを再開します。ストリーミング停止中に `l` を送るとTab5単体の光学遅延試験を開始します。配信中に `l` を送ると、配信を続けながらTab5のバックライトを点滅させます。

各映像パケットは28バイトのリトルエンディアンヘッダー、RGB565画素列、4バイトの `T5EN` で構成します。ヘッダーのPython `struct` フォーマットは `<4sHHHHIQI` です。

| ヘッダーフィールド | 内容 |
| --- | --- |
| マジック、版 | `T5F1`、1 |
| 幅、高さ | 高速160×90、詳細320×180 |
| サンプリング間隔 | 高速8、詳細4 |
| 連番、取得時刻 | 取得フレーム連番、Tab5の単調時計でのマイクロ秒 |
| データ長 | RGB565のリトルエンディアン画素列の長さ |

Tab5はUSB用に1フレームだけ保持します。送信が間に合わない間は新たに積み上げず、バッファが空いた時点で次の取得フレームを使います。PCからは連番の差で送られなかったフレームを確認できます。

## UVCカメラとの同時取得

Tab5とUVCが同じ被写体を撮る状態で、PC上の単調時計を使って映像の受信時刻を記録します。`--uvc` はWindowsのDirectShowのデバイス番号です。比較したPCの外付けカメラは1番です。

~~~powershell
uv run tools\compare_camera_latency.py --uvc 1 --tab5-light --seconds 47 --out build\uvc-comparison.csv
~~~

`--tab5-light` は撮影対象を照らすためにTab5の画面を点滅させます。CSVには受信時刻と輝度を記録します。複数の映像から同じ変化を確認できた場合に、対応するフレーム間の時刻差を求めます。
