// DbLookupEntry.h
#pragma once
#include <QString>
#include <QVector>
#include <cstdint>

// MecabParserThread が openjtalkQueue と並行して dbLookupQueue に積むエントリ
struct DbLookupEntry {
    uint32_t chunkId    = 0;   // g_chunkSeq で採番：openjtalkQueue 側の chunkId と同一
    int      lineNumber = -1;
    QString  originalText;     // space-separated surfaces (je.originalText と同一)
    QVector<unsigned short> mecabPosid;  // per-token posids (je.mecabPosid と同一)
    // DB補正前のMeCab読み（originalTextと同じトークン順）。複数候補の
    // 文脈リンクが決め手を欠く場合に、元の解析を尊重するために使う。
    QVector<QString> mecabReadings;
    // ContextReadingDb 用: originalText と同数の base-form surface リスト
    // (空の場合は originalText.split(' ') と同一とみなす)
    QVector<QString> baseSurfaces;

    // ContextReadingDb の前後リンク(position ±1〜±3)がチャンク境界をまたぐ場合のための引き継ぎ文脈。
    // [0]=チャンク境界に最も近いトークン, [1]=その1つ前(先)のトークン, ...（最大 LINK_MAX=3）
    // prevChunkTail*: このチャンクの直前（前チャンク末尾）のトークン
    // nextChunkHead*: このチャンクの直後（次チャンク先頭）のトークン（行末チャンクでは空）
    QVector<QString> prevChunkTailSurfaces;
    QVector<unsigned short> prevChunkTailPosids;
    QVector<QString> nextChunkHeadSurfaces;
    QVector<unsigned short> nextChunkHeadPosids;

    bool isValid() const { return lineNumber >= 0 && chunkId != 0; }
};
