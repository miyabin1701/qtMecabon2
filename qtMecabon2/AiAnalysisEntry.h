#if 1
#ifndef AIANALYSISENTRY_H
#define AIANALYSISENTRY_H

#include <QString>
#include <QVector>
#include <QMap>
#include <QStringList>
#include <cstdint>

/**
 * @brief AI解析用のエントリデータ
 * 
 * すべての文字列は、分かち書き済みで半角空白区切りとなっている。
 */
struct AiAnalysisEntry {
	QString originalText;		// 元の文（漢字かな混じり、分かち書き）
	QString mecabKana;			// MeCab 読み（半角空白区切り）
	QString openjtalkKana;		// OpenJTalk 読み（VoiceVox出力前など）
	QString correctedKana;		// fastText または llama による修正後の読み（あれば）
	QString unknownWord;		// 未登録語彙（辞書候補）
	QString contextText;		// 未知語が出現した元チャンク（確認画面で文脈を保持）
	QVector<unsigned short> mecabPosid;	// MeCab による品詞情報
	QVector<bool> dbCorrected;  // ★ per-token: true = DB補正済み（ミスマッチ検出対象外）
	unsigned short prevChunkTailPosid = 0;  // 前チャンク末尾品詞ID
	int lineNumber = -1;		// 元テキストの行番号（未指定時は -1）
    uint32_t chunkId = 0;       // チャンクID
    QMap<QString, QStringList> jumanMap;  // Juman++解析結果（パイプライン引き継ぎ）

    enum SourceType {
        UnknownByMecab,			// MeCab未登録語
        KanaMismatch,			// MeCabとVoiceVoxで読みが異なる
		KanaMatch				// 読みは一致しているが、登録候補 or チェック対象
    } sourceType = UnknownByMecab;

    bool readingsMatch = false;  // mecabKana == voicevoxKana

    bool isValid() const {
        return !originalText.isEmpty();
    }

    void clear() {
        originalText.clear();
        mecabKana.clear();
        openjtalkKana.clear();
        correctedKana.clear();
        unknownWord.clear();
		contextText.clear();
        dbCorrected.clear();
        lineNumber = -1;
        chunkId = 0;
        jumanMap.clear();
        readingsMatch = false;
        sourceType = UnknownByMecab;
    }
};

#endif // AIANALYSISENTRY_H

#else

#ifndef AIANALYSISENTRY_H
#define AIANALYSISENTRY_H

#include <QString>

/**
 * @brief AI解析用のエントリデータ
 * 
 * すべての文字列は、分かち書き済みで半角空白区切りとなっている。
 */
struct AiAnalysisEntry {
    QString originalText;      // 元の文（漢字かな混じり、分かち書き）
    QString mecabKana;         // MeCab 読み（半角空白区切り）
    QString openjtalkKana;     // OpenJTalk 読み（VoiceVox出力前など）
    QString correctedKana;     // fastText による修正後の読み（あれば）
    int lineNumber = -1;       ///< 元テキストの行番号（未指定時は -1）
    uint32_t chunkId = 0;      ///< チャンクID（PreVoiceVoxAnalysisThread と共有）
    QMap<QString, QStringList> jumanMap;  // Juman++解析結果（PreVoiceVoxAnalysisThreadから引き継ぎ）

    bool isValid() const {
        return !originalText.isEmpty();
    }

    void clear() {
        originalText.clear();
        mecabKana.clear();
        openjtalkKana.clear();
        correctedKana.clear();
        lineNumber = -1;
        chunkId = 0;
    }
};

#endif // AIANALYSISENTRY_H
#endif
