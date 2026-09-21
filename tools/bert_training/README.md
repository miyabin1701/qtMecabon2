# 語彙別BERT読み分けヘッドの再学習

qtMecabon2の確認済みN-best学習DBから、語彙別の読み分けヘッド
`head_<表記>.bin`を再学習するための開発者向けツールです。

学習例文、生成したJSONL、誤読DB、学習途中・不採用の比較モデルは同梱していません。
入力DBには利用者が読み上げた本文が含まれるため、公開リポジトリへ追加しないでください。

未学習作品で改善を確認して採用した語彙別ヘッドは、公開リポジトリへ追加せず、リリース用ステージングの`dbStatic/bert/`へ配置してバイナリRelease ZIPだけに同梱します。VHED形式のヘッドには重み、バイアス、読みクラスと評価メタデータが入り、教師文は含まれません。評価メタデータにはAccuracy、Macro F1、評価・学習件数、読み別のPrecision・Recall・F1を保存します。末尾メタデータ方式のため、従来のC++ローダーとメタデータを持たない旧VHEDの双方に互換性があります。

## 必要なもの

- Python 3.10以降
- `numpy`, `onnxruntime`, `torch`
- qtMecabon2が使用する`bert_encoder.onnx`と`vocab.txt`
- 確認済みの例を含む`nbest_training.sqlite`

```powershell
python -m pip install -r tools/bert_training/requirements.txt
```

## 実行例

```powershell
$modelDir = "build-qtMecabon2-Desktop_Qt_6_5_2_MSVC2019_64bit-Debug/dbStatic/bert"
$privateOut = "work/private/bert_yomikata"

python tools/bert_training/build_dataset.py `
  --db work/final/db/nbest_training.sqlite `
  --out "$privateOut/data" `
  --model-dir $modelDir `
  --surfaces "年,風,家,宮,下,者,頭"

python tools/bert_training/train_compare.py `
  --data "$privateOut/data" `
  --model-dir $modelDir `
  --out "$privateOut/models_retrained"
```

`comparison.tsv`で旧・新モデルの評価を比較し、改善を確認した語だけ
`final_heads/`から実行フォルダーの`dbStatic/bert/`へコピーします。
評価前に現行ヘッドをバックアップしてください。

## 公開時の注意

- 読み上げ本文、DB、JSONL、比較結果は公開しないでください。
- 出典と再配布条件を確認できない例文を公開データセットへ含めないでください。
- `head_*.bin`は重み、バイアス、読みクラスだけを持ち、例文は格納しません。
- BERTエンコーダーを配布する場合は、基礎モデルの出典とライセンスを確認してください。
