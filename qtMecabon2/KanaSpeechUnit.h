#ifndef KANASPEECHUNIT_H
#define KANASPEECHUNIT_H

#include <QString>
#include <QList>

struct MorphToken {
    QString surface;  // 元の語（漢字など）
    QString kana;     // かな表記（ひらがな）
};

struct KanaSpeechUnit {
    int unitId;
    int baseLineNumber;             // 元行番号（複数行にまたがる可能性あり）
    QString originalTextChunk;     // 語彙単位に分かち書きした元文
    QString kanaText;              // 語彙単位に分かち書きしたかな表記
    QList<MorphToken> tokens;      // 表記と読みの対応（AI用）
};


#endif // KANASPEECHUNIT_H
