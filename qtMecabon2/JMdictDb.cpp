#include "JMdictDb.h"
#include <QSqlQuery>
#include <QSqlError>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QDebug>

JMdictDb::JMdictDb(const QString& dbPath)
    : dbPath_(dbPath)
{
}

JMdictDb::~JMdictDb()
{
    if (opened_) {
        db_.close();
    }
}

bool JMdictDb::open() const
{
    if (opened_) return true;

    // 接続名をインスタンスごとにユニークにする（スレッド/ウィジェット間の競合防止）
    QString connName = QString("JMdictDb_%1").arg(reinterpret_cast<quintptr>(this));
    db_ = QSqlDatabase::addDatabase("QSQLITE", connName);
    db_.setDatabaseName(dbPath_);
    db_.setConnectOptions("QSQLITE_OPEN_READONLY");

    if (!db_.open()) {
        qWarning() << "JMdictDb: failed to open" << dbPath_ << db_.lastError().text();
        return false;
    }

    QSqlQuery q(db_);
    q.exec("PRAGMA query_only = ON");
    q.exec("PRAGMA journal_mode = OFF");
    q.exec("PRAGMA cache_size = 4000");

    opened_ = true;
    return true;
}

QStringList JMdictDb::lookupReadings(const QString& surface) const
{
    if (!open()) return {};

    QStringList results;
    QSqlQuery q(db_);

    q.prepare(R"(
        SELECT json_extract(k.value, '$.written')
        FROM entries e, json_each(e.kana) k
        WHERE EXISTS (
            SELECT 1 FROM json_each(e.kanji) j
            WHERE json_extract(j.value, '$.written') = :surface
        )
        AND (
            json_array_length(json_extract(k.value, '$.restr')) = 0
            OR EXISTS (
                SELECT 1 FROM json_each(json_extract(k.value, '$.restr')) r
                WHERE r.value = :surface2
            )
        )
    )");
    q.bindValue(":surface",  surface);
    q.bindValue(":surface2", surface);

    if (!q.exec()) {
        qWarning() << "JMdictDb::lookupReadings failed:" << q.lastError().text();
        return {};
    }

    while (q.next())
        results << q.value(0).toString();

    return results;
}

QStringList JMdictDb::lookupFullEntries(const QString& word) const
{
    if (!open()) return {};

    QSqlQuery q(db_);
    q.prepare(R"(
        SELECT e.ent_seq, e.kanji, e.kana
        FROM entries e
        WHERE EXISTS (
            SELECT 1 FROM json_each(e.kanji) j
            WHERE json_extract(j.value, '$.written') = :word1
        )
        OR EXISTS (
            SELECT 1 FROM json_each(e.kana) k
            WHERE json_extract(k.value, '$.written') = :word2
        )
    )");
    q.bindValue(":word1", word);
    q.bindValue(":word2", word);

    if (!q.exec()) {
        qWarning() << "JMdictDb::lookupFullEntries failed:" << q.lastError().text();
        return {};
    }

    struct EntryInfo { qint64 seq; QString kanji; QString kana; };
    QList<EntryInfo> entries;
    while (q.next()) {
        const qint64 seq = q.value(0).toLongLong();
        const QJsonDocument kanjiDoc = QJsonDocument::fromJson(q.value(1).toString().toUtf8());
        const QJsonDocument kanaDoc  = QJsonDocument::fromJson(q.value(2).toString().toUtf8());
        QStringList kanjiList, kanaList;
        if (kanjiDoc.isArray())
            for (const auto& v : kanjiDoc.array())
                kanjiList << v.toObject().value("written").toString();
        if (kanaDoc.isArray())
            for (const auto& v : kanaDoc.array())
                kanaList << v.toObject().value("written").toString();
        entries << EntryInfo{ seq, kanjiList.join(QStringLiteral("／")), kanaList.join(QStringLiteral("／")) };
    }

    QStringList results;
    for (const EntryInfo& entry : entries) {
        QSqlQuery sq(db_);
        sq.prepare(R"(
            SELECT glosses, pos FROM senses
            WHERE ent_seq = :seq AND (lang IS NULL OR lang = 'eng')
            ORDER BY sort_order
        )");
        sq.bindValue(":seq", entry.seq);
        if (!sq.exec()) continue;

        QString header = entry.kanji.isEmpty() ? entry.kana : entry.kanji;
        if (!entry.kana.isEmpty() && !entry.kanji.isEmpty())
            header += QStringLiteral(" 【%1】").arg(entry.kana);
        results << header;

        int senseNo = 1;
        while (sq.next()) {
            const QJsonDocument glossDoc = QJsonDocument::fromJson(sq.value(0).toString().toUtf8());
            const QJsonDocument posDoc   = QJsonDocument::fromJson(sq.value(1).toString().toUtf8());
            QStringList glosses, poss;
            if (glossDoc.isArray())
                for (const auto& v : glossDoc.array()) glosses << v.toString();
            if (posDoc.isArray())
                for (const auto& v : posDoc.array()) poss << v.toString();
            if (glosses.isEmpty()) continue;
            QString line = QStringLiteral("  %1. %2").arg(senseNo++).arg(glosses.join(QStringLiteral("; ")));
            if (!poss.isEmpty())
                line += QStringLiteral(" (%1)").arg(poss.join(QStringLiteral(",")));
            results << line;
        }
    }

    return results;
}

QStringList JMdictDb::lookupByKana(const QString& kana) const
{
    if (!open()) return {};

    QStringList results;
    QSqlQuery q(db_);

    q.prepare(R"(
        SELECT json_extract(j.value, '$.written')
        FROM entries e, json_each(e.kanji) j
        WHERE EXISTS (
            SELECT 1 FROM json_each(e.kana) k
            WHERE json_extract(k.value, '$.written') = :kana
        )
    )");
    q.bindValue(":kana", kana);

    if (!q.exec()) {
        qWarning() << "JMdictDb::lookupByKana failed:" << q.lastError().text();
        return {};
    }

    while (q.next())
        results << q.value(0).toString();

    return results;
}
