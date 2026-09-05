# mecab-ipadicモデルの由来と再配布条件

## 対象ファイル

- `work/seed/mecab-ipadic-2.7.0-20070801U8.model`

## 由来

基準モデルは、MeCab公式配布物の`mecab-ipadic` 2.7.0（2007-08-01版）を基礎とするUTF-8用学習モデルです。qtMecabon2では、`mecab-cost-train`の`--old-model`へ渡す開始モデルとして使用します。

- MeCab公式リポジトリ: <https://github.com/taku910/mecab>
- mecab-ipadicソース: <https://github.com/taku910/mecab/tree/master/mecab-ipadic>
- 公式ライセンス原文: <https://github.com/taku910/mecab/blob/master/mecab-ipadic/COPYING>

このバイナリは旧qtMecabon2開発環境から引き継がれたものです。ファイル名と旧実装記録からバージョンおよび用途を確認していますが、当時の個別ダウンロードURLまたは生成コマンドまでは記録されていません。配布物を識別できるよう、現在同梱するファイルのSHA-256を記録します。

```text
A49F1CA919423453743D3DC29722826E84A5C0C1E01AB7DA5EBF04C2564C5064
```

ローカルで生成される`model_autocorpus`は、作品由来の語彙・特徴量を含み得るため、リポジトリおよびバイナリReleaseには含めません。

## 再配布条件

公式`COPYING`に基づく要点は次のとおりです。正確な条件は、配布物に同梱する[`MeCab-IPADIC-COPYING.txt`](MeCab-IPADIC-COPYING.txt)を優先してください。

1. ソフトウェアの使用、複製および再配布が許可されています。
2. 原形・改変版のどちらを配布する場合も、NAISTの著作権表示と`COPYING`の後続条項を含める必要があります。
3. 辞書項目の多くはICOT Free Softwareに由来するため、ICOTの無保証条項も常に表示または添付する必要があります。
4. 配布は、利用者および配布先に管轄権を持つ国の法令に反しない範囲で行う必要があります。
5. 品質、性能、商品性、特定目的適合性、第三者権利の非侵害を含め、明示・黙示を問わず保証はありません。利用に伴う危険は利用者が負担します。

qtMecabon2本体のMIT Licenseは、このモデルへ適用されるmecab-ipadicの条件を置き換えません。
