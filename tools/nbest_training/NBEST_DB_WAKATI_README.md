# NBestDB 外部解析ラッパー

`nbest_db_wakati.py`は、誤読レポートで確認した`nbest_training.sqlite`を参照し、
現在の文に含まれる登録済み対象語彙について、正解読みを含むMeCab N-best候補を表示します。

## qtMecabon2での設定

設定画面の「形態素解析テスト」で次を指定します。

- 実行ファイル: 使用しているPythonの`python.exe`
- オプション:

```text
"<プロジェクトフォルダー>\tools\nbest_training\nbest_db_wakati.py" --db "<プロジェクトフォルダー>\work\final\db\nbest_training.sqlite" --libmecab "<プロジェクトフォルダー>\build-qtMecabon2-Desktop_Qt_6_5_2_MSVC2019_64bit-Release\libmecab64.dll" --dic "<プロジェクトフォルダー>\work\final" --nbest 20
```

`<プロジェクトフォルダー>`は、`README.md`や`tools`フォルダーがあるqtMecabon2リポジトリのルートへ置き換えてください。Pythonの実際の場所は、PowerShellで`py -c "import sys; print(sys.executable)"`を実行すると確認できます。

入出力はUTF-8です。標準入力をEOFまで読み、結果を標準出力へ返して終了します。
qtMecabon2側が要求をキュー化するため、同時に多数起動されません。

## 安全条件

- DBにある`target_surface`が入力文に含まれる場合だけ照合します。
- DB登録済みの対象語彙が入力文にない場合は、Infoログを流さないため、表層・読み・補正のいずれも出力しません。
- 同じ対象語彙の登録が複数あれば、保存した前後文と現在文の近さを優先します。
- 正解読みが現在のN-best内にない場合は、補正せず「補正候補なし」と表示します。
- 同一読みのN-best経路は最上位の1件へまとめます。

現段階ではInfoWindowへ比較結果を出す観察用です。読み上げ本体の最終読みに自動適用はしません。

入力文にDB登録済みの対象語彙が存在した場合だけ、`NBestDB表層:`、`NBestDB読み:`、
`NBestDB補正:`を出力し、`NBestDB読み:`の1行全体をオレンジ色の太字で表示します。
対象語彙がない文では、この3行自体を出力しません。
