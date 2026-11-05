#pragma once

#include <QString>
#include <QMap>
#include <QStringList>
#include <cstdint>

struct FastTextEntry {
    uint32_t chunkId = 0;           // ★ g_chunkSeq 採番（DbResultMap 参照用）
    int lineNumber = -1;			// 対象行番号
	QVector<unsigned short> mecabPosid;		// MeCab による品詞情報
    QString originalText;			// 元の原文（漢字かな交じり）
    QString rawOriginalText;		// 数字読み変換前の原文（誤読レポート用）
    QString mecabKana;				// MeCab での読み仮名（Juman++補正済み）
    QString origMecabKana;			// Juman++補正前の生MeCab読み（ログ用）
    QString mecabBaseForm;			// MeCab 原形（分かち書きスペース区切り）
//    QString openjtalkKana;          // OpenJTalk での読み仮名（VoiceVox出力前など）
    QString voicevoxKana;			// VoiceVox出力カナ（_/'記号除去済み）
    QString voicevoxKanaRaw;		// VoiceVox出力カナ（_/'記号付き原文）
    QString correctedKana;			// fasttextで修正された読み仮名（将来拡張）
    bool longTokenNBestAdopted = false; // N-bestで分かち境界を変更（旧境界のDB結果は適用しない）
    QVector<bool> dbCorrected;      // ★ per-token: true = DB補正済み
	unsigned short prevChunkTailPosid = 0;  // 前チャンク末尾品詞ID（先頭トークンのprev_pos用）
	QString prevChunkTailSurface;           // 前チャンク末尾表層形（先頭トークン読み補正用）
	QByteArray* wavData;			// ← ポインタ渡し
    QMap<QString, QStringList> jumanMap;  // Juman++解析結果（AnalysisThreadで再利用）

    bool isValid() const {
        return !mecabKana.isEmpty() || !voicevoxKana.isEmpty();
    }
};
