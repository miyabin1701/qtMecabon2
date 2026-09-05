# 外部形態素解析プログラムのサンプル

qtMecabon2の設定画面「形態素解析テスト」から呼び出すプログラムの最小例です。

## 入出力仕様

- stdin: UTF-8の原文。プロセス終了方式ではEOFまで読み込みます。
- stdout: UTF-8の任意テキスト。内容はInfoWindowへ表示されます。
- stderr: エラー時にInfoWindowへ表示されます。
- qtMecabon2側で要求をキュー化するため、一度に多数のプロセスは起動しません。
- 外部プログラムの失敗やタイムアウトで、通常の読み上げは停止しません。

## サンプル

- `echo_wakati.py`: 外部ライブラリ不要の最小入出力例
- `sudachi_wakati.py`: SudachiPyの表層・読みを2行で返す例

Pythonスクリプトを使う場合、設定画面では「実行ファイル」に`python.exe`、
「オプション」に引用符で囲んだスクリプトの絶対パスと引数を指定します。

```text
"...\\samples\\external_morphology\\sudachi_wakati.py" --mode C --dict core
```

Sudachi例には別途`pip install sudachipy sudachidict_core`が必要です。

## SudachiPyの設定例（Windows）

まず、qtMecabon2から実行するPython本体へSudachiPyとCore辞書をインストールします。

```powershell
$pythonExe = (Get-Command python).Source
& $pythonExe -m pip install --upgrade sudachipy sudachidict_core
& $pythonExe -m pip show sudachipy sudachidict_core
```

設定画面の「形態素解析テスト」タブへ次を設定します。

```text
テスト用形態素解析プログラムを使用する: ON
実行ファイル: C:\Users\<ユーザー名>\AppData\Local\Programs\Python\Python310\python.exe
オプション: "C:\Tools\qtMecabon2\qtMecabon2\samples\external_morphology\sudachi_wakati.py" --mode C --dict core
タイムアウト: 5000 ms（初回が間に合わなければ10000～30000 ms）
```

実行ファイル欄には`.py`ではなく、パッケージをインストールした`python.exe`を指定します。
スクリプトのパスは空白の有無にかかわらず引用符で囲むと安全です。設定保存後に読み上げると、
InfoWindowの「形態素解析テスト」に`Sudachi表層`と`Sudachi読み`が表示されます。

- `--mode A`: 短単位。細かい分割を比較したい場合
- `--mode B`: AとCの中間
- `--mode C`: 長単位。複合語をまとめて比較したい場合（最初の推奨値）
- `--dict core`: `sudachidict_core`を使用

`--dict small`または`--dict full`を選ぶ場合は、それぞれ`python -m pip install
sudachidict_small`または`python -m pip install sudachidict_full`を先に実行してください。
外部解析結果は比較ログ専用で、読み上げ本体の最終読みに自動適用されません。

## NBestDBについて

NBestDBの実験プログラムは依存するインポーター・学習DB・MeCab DLLがあるため、
`tools/nbest_training/nbest_db_wakati.py`を正本としています。設定方法は同フォルダーの
`NBEST_DB_WAKATI_README.md`を参照してください。NBestDBは現在試行錯誤中の観察用機能で、
読み上げ本体の最終読みには自動適用されません。

## 任意の色付き行

stdoutの行頭に次のマーカーを付けると、qtMecabon2はマーカーを除去し、行全体を指定色の太字で表示します。

```text
[[QTMECABON_COLOR:#FF6600]]確認対象の読み: カゼ
```

通常の外部解析プログラムでは、この独自マーカーを使う必要はありません。
