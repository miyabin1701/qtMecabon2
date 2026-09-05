// TtsEntry.h

#pragma once

#include <QString>
#include <QMap>
#include <QStringList>


struct TtsEntry {
    int lineNumber = -1;			// 対象行番号
    uint32_t chunkId = 0;			// ★ g_chunkSeq採番（再生履歴での同一行内チャンク識別用）
	QVector<unsigned short> mecabPosid;		// MeCab による品詞情報
    QString originalText;			// 元の原文（漢字かな交じり）
    QString rawOriginalText;		// 数字読み変換前の原文（誤読レポート用）
    QString mecabKana;				// MeCab での読み仮名（分かち書き）
    QString mecabBaseForm;			// MeCab 原形（分かち書きスペース区切り）
    QString voicevoxKana;			// OpenJTalk での読み仮名（分かち書き）
    QString correctedKana;			// fasttextで修正された読み仮名（現状は openjtalkKana をコピー）
    QVector<bool> dbCorrected;      // ★ per-token: true = DB補正済み
	unsigned short prevChunkTailPosid = 0;  // 前チャンク末尾品詞ID（先頭トークンのprev_pos用）
    QByteArray* wavData;			// ← ポインタ渡し
    QMap<QString, QStringList> jumanMap;  // Juman++解析結果（AnalysisThreadで再利用）

    bool isValid() const {
        return !voicevoxKana.isEmpty();	// fasttext通過後を前提
    }
};
