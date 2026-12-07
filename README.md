# M5TabDev

M5Stack Tab シリーズを使った試作・実験プロジェクトをまとめたリポジトリです。現在は M5Stack Tab5 向けのカメラとタッチパッドの試作を収録しています。

## プロジェクト一覧

| プロジェクト | 内容 | 技術資料 |
| --- | --- | --- |
| [M5TabCam](M5TabCam/README.md) | Tab5 の内蔵カメラ映像を USB で PC に転送し、オレンジ色のボールを検出する試作です。Tab5 単体での検出や、光学遅延の計測にも対応しています。 | [USB 映像と PC 側の操作](M5TabCam/doc/usb-video.md) · [実機評価](M5TabCam/doc/results.md) |
| [M5TabPad](M5TabPad/README.md) | Tab5 のタッチ画面を Windows Precision Touchpad 互換の USB タッチパッドとして使う試作です。USB 経由の診断とファームウェア更新にも対応しています。 | [技術資料一覧](M5TabPad/doc/README.md) |

## ビルドと書き込み

両プロジェクトのファームウェアは ESP-IDF v6.1 を使用します。ビルドは対象プロジェクトのディレクトリで行います。Tab5 への書き込み方法と PC 側ツールの使い方は、上の表から各プロジェクトの README を参照してください。
