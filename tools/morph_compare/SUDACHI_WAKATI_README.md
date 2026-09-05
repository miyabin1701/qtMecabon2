# Sudachi分かち書きラッパー

`sudachi_wakati.py` はUTF-8原文を標準入力で受け、SudachiPyによる表層形と読みを空白区切りで標準出力へ返します。

qtMecabon2の「形態素解析テスト」設定例：

- 実行ファイル: 使用しているPython 3の`python.exe`
- オプション: `"<プロジェクトフォルダー>\tools\morph_compare\sudachi_wakati.py" --mode C --dict core`
- タイムアウト: `5000 ms`

`<プロジェクトフォルダー>`は、`README.md`や`tools`フォルダーがあるqtMecabon2リポジトリのルートへ置き換えてください。Pythonの実際の場所は、PowerShellで`py -c "import sys; print(sys.executable)"`を実行すると確認できます。

出力例：

```text
Sudachi表層: さらに 、 勝者 で ある はず の 麻田 も また
Sudachi読み: サラニ 、 ショウシャ デ アル ハズ ノ アサダ モ マタ
```

分割粒度は `--mode A`、`B`、`C`、辞書は `--dict small`、`core`、`full` から選べます。選択した辞書パッケージがPython環境へインストールされている必要があります。
