#pragma once

#include <QString>
#include <QVector>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QVariant>
#include "VocabDb.h"

struct OriginalSentence {
    int id;
    int idfilePath;
    int lineNumber;
    int status;
    int createdAt;
    QString originalSentence;

    QString mecabReading;
    QString jyumanReading;
    QString voicevoxReading;
    QString correctedReading;
};

struct UnconfirmedWord {
    int id = 0;
    int status = 0;
    int idoriginalSentence = 0;
    QString originalWord;
    QString correctedReading;
    QString mecabReading;
    QString jyumanReading;
    QString voicevoxReading;
    QString readingsJson;   // {"source":"mismatch"|"unknown","mecab":"...","jmdict":["..."]}
};

class ConfirmRequestDb {
public:
    explicit ConfirmRequestDb(const QString& dbPath);
    ~ConfirmRequestDb();

    bool isOpen() const;
    bool createTables();
    bool insertOriginalSentence(const OriginalSentence& sentence);
    bool insertUnconfirmedWord(const UnconfirmedWord& word, bool* outAlreadyExisted = nullptr);

    QVector<UnconfirmedWord> getUnconfirmedWords();
    QVector<UnconfirmedWord> getConfirmedWords();   // status=1（確定済み）
    bool updateCorrectedReading(int wordId, const QString& corrected);
    bool clearCorrectedReading(int wordId);   // 未確定に戻す際に読みをリセット
    bool updateStatus(int wordId, int status);
    bool deleteWord(int wordId);

    bool registerIfNotExists(const VocabEntry& entry, unsigned short mecabPosid,
                             int lineNumber, unsigned short prevPos,
                             const QString& prevKana, const QString& example,
                             const QString& readingsJson = {});

    // force_confirm 用: 毎回新規INSERT（originalWord+lineNumber が同じなら重複スキップ）
    bool registerForceConfirm(const VocabEntry& entry, unsigned short mecabPosid,
                              int lineNumber, unsigned short prevPos,
                              const QString& prevKana, const QString& example,
                              const QString& readingsJson = {});

private:
    bool open();
    QSqlDatabase db_;
    QString dbPath_;
    bool opened_ = false;
};
