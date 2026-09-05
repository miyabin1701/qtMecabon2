#include "VocabularyDb.h"
#include <QSqlError>
#include <QSqlRecord>
#include <QDebug>

// 空文字列を NULL として渡すためのヘルパー
static QVariant nullIfEmpty(const QString& s)
{
    return s.isEmpty() ? QVariant() : QVariant(s);
}

VocabularyDb::VocabularyDb(const QString& dbPath)
    : dbPath_(dbPath),
      connectionName_(QString("vocabulary_%1").arg(reinterpret_cast<quintptr>(this)))
{
}

VocabularyDb::~VocabularyDb()
{
    if (opened_) {
        db_.close();
        opened_ = false;
    }
    if (QSqlDatabase::contains(connectionName_))
        QSqlDatabase::removeDatabase(connectionName_);
}

bool VocabularyDb::isOpen() const
{
    return opened_;
}

bool VocabularyDb::open()
{
    if (opened_)
        return true;

    if (QSqlDatabase::contains(connectionName_)) {
        db_ = QSqlDatabase::database(connectionName_);
    } else {
        db_ = QSqlDatabase::addDatabase("QSQLITE", connectionName_);
        db_.setDatabaseName(dbPath_);
    }

    if (!db_.open()) {
        qWarning() << "Failed to open vocabulary DB:" << db_.lastError().text();
        return false;
    }

    opened_ = true;
    migrateSchema();
    return true;
}

void VocabularyDb::migrateSchema()
{
    QSqlQuery q(db_);
    q.exec("PRAGMA table_info(vocabulary)");
    bool hasNextPos = false;
    bool hasJumanUnknown = false;
    while (q.next()) {
        QString col = q.value(1).toString();
        if (col == "next_pos")      hasNextPos = true;
        if (col == "juman_unknown") hasJumanUnknown = true;
    }
    if (!hasNextPos) {
        QSqlQuery alter(db_);
        if (!alter.exec("ALTER TABLE vocabulary ADD COLUMN next_pos TEXT")) {
            qWarning() << "migrate next_pos failed:" << alter.lastError().text();
        }
    }
    if (!hasJumanUnknown) {
        QSqlQuery alter(db_);
        if (!alter.exec("ALTER TABLE vocabulary ADD COLUMN juman_unknown INTEGER DEFAULT 0")) {
            qWarning() << "migrate juman_unknown failed:" << alter.lastError().text();
        }
    }
}

bool VocabularyDb::createTable()
{
    if (!open()) return false;

    QSqlQuery query(db_);
    return query.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS vocabulary (
            surface        TEXT NOT NULL,
            reading        TEXT NOT NULL,
            okurigana      TEXT,
            pos            TEXT,
            prev_pos       TEXT,
            next_pos       TEXT,
            updated_at     TEXT DEFAULT CURRENT_TIMESTAMP,
            juman_unknown  INTEGER DEFAULT 0,
            PRIMARY KEY (surface, okurigana, reading, pos, prev_pos, next_pos)
        )
    )SQL");
}

bool VocabularyDb::insertOrReplace(const Vocabulary& entry)
{
    if (!open()) return false;

    QSqlQuery query(db_);
    query.prepare(R"SQL(
        INSERT OR REPLACE INTO vocabulary
            (surface, reading, okurigana, pos, prev_pos, next_pos, juman_unknown)
        VALUES (?, ?, ?, ?, ?, ?, ?)
    )SQL");

    query.addBindValue(entry.surface);
    query.addBindValue(entry.reading);
    query.addBindValue(nullIfEmpty(entry.okurigana));
    query.addBindValue(nullIfEmpty(entry.pos));
    query.addBindValue(nullIfEmpty(entry.prev_pos));
    query.addBindValue(nullIfEmpty(entry.next_pos));
    query.addBindValue(entry.jumanUnknown ? 1 : 0);

    if (!query.exec()) {
        qWarning() << "insertOrReplace failed:" << query.lastError().text();
        return false;
    }

    return true;
}

bool VocabularyDb::touchEntry(const Vocabulary& entry)
{
    if (!open()) return false;
    QSqlQuery q(db_);
    q.prepare(R"SQL(
        UPDATE vocabulary SET updated_at = CURRENT_TIMESTAMP
        WHERE surface = ? AND reading = ?
          AND (pos      IS ? OR (pos      IS NULL AND ? IS NULL))
          AND (prev_pos IS ? OR (prev_pos IS NULL AND ? IS NULL))
          AND (next_pos IS ? OR (next_pos IS NULL AND ? IS NULL))
    )SQL");
    auto noe = [](const QString& s) -> QVariant {
        return s.isEmpty() ? QVariant(QMetaType(QMetaType::QString)) : s;
    };
    q.addBindValue(entry.surface);
    q.addBindValue(entry.reading);
    q.addBindValue(noe(entry.pos));      q.addBindValue(noe(entry.pos));
    q.addBindValue(noe(entry.prev_pos)); q.addBindValue(noe(entry.prev_pos));
    q.addBindValue(noe(entry.next_pos)); q.addBindValue(noe(entry.next_pos));
    if (!q.exec()) {
        qWarning() << "touchEntry failed:" << q.lastError().text();
        return false;
    }
    return q.numRowsAffected() > 0;
}

