#pragma once
#include <QString>
#include <QStringList>
#include <QSqlDatabase>

class JMdictDb {
public:
    explicit JMdictDb(const QString& dbPath);
    ~JMdictDb();

    // 表記形 → 読み候補一覧（例: "風邪" → ["かぜ"]）
    QStringList lookupReadings(const QString& surface) const;

    // 読み → 表記形一覧（例: "かぜ" → ["風邪", "風"]）
    QStringList lookupByKana(const QString& kana) const;

    // 表記または読みが一致するエントリを整形済みテキスト行で返す（該当なしは空リスト）
    // 例: ["火炎／火焔 【カエン】", "  1. flame; blaze (n)"]
    QStringList lookupFullEntries(const QString& word) const;

private:
    bool open() const;

    QString dbPath_;
    mutable QSqlDatabase db_;
    mutable bool opened_ = false;
};
