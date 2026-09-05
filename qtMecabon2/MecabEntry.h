#pragma once

#include <QString>

struct MecabEntry {
    int lineNumber = -1;
//	unsigned short mecabPosid;	// MeCab による品詞情報
    QString originalText;		// 元の文
    QString mecabKana;			// MeCab などによる仮名出力（わかち書き含む）

    bool isValid() const {
        return !originalText.isEmpty();
    }
};
