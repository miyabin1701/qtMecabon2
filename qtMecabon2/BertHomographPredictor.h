// BertHomographPredictor.h
//
// 開発時の語彙別BERT学習環境で検証済みの、共有BERTエンコーダ＋表記ごとの
// 小さい分類ヘッド方式を
// 本体アプリに組み込むためのQt向け薄いラッパー。
//
// encoder_infer.h/head_loader.h/wordpiece_tokenizer.h/multi_vocab_predictor.h は
// 検証用学習環境のcpp/から変更なしでコピーしたもの(汎用C++、Qt非依存)。
// 実体の推論ロジックはMultiVocabPredictorに委譲し、ここではQString⇔std::string変換と
// モデルファイル探索(dbStatic/bert/配下のhead_*.binを自動登録)のみを担当する。
//
// 対応表記(2026-08-23時点): 角/方/様/間/者/中/行っ/側/人/長/家/名/年/内/値/場/通っ/風/
//   国/話/木/城/一/気/上/音/体/後/女/罪/畑/畳/金
// (dbStatic/bert/にhead_<surface>.binを追加するだけで自動的に対応表記が増える)
//
// ★金(キン/カネ)は例外的にheld-out精度68.2%と他語彙の90%基準に届かないままデプロイ済み
// (2026-08-23)。理由: 金は文脈的な意味の使い分けが乏しく判別が本質的に難しい語彙で、
// 比較対象のContextReadingDbルールベース判定は実質的にリンクがヒットしていない
// (テスト44件中2件のみ)ため、confidence値によるタイブレークで多数派クラスに賭けて
// いるだけだった(その場合の精度59.1%)。BERT(68.2%)はこの単純多数派よりは明確に
// 優れているため、精度は低いが「現状よりまし」という判断でデプロイしている。
#pragma once

#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QDebug>

#include <memory>
#include <stdexcept>
#include <vector>

#include "encoder_infer.h"
#include "head_loader.h"
#include "multi_vocab_predictor.h"
#include "wordpiece_tokenizer.h"

struct BertPrediction {
    QString surface;
    QString reading;  // カタカナ(学習データのクラスラベルそのまま)
};

class BertHomographPredictor {
public:
    // modelDir: bert_encoder.onnx/vocab.txt/head_*.binが置かれたフォルダ
    // (ProfileManager::bertModelDir()、通常は<exeフォルダ>/dbStatic/bert)
    explicit BertHomographPredictor(const QString& modelDir)
        : wordpiece_(toUtf8Std(modelDir + "/vocab.txt")),
          encoder_(modelDir.toStdWString() + L"/bert_encoder.onnx"),
          predictor_(std::filesystem::path(modelDir.toStdWString()), encoder_, wordpiece_) {
        QDir dir(modelDir);
        QSet<QString> validated;
        QFile manifest(dir.filePath(QStringLiteral("validated_heads_manifest_20260913.json")));
        if (manifest.open(QIODevice::ReadOnly)) {
            const QJsonDocument doc = QJsonDocument::fromJson(manifest.readAll());
            for (const QJsonValue& value : doc.object().value(QStringLiteral("heads")).toArray()) {
                const QString surface = value.toObject().value(QStringLiteral("surface")).toString();
                if (!surface.isEmpty()) validated.insert(surface);
            }
        } else {
            qWarning() << "[BERT] 検証済みヘッド一覧なし。語彙ヘッドをロードしません:" << manifest.fileName();
        }
        const QStringList headFiles = dir.entryList(QStringList() << "head_*.bin", QDir::Files);
        for (const QString& fname : headFiles) {
            // "head_<surface>.bin" -> <surface>
            QString surface = fname;
            surface.remove(0, 5);              // "head_"を除去
            surface.chop(4);                   // ".bin"を除去
            if (surface.isEmpty()) continue;
            if (!validated.contains(surface)) {
                qWarning() << "[BERT] 未検証ヘッドを除外:" << surface;
                continue;
            }
            predictor_.loadHead(toUtf8Std(surface));
            registered_.insert(surface);
        }
        qInfo() << "[BERT] モデルロード完了:" << modelDir << "登録表記数=" << registered_.size()
                 << QStringList(registered_.values());
    }

    bool isRegistered(const QString& surface) const {
        return registered_.contains(surface);
    }

    bool hasAnyRegistered(const QStringList& words) const {
        for (const QString& w : words) {
            if (registered_.contains(w)) return true;
        }
        return false;
    }

    bool hasReadingClass(const QString& surface, const QString& reading) const {
        return predictor_.hasClass(toUtf8Std(surface), toUtf8Std(reading));
    }

    // words: MeCab分かち書き済みの単語列(このチャンク全体、DbLookupThreadのsurfacesと同一)。
    // 戻り値: 登場順(出現位置昇順)の予測結果一覧。呼び出し側は「対象表記かどうか」を
    // 見ながらこのリストを先頭から順に消費していく想定(同一表記が複数回出現する場合、
    // n番目の出現にはn番目の予測結果が対応する)。
    QVector<BertPrediction> predict(const QStringList& words) {
        std::vector<std::string> wordsStd;
        wordsStd.reserve(words.size());
        for (const QString& w : words) wordsStd.push_back(w.toStdString());

        std::vector<SurfacePrediction> raw;
        try {
            raw = predictor_.predict(wordsStd);
        } catch (const std::exception& e) {
            qWarning() << "[BERT] 推論エラー:" << e.what();
            return {};
        }

        QVector<BertPrediction> out;
        out.reserve(static_cast<int>(raw.size()));
        for (const auto& r : raw) {
            out.push_back({QString::fromStdString(r.surface), QString::fromStdString(r.reading)});
        }
        return out;
    }

private:
    static std::string toUtf8Std(const QString& s) { return s.toUtf8().toStdString(); }

    WordpieceTokenizer wordpiece_;
    BertEncoderSession encoder_;
    MultiVocabPredictor predictor_;
    QSet<QString> registered_;
};

// プロセス生存期間中1回だけロードする(442MBのONNXモデルを再生開始のたびに
// 読み込み直すと起動が遅くなるため)。dbStatic/bert/が存在しない/読み込み失敗時は
// nullptrを返し、呼び出し側はBERT判定をスキップしてContextReadingDb等の
// 既存フローにフォールバックする。
inline BertHomographPredictor* getBertHomographPredictor(const QString& modelDir) {
    static std::unique_ptr<BertHomographPredictor> instance = [&]() -> std::unique_ptr<BertHomographPredictor> {
        if (modelDir.isEmpty() || !QDir(modelDir).exists()) {
            qWarning() << "[BERT] モデルフォルダなし、BERT判定は無効化:" << modelDir;
            return nullptr;
        }
        try {
            return std::make_unique<BertHomographPredictor>(modelDir);
        } catch (const std::exception& e) {
            qWarning() << "[BERT] モデルロード失敗、BERT判定は無効化:" << e.what();
            return nullptr;
        }
    }();
    return instance.get();
}
