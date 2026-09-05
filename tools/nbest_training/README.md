# 誤読レポート N-best インポーター

`import_misread_nbest.py`は、既存の`misread_report_*.txt`から正解コメント・対象文・前後文を抽出し、現在のMeCab辞書でN-best候補を再生成する初期学習データ作成ツールです。

## 自動確定条件

- コメント先頭をカナの正解読みとして解釈できる
- N-best内にその正解読みを含む候補と含まない候補の両方がある
- 正解読みに対応する表層範囲が候補間で一意である

条件を満たさないレポートはDBへ登録せず、`nbest_import_unresolved.tsv`へ理由付きで出力します。

## 保存内容

- レポート日時、前文・対象文・後文、対象表層、正解読み
- `sys.dic`のSHA-256
- N-best全候補の順位、手動積算パスコスト、1位との差
- 各候補の表層・読み・全トークン情報
- 候補ごとの正解マーク

MeCabのN-bestではEOSノードの累積コストが2位以降で再計算されないため、QtMecabon2本体の`runNBestAnalysis()`と同じく、各ノードの単語コストと`mecab_model_transition_cost()`を積算しています。

## 実行例

```powershell
py tools\nbest_training\import_misread_nbest.py `
  --report work\final\db\misread_report_xxx.txt `
  --libmecab build-qtMecabon2-Desktop_Qt_6_5_2_MSVC2019_64bit-Debug\libmecab64.dll `
  --dic work\final `
  --db work\final\db\nbest_training.sqlite `
  --unresolved work\final\db\nbest_import_unresolved.tsv `
  --nbest 20
```

同じレポート位置・同じ辞書ハッシュは重複登録しません。辞書更新後は別の辞書ハッシュとして追加できます。

## 確認済みN-bestからautocorpusを生成

`export_autocorpus.py`は、正解マーク付き候補からMeCab cost-train用の`autocorpus.txt`を再生成します。
現行`sys.dic`と同じ辞書ハッシュの例だけを使い、対象境界・読み不一致、未知語、DB逆補正、
同一前後文脈を除外します。同形異音語は少ない読み側へ件数を合わせます。

```powershell
py tools\nbest_training\export_autocorpus.py `
  --db work\final\db\nbest_training.sqlite `
  --sys-dic work\final\sys.dic `
  --output work\seed\autocorpus.txt `
  --report work\seed\autocorpus_report.tsv
```

`autocorpus*.txt`は辞書ビルド時に`mycorpus*.txt`と同様に自動で読み込まれます。
生成物には利用者が読んだ原文が含まれるため、公開リポジトリや配布物へ同梱しません。

## 外部解析による確認

`nbest_db_wakati.py`を形態素解析テストの外部プログラムとして設定すると、
登録済みの対象語彙について、現在文のN-best内にある正解候補をInfoWindowへ表示できます。
設定方法は`NBEST_DB_WAKATI_README.md`を参照してください。現段階では観察用で、
読み上げ本体の最終読みは変更しません。
