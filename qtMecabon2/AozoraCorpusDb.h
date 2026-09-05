#pragma once
#include <QString>
#include <QStringList>
#include <QSqlDatabase>

struct AozoraEntry {
    QString surface;
    QString reading;   // カタカナ
    int     count = 0;
    QString example;
};

class AozoraCorpusDb {
public:
    explicit AozoraCorpusDb(const QString& dbPath);
    ~AozoraCorpusDb();

    /** surface → 読み候補一覧（出現回数順、カタカナ変換済み） */
    QStringList lookupReadings(const QString& surface) const;

    /** surface → 文例（出現回数が最大のものの例文） */
    QString lookupExample(const QString& surface) const;

    /** surface → 全エントリ（読み + 出現回数 + 文例） */
    QList<AozoraEntry> lookup(const QString& surface) const;

private:
    bool open() const;

    QString dbPath_;
    mutable QSqlDatabase db_;
    mutable bool opened_ = false;
};
