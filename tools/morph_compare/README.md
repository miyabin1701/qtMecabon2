# 形態素解析比較ツール

MeCab・Juman++・Sudachiへ同じテキスト原文をUTF-8で渡し、各stdoutをGUIで比較する開発用ツールです。解析結果は読み上げへ反映しません。

## 起動

`形態素解析比較を起動.bat`をダブルクリックします。

初期設定は、このリポジトリのルートフォルダーを自動検出し、すべてそこからの相対パスで組み立てます。

- MeCab: `<プロジェクト>/build-qtMecabon2-Desktop_Qt_6_5_2_MSVC2019_64bit-Debug/mecab.exe`
- MeCab辞書: `<プロジェクト>/work/final`
- Juman++: `<プロジェクト>/jumanpp/jumanpp_v2.exe`
- Juman++設定: `<プロジェクト>/jumanpp/libexec/jumandic.conf`
- Sudachi: このツールを起動したPythonで`python -m sudachipy -a`を実行

Juman++はリポジトリ直下の`jumanpp`へ配置してください。PythonとSudachiPyは別途インストールが必要です。起動BATはWindowsのPython Launcher（`pyw.exe`）を使用するため、ユーザー名やPythonのインストール先には依存しません。

結果は画面のタブで個別に確認でき、「結果をUTF-8保存」でBOM付きUTF-8テキストとして保存できます。Windows PowerShellのパイプは使用しないため、日本語入力の文字化けを回避できます。
