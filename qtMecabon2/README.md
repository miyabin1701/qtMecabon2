# qtMecabon2 ソースディレクトリ

このフォルダーにはqtMecabon2本体のC++/Qtソースと`CMakeLists.txt`があります。

機能、導入方法、対応VOICEVOX Coreバージョン、ビルド手順、既知の制限、
辞書・コーパスのライセンスについては、リポジトリ直下の
[`README.md`](../README.md)を参照してください。

## ビルド入口

Qt Creatorでこのフォルダーの[`CMakeLists.txt`](CMakeLists.txt)を開きます。
リポジトリ直下ではなく、この`qtMecabon2/`サブフォルダーをCMakeのソースディレクトリとして使用します。

主な前提環境は次のとおりです。

- Windows 10/11 64bit
- Qt 6.5.2 / MSVC2019 64bit kit
- Visual Studio 2019 C++デスクトップ開発環境
- Boost 1.70以降（動作確認版1.88.0、filesystem/locale）
- BERT用ONNX Runtime
- PortAudio

具体的な`Boost_DIR`、`BOOST_ROOT`等の指定方法は、ルートREADMEの
[「ソースからのビルド」](../README.md#ソースからのビルド)を参照してください。

## VOICEVOX Core

現行実装が対応するのは**VOICEVOX Core 0.16.4のみ**です。
0.17系はAPIの関数引数が追加・変更されているため非互換で、使用できません。
実行時は同じ0.16.4パッケージに含まれる`voicevox_core.dll`と
`voicevox_onnxruntime.dll`を組で使用してください。

## ライセンス

qtMecabon2本体はリポジトリ直下の[`LICENSE`](../LICENSE)に従います。
辞書・コーパス由来データの条件は[`licenses/`](../licenses/README.md)を参照してください。