bool VocabularyDb::lookupReading(Vocabulary& resultOut, const Vocabulary& queryIn)
{
    if (!open()) return false;

    // スコアリング: pos一致=4点、prev_pos一致=2点、next_pos一致=1点
    // 最高スコアのエントリを採用。同点は updated_at 降順
    QSqlQuery q(db_);
    q.prepare(R"SQL(
        SELECT reading,
               (CASE WHEN pos      = ? THEN 4 ELSE 0 END +
                CASE WHEN prev_pos = ? THEN 2 ELSE 0 END +
                CASE WHEN next_pos = ? THEN 1 ELSE 0 END) AS score
        FROM vocabulary
        WHERE surface = ?
          AND (pos IS NULL OR ? IS NULL OR pos = ?)
        ORDER BY score DESC, updated_at DESC
        LIMIT 1
    )SQL");

    q.addBindValue(nullIfEmpty(queryIn.pos));
    q.addBindValue(nullIfEmpty(queryIn.prev_pos));
    q.addBindValue(nullIfEmpty(queryIn.next_pos));
    q.addBindValue(queryIn.surface);
    q.addBindValue(nullIfEmpty(queryIn.pos));  // WHERE: pos IS NULL OR ? IS NULL
    q.addBindValue(nullIfEmpty(queryIn.pos));  // WHERE: pos = ?

    if (!q.exec()) {
        qWarning() << "lookupReading failed:" << q.lastError().text();
        return false;
    }

    if (q.next()) {
        resultOut         = queryIn;
        resultOut.reading = q.value(0).toString();
        return true;
    }

    return false;
}

bool VocabularyDb::exists(const QString& surface, const QString& reading,
                           const QString& prevPos, const QString& nextPos)
{
    if (!open()) return false;

    QSqlQuery q(db_);
    q.prepare(R"SQL(
        SELECT 1 FROM vocabulary
        WHERE surface=? AND reading=? AND prev_pos=? AND next_pos=?
        LIMIT 1
    )SQL");
    q.addBindValue(surface);
    q.addBindValue(reading);
    q.addBindValue(nullIfEmpty(prevPos));
    q.addBindValue(nullIfEmpty(nextPos));
    return q.exec() && q.next();
}

bool VocabularyDb::insertEntry(const VocabEntry& entry, unsigned short mecabPos,
                                unsigned short prevPos, unsigned short nextPos)
{
    if (!open()) return false;

    // 同じ surface+pos の既存エントリを削除（1語彙1品詞=1エントリ）
    QSqlQuery del(db_);
    del.prepare("DELETE FROM vocabulary WHERE surface=? AND pos=?");
    del.addBindValue(entry.kanji);
    del.addBindValue(QString::number(mecabPos));
    del.exec();

    Vocabulary v;
    v.surface  = entry.kanji;
    v.reading  = entry.reading;
    v.okurigana = QString();
    v.pos      = QString::number(mecabPos);
    v.prev_pos = prevPos > 0 ? QString::number(prevPos) : QString();
    v.next_pos = nextPos > 0 ? QString::number(nextPos) : QString();
    return insertOrReplace(v);
}

QVector<Vocabulary> VocabularyDb::getAll()
{
    QVector<Vocabulary> results;
    if (!open()) return results;

    QSqlQuery query(db_);
    if (!query.exec("SELECT surface, reading, okurigana, pos, prev_pos, next_pos FROM vocabulary")) {
        qWarning() << "getAll failed:" << query.lastError().text();
        return results;
    }

    while (query.next()) {
        Vocabulary v;
        v.surface   = query.value(0).toString();
        v.reading   = query.value(1).toString();
        v.okurigana = query.value(2).toString();
        v.pos       = query.value(3).toString();
        v.prev_pos  = query.value(4).toString();
        v.next_pos  = query.value(5).toString();
        results.append(v);
    }

    return results;
}

QVector<Vocabulary> VocabularyDb::getJumanUnknownEntries()
{
    QVector<Vocabulary> results;
    if (!open()) return results;

    QSqlQuery query(db_);
    if (!query.exec("SELECT surface, reading FROM vocabulary WHERE juman_unknown = 1")) {
        qWarning() << "getJumanUnknownEntries failed:" << query.lastError().text();
        return results;
    }

    while (query.next()) {
        Vocabulary v;
        v.surface      = query.value(0).toString();
        v.reading      = query.value(1).toString();
        v.jumanUnknown = true;
        results.append(v);
    }

    return results;
}
