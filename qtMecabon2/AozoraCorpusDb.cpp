#include "AozoraCorpusDb.h"
#include <QSqlQuery>
#include <QSqlError>
#include <QDebug>

AozoraCorpusDb::AozoraCorpusDb(const QString& dbPath)
    : dbPath_(dbPath)
{}

AozoraCorpusDb::~AozoraCorpusDb()
{
    if (opened_) db_.close();
}

bool AozoraCorpusDb::open() const
{
    if (opened_) return true;

    QString connName = QString("AozoraCorpusDb_%1").arg(reinterpret_cast<quintptr>(this));
    db_ = QSqlDatabase::addDatabase("QSQLITE", connName);
    db_.setDatabaseName(dbPath_);
    db_.setConnectOptions("QSQLITE_OPEN_READONLY");

    if (!db_.open()) {
        qWarning() << "AozoraCorpusDb: failed to open" << dbPath_ << db_.lastError().text();
        return false;
    }
    QSqlQuery q(db_);
    q.exec("PRAGMA query_only = ON");
    q.exec("PRAGMA journal_mode = OFF");
    q.exec("PRAGMA cache_size = 4000");

    opened_ = true;
    return true;
}

// ひらがな → カタカナ変換
static QString toKatakana(const QString& s)
{
    QString r = s;
    for (QChar& c : r) {
        ushort u = c.unicode();
        if (u >= 0x3041 && u <= 0x3096)
            c = QChar(u + 0x60);
    }
    return r;
}

QList<AozoraEntry> AozoraCorpusDb::lookup(const QString& surface) const
{
    QList<AozoraEntry> result;
    if (!open()) return result;

    QSqlQuery q(db_);
    q.prepare("SELECT reading, count, example FROM aozora_corpus "
              "WHERE surface = ? "
              "ORDER BY count DESC");
    q.addBindValue(surface);
    if (!q.exec()) return result;

    while (q.next()) {
        AozoraEntry e;
        e.surface = surface;
        e.reading = toKatakana(q.value(0).toString());
        // ン・ッ始まりは音韻的に不正（変換後にフィルタ）
        if (e.reading.startsWith(QChar(u'\u30F3')) || e.reading.startsWith(QChar(u'\u30C3')))
            continue;
        e.count   = q.value(1).toInt();
        e.example = q.value(2).toString();
        result.append(e);
    }
    return result;
}

QStringList AozoraCorpusDb::lookupReadings(const QString& surface) const
{
    QStringList readings;
    for (const AozoraEntry& e : lookup(surface))
        readings << e.reading;
    return readings;
}

QString AozoraCorpusDb::lookupExample(const QString& surface) const
{
    const auto entries = lookup(surface);
    return entries.isEmpty() ? QString() : entries.first().example;
}
