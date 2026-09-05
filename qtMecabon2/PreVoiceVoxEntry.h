// PreVoiceVoxEntry.h
#pragma once

#include <QString>
#include <cstdint>

struct PreVoiceVoxEntry {
	uint32_t chunkId = 0;       // ★ g_chunkSeq 採番（DbLookupEntry と対応）
	int lineNumber;
	QVector<unsigned short> mecabPosid;	// MeCab による品詞情報
	QString mecabKana;			// mecabから得た32文字単位のカナ
	QString mecabBaseForm;		// 原形（分かち書きスペース区切り、辞書検索フォールバック用）
	QString originalText;		// 原文
	QString rawOriginalText;	// 数字読み変換前の原文（誤読レポート用）
	unsigned short prevChunkTailPosid = 0;  // 前チャンク末尾トークンの品詞ID（先頭トークンのprev_pos用）
	QString prevChunkTailSurface;           // 前チャンク末尾表層形（先頭トークン読み補正用）

    bool isValid() const {
        return !originalText.isEmpty();
    }
};
