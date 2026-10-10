#include "SharedCorrectionDb.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QTextStream>

namespace {

QString connectionName(const char* prefix)
{
    return QString::fromLatin1(prefix) + QUuid::createUuid().toString(QUuid::WithoutBraces);
}

void closeConnection(QSqlDatabase& db, const QString& name)
{
    db.close();
    db = QSqlDatabase();
    QSqlDatabase::removeDatabase(name);
}

bool fail(SharedCorrectionDbResult* result, const QString& message)
{
    if (result) result->error = message;
    return false;
}

bool execSql(QSqlQuery& query, const QString& sql, SharedCorrectionDbResult* result)
{
    if (query.exec(sql)) return true;
    return fail(result, query.lastError().text() + QStringLiteral(" / ") + sql.left(120));
}

QString tsvValue(QString value)
{
    value.replace(QLatin1Char('\t'), QLatin1Char(' '));
    value.replace(QLatin1Char('\r'), QLatin1Char(' '));
    value.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return value;
}

bool writeContentsTsv(const QString& dbPath, const QString& outputPath, QString* error)
{
    const QString name = connectionName("shared_list_");
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
    db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
    db.setDatabaseName(dbPath);
    if (!db.open()) {
        if (error) *error = db.lastError().text();
        closeConnection(db, name);
        return false;
    }

    QSaveFile file(outputPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = file.errorString();
        closeConnection(db, name);
        return false;
    }
    QTextStream stream(&file);
    stream.setEncoding(QStringConverter::Utf8);
    // Excel等で開いた際にもUTF-8と判別できるようBOMを付ける。
    stream.setGenerateByteOrderMark(true);
    stream << "id\tsurface\treading\tconfidence\ttrain_count\tvalidation_count\t"
              "validation_correct\tvalidation_accuracy\tevaluation_method\tupdated_at\t"
              "link_count\tcontext_conditions\n";

    QSqlQuery readings(db);
    if (!readings.exec(QStringLiteral(
        "SELECT r.id,r.surface,r.reading,r.confidence,s.train_count,s.validation_count,"
        "s.validation_correct,s.validation_accuracy,s.evaluation_method,r.updated_at "
        "FROM context_readings r JOIN reading_statistics s ON s.reading_id=r.id "
        "ORDER BY r.surface,r.reading"))) {
        if (error) *error = readings.lastError().text();
        file.cancelWriting();
        closeConnection(db, name);
        return false;
    }
    while (readings.next()) {
        QSqlQuery links(db);
        links.prepare(QStringLiteral(
            "SELECT position,pos,surface,weight FROM context_links "
            "WHERE reading_id=? ORDER BY position"));
        links.addBindValue(readings.value(0));
        if (!links.exec()) {
            if (error) *error = links.lastError().text();
            file.cancelWriting();
            closeConnection(db, name);
            return false;
        }
        QStringList conditions;
        while (links.next()) {
            QString condition = QStringLiteral("%1:%2:%3")
                .arg(links.value(0).toInt())
                .arg(links.value(1).toString(), links.value(2).toString());
            if (!links.value(3).isNull()) condition += QStringLiteral(":w=%1").arg(links.value(3).toInt());
            conditions.append(condition);
        }
        QStringList fields;
        for (int i = 0; i < 10; ++i) fields.append(tsvValue(readings.value(i).toString()));
        fields.append(QString::number(conditions.size()));
        fields.append(tsvValue(conditions.join(QStringLiteral(" | "))));
        stream << fields.join(QLatin1Char('\t')) << QLatin1Char('\n');
    }
    stream.flush();
    const bool committed = file.commit();
    if (!committed && error) *error = file.errorString();
    closeConnection(db, name);
    return committed;
}

} // namespace

bool SharedCorrectionDb::exportDistributable(const QString& sourceDbPath,
                                             const QString& outputDbPath,
                                             SharedCorrectionDbResult* result)
{
    SharedCorrectionDbResult local;
    if (!result) result = &local;
    *result = SharedCorrectionDbResult();

    if (sourceDbPath.isEmpty() || !QFileInfo::exists(sourceDbPath))
        return fail(result, QStringLiteral("補正DBが見つかりません: %1").arg(sourceDbPath));
    if (outputDbPath.isEmpty())
        return fail(result, QStringLiteral("出力先が指定されていません。"));
    if (QFileInfo(sourceDbPath).absoluteFilePath() == QFileInfo(outputDbPath).absoluteFilePath())
        return fail(result, QStringLiteral("元DBと同じ場所へは書き出せません。"));

    const QString temporaryPath = outputDbPath + QStringLiteral(".tmp");
    const QFileInfo outputInfo(outputDbPath);
    const QString listPath = outputInfo.dir().filePath(outputInfo.completeBaseName()
        + QStringLiteral("_contents.tsv"));
    const QString temporaryListPath = listPath + QStringLiteral(".tmp");
    QFile::remove(temporaryPath);
    QFile::remove(temporaryListPath);

    const QString sourceName = connectionName("shared_src_");
    const QString outputName = connectionName("shared_out_");
    QSqlDatabase source = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), sourceName);
    source.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
    source.setDatabaseName(sourceDbPath);
    if (!source.open()) {
        const QString error = source.lastError().text();
        closeConnection(source, sourceName);
        return fail(result, error);
    }

    QSqlDatabase output = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), outputName);
    output.setDatabaseName(temporaryPath);
    if (!output.open()) {
        const QString error = output.lastError().text();
        closeConnection(source, sourceName);
        closeConnection(output, outputName);
        return fail(result, error);
    }

    QSqlQuery out(output);
    const QStringList schema = {
        QStringLiteral("CREATE TABLE context_readings (id INTEGER PRIMARY KEY, surface TEXT NOT NULL, reading TEXT NOT NULL, confidence INTEGER NOT NULL DEFAULT 1, updated_at TEXT NOT NULL, UNIQUE(surface,reading))"),
        QStringLiteral("CREATE INDEX idx_cr_surface ON context_readings(surface)"),
        QStringLiteral("CREATE TABLE context_links (reading_id INTEGER NOT NULL REFERENCES context_readings(id) ON DELETE CASCADE, position INTEGER NOT NULL, pos TEXT, surface TEXT, weight INTEGER, PRIMARY KEY(reading_id,position))"),
        QStringLiteral("CREATE TABLE reading_statistics (reading_id INTEGER PRIMARY KEY REFERENCES context_readings(id) ON DELETE CASCADE, train_count INTEGER NOT NULL DEFAULT 0, validation_count INTEGER NOT NULL DEFAULT 0, validation_correct INTEGER NOT NULL DEFAULT 0, validation_accuracy REAL, precision_value REAL, recall_value REAL, evaluation_method TEXT NOT NULL, evaluated_at TEXT, note TEXT)"),
        QStringLiteral("CREATE TABLE db_metadata (key TEXT PRIMARY KEY, value TEXT NOT NULL)"),
        QStringLiteral("PRAGMA foreign_keys=ON")
    };
    for (const QString& sql : schema) {
        if (!execSql(out, sql, result)) {
            closeConnection(source, sourceName);
            closeConnection(output, outputName);
            QFile::remove(temporaryPath);
            return false;
        }
    }

    if (!output.transaction()) {
        const QString error = output.lastError().text();
        closeConnection(source, sourceName);
        closeConnection(output, outputName);
        QFile::remove(temporaryPath);
        return fail(result, error);
    }

    QSqlQuery sourceReadings(source);
    if (!sourceReadings.exec(QStringLiteral("SELECT id,surface,reading,confidence,updated_at FROM context_readings ORDER BY id"))) {
        const QString error = sourceReadings.lastError().text();
        output.rollback();
        closeConnection(source, sourceName);
        closeConnection(output, outputName);
        QFile::remove(temporaryPath);
        return fail(result, error);
    }
    QSqlQuery insertReading(output);
    insertReading.prepare(QStringLiteral("INSERT INTO context_readings(id,surface,reading,confidence,updated_at) VALUES(?,?,?,?,?)"));
    QSqlQuery insertStats(output);
    insertStats.prepare(QStringLiteral("INSERT INTO reading_statistics(reading_id,train_count,evaluation_method,note) VALUES(?,?,?,?)"));
    while (sourceReadings.next()) {
        for (int i = 0; i < 5; ++i) insertReading.bindValue(i, sourceReadings.value(i));
        if (!insertReading.exec()) {
            result->error = insertReading.lastError().text();
            output.rollback();
            closeConnection(source, sourceName);
            closeConnection(output, outputName);
            QFile::remove(temporaryPath);
            return false;
        }
        insertStats.bindValue(0, sourceReadings.value(0));
        insertStats.bindValue(1, sourceReadings.value(3));
        insertStats.bindValue(2, QStringLiteral("legacy_confidence_only"));
        insertStats.bindValue(3, QStringLiteral("confidenceを暫定件数として移行。検証精度は未評価。"));
        if (!insertStats.exec()) {
            result->error = insertStats.lastError().text();
            output.rollback();
            closeConnection(source, sourceName);
            closeConnection(output, outputName);
            QFile::remove(temporaryPath);
            return false;
        }
        ++result->readingCount;
        ++result->statisticsCount;
    }

    QSqlQuery sourceLinks(source);
    // ローカルDBには、過去に読みルールだけ削除されて context_links が残った
    // 孤立行が存在する場合がある。共有DBへは親の読みが現存する条件だけを出力する。
    if (!sourceLinks.exec(QStringLiteral(
        "SELECT l.reading_id,l.position,l.pos,l.surface,l.weight "
        "FROM context_links l INNER JOIN context_readings r ON r.id=l.reading_id "
        "ORDER BY l.reading_id,l.position"))) {
        result->error = sourceLinks.lastError().text();
        output.rollback();
        closeConnection(source, sourceName);
        closeConnection(output, outputName);
        QFile::remove(temporaryPath);
        return false;
    }
    QSqlQuery insertLink(output);
    insertLink.prepare(QStringLiteral("INSERT INTO context_links(reading_id,position,pos,surface,weight) VALUES(?,?,?,?,?)"));
    while (sourceLinks.next()) {
        for (int i = 0; i < 5; ++i) insertLink.bindValue(i, sourceLinks.value(i));
        if (!insertLink.exec()) {
            result->error = insertLink.lastError().text();
            output.rollback();
            closeConnection(source, sourceName);
            closeConnection(output, outputName);
            QFile::remove(temporaryPath);
            return false;
        }
        ++result->linkCount;
    }

    QSqlQuery metadata(output);
    metadata.prepare(QStringLiteral("INSERT INTO db_metadata(key,value) VALUES(?,?)"));
    const QString applicationName = QCoreApplication::applicationName().isEmpty()
        ? QStringLiteral("qtMecabon2") : QCoreApplication::applicationName();
    const QString applicationVersion = QCoreApplication::applicationVersion().isEmpty()
        ? QStringLiteral("unknown") : QCoreApplication::applicationVersion();
    const QList<QPair<QString, QString>> values = {
        {QStringLiteral("schema_version"), QStringLiteral("1")},
        {QStringLiteral("database_type"), QStringLiteral("distributable_context_reading")},
        {QStringLiteral("contains_source_text"), QStringLiteral("0")},
        {QStringLiteral("generated_at"), QDateTime::currentDateTime().toString(Qt::ISODate)},
        {QStringLiteral("application_name"), applicationName},
        {QStringLiteral("application_version"), applicationVersion}
    };
    for (const auto& value : values) {
        metadata.bindValue(0, value.first);
        metadata.bindValue(1, value.second);
        if (!metadata.exec()) {
            result->error = metadata.lastError().text();
            output.rollback();
            closeConnection(source, sourceName);
            closeConnection(output, outputName);
            QFile::remove(temporaryPath);
            return false;
        }
    }

    if (!output.commit()) {
        result->error = output.lastError().text();
        closeConnection(source, sourceName);
        closeConnection(output, outputName);
        QFile::remove(temporaryPath);
        return false;
    }
    closeConnection(source, sourceName);
    closeConnection(output, outputName);

    SharedCorrectionDbResult auditResult;
    if (!auditDistributable(temporaryPath, &auditResult)) {
        QFile::remove(temporaryPath);
        return fail(result, QStringLiteral("生成後監査に失敗しました: %1").arg(auditResult.error));
    }

    QString listError;
    if (!writeContentsTsv(temporaryPath, temporaryListPath, &listError)) {
        QFile::remove(temporaryPath);
        QFile::remove(temporaryListPath);
        return fail(result, QStringLiteral("語彙一覧の生成に失敗しました: %1").arg(listError));
    }

    if (QFileInfo::exists(outputDbPath) && !QFile::remove(outputDbPath)) {
        QFile::remove(temporaryPath);
        return fail(result, QStringLiteral("既存の出力DBを置き換えられません。"));
    }
    if (!QFile::rename(temporaryPath, outputDbPath)) {
        QFile::remove(temporaryPath);
        QFile::remove(temporaryListPath);
        return fail(result, QStringLiteral("一時DBを出力先へ移動できません。"));
    }
    if (QFileInfo::exists(listPath) && !QFile::remove(listPath)) {
        QFile::remove(temporaryListPath);
        return fail(result, QStringLiteral("既存の語彙一覧を置き換えられません。"));
    }
    if (!QFile::rename(temporaryListPath, listPath)) {
        QFile::remove(temporaryListPath);
        return fail(result, QStringLiteral("語彙一覧を出力先へ移動できません。"));
    }
    result->listPath = listPath;
    result->error.clear();
    return true;
}

bool SharedCorrectionDb::auditDistributable(const QString& dbPath,
                                            SharedCorrectionDbResult* result)
{
    SharedCorrectionDbResult local;
    if (!result) result = &local;
    *result = SharedCorrectionDbResult();

    const QString name = connectionName("shared_audit_");
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
    db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
    db.setDatabaseName(dbPath);
    if (!db.open()) {
        const QString error = db.lastError().text();
        closeConnection(db, name);
        return fail(result, error);
    }

    const QSet<QString> allowedTables = {
        QStringLiteral("context_readings"), QStringLiteral("context_links"),
        QStringLiteral("reading_statistics"), QStringLiteral("db_metadata")
    };
    QSqlQuery tables(db);
    if (!tables.exec(QStringLiteral("SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'"))) {
        const QString error = tables.lastError().text();
        closeConnection(db, name);
        return fail(result, error);
    }
    QSet<QString> foundTables;
    while (tables.next()) {
        const QString table = tables.value(0).toString();
        foundTables.insert(table);
        if (!allowedTables.contains(table)) {
            closeConnection(db, name);
            return fail(result, QStringLiteral("許可されていないテーブルがあります: %1").arg(table));
        }
    }
    if (foundTables != allowedTables) {
        closeConnection(db, name);
        return fail(result, QStringLiteral("共有DBの必須テーブルが不足しています。"));
    }

    const QSet<QString> forbiddenColumns = {
        QStringLiteral("example_sentence"), QStringLiteral("context_text"),
        QStringLiteral("original_text"), QStringLiteral("originalSentence"),
        QStringLiteral("filePath"), QStringLiteral("source_report"),
        QStringLiteral("previous_text"), QStringLiteral("target_text"),
        QStringLiteral("following_text")
    };
    for (const QString& table : allowedTables) {
        QSqlQuery columns(db);
        if (!columns.exec(QStringLiteral("PRAGMA table_info([%1])").arg(table))) {
            const QString error = columns.lastError().text();
            closeConnection(db, name);
            return fail(result, error);
        }
        while (columns.next()) {
            const QString column = columns.value(1).toString();
            for (const QString& forbidden : forbiddenColumns) {
                if (column.compare(forbidden, Qt::CaseInsensitive) == 0) {
                    closeConnection(db, name);
                    return fail(result, QStringLiteral("原文系の列を検出しました: %1.%2").arg(table, column));
                }
            }
        }
    }

    QSqlQuery metadata(db);
    metadata.prepare(QStringLiteral("SELECT value FROM db_metadata WHERE key='contains_source_text'"));
    if (!metadata.exec() || !metadata.next() || metadata.value(0).toString() != QStringLiteral("0")) {
        closeConnection(db, name);
        return fail(result, QStringLiteral("原文なしDBのメタ情報を確認できません。"));
    }
    QSqlQuery integrity(db);
    if (!integrity.exec(QStringLiteral("PRAGMA integrity_check")) || !integrity.next()
        || integrity.value(0).toString() != QStringLiteral("ok")) {
        closeConnection(db, name);
        return fail(result, QStringLiteral("SQLite整合性検査に失敗しました。"));
    }

    QSqlQuery count(db);
    if (count.exec(QStringLiteral("SELECT count(*) FROM context_readings")) && count.next())
        result->readingCount = count.value(0).toInt();
    if (count.exec(QStringLiteral("SELECT count(*) FROM context_links")) && count.next())
        result->linkCount = count.value(0).toInt();
    if (count.exec(QStringLiteral("SELECT count(*) FROM reading_statistics")) && count.next())
        result->statisticsCount = count.value(0).toInt();

    closeConnection(db, name);
    result->error.clear();
    return true;
}

bool SharedCorrectionDb::importNewRules(const QString& sharedDbPath,
                                        const QString& localDbPath,
                                        SharedCorrectionDbResult* result)
{
    SharedCorrectionDbResult local;
    if (!result) result = &local;
    *result = SharedCorrectionDbResult();

    SharedCorrectionDbResult auditResult;
    if (!auditDistributable(sharedDbPath, &auditResult))
        return fail(result, QStringLiteral("共有DBの監査に失敗しました: %1").arg(auditResult.error));
    result->readingCount = auditResult.readingCount;
    result->linkCount = auditResult.linkCount;
    result->statisticsCount = auditResult.statisticsCount;

    const QString sharedName = connectionName("shared_import_src_");
    const QString localName = connectionName("shared_import_dst_");
    QSqlDatabase shared = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), sharedName);
    shared.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
    shared.setDatabaseName(sharedDbPath);
    QSqlDatabase destination = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), localName);
    destination.setDatabaseName(localDbPath);
    if (!shared.open() || !destination.open()) {
        const QString error = !shared.isOpen() ? shared.lastError().text() : destination.lastError().text();
        closeConnection(shared, sharedName);
        closeConnection(destination, localName);
        return fail(result, error);
    }
    QSqlQuery pragma(destination);
    pragma.exec(QStringLiteral("PRAGMA foreign_keys=ON"));
    if (!destination.transaction()) {
        const QString error = destination.lastError().text();
        closeConnection(shared, sharedName);
        closeConnection(destination, localName);
        return fail(result, error);
    }

    QSqlQuery readings(shared);
    if (!readings.exec(QStringLiteral("SELECT id,surface,reading,confidence,updated_at FROM context_readings ORDER BY id"))) {
        result->error = readings.lastError().text();
        destination.rollback();
        closeConnection(shared, sharedName);
        closeConnection(destination, localName);
        return false;
    }
    while (readings.next()) {
        const qint64 sourceId = readings.value(0).toLongLong();
        QSqlQuery exists(destination);
        exists.prepare(QStringLiteral("SELECT id FROM context_readings WHERE surface=? AND reading=?"));
        exists.addBindValue(readings.value(1));
        exists.addBindValue(readings.value(2));
        if (!exists.exec()) {
            result->error = exists.lastError().text();
            destination.rollback();
            closeConnection(shared, sharedName);
            closeConnection(destination, localName);
            return false;
        }
        if (exists.next()) {
            ++result->keptLocalCount;
            continue;
        }

        QSqlQuery insert(destination);
        insert.prepare(QStringLiteral("INSERT INTO context_readings(surface,reading,confidence,updated_at) VALUES(?,?,?,?)"));
        for (int i = 1; i < 5; ++i) insert.bindValue(i - 1, readings.value(i));
        if (!insert.exec()) {
            result->error = insert.lastError().text();
            destination.rollback();
            closeConnection(shared, sharedName);
            closeConnection(destination, localName);
            return false;
        }
        const qint64 destinationId = insert.lastInsertId().toLongLong();
        QSqlQuery links(shared);
        links.prepare(QStringLiteral("SELECT position,pos,surface,weight FROM context_links WHERE reading_id=? ORDER BY position"));
        links.addBindValue(sourceId);
        if (!links.exec()) {
            result->error = links.lastError().text();
            destination.rollback();
            closeConnection(shared, sharedName);
            closeConnection(destination, localName);
            return false;
        }
        while (links.next()) {
            QSqlQuery addLink(destination);
            addLink.prepare(QStringLiteral("INSERT INTO context_links(reading_id,position,pos,surface,weight) VALUES(?,?,?,?,?)"));
            addLink.addBindValue(destinationId);
            for (int i = 0; i < 4; ++i) addLink.bindValue(i + 1, links.value(i));
            if (!addLink.exec()) {
                result->error = addLink.lastError().text();
                destination.rollback();
                closeConnection(shared, sharedName);
                closeConnection(destination, localName);
                return false;
            }
        }
        ++result->importedCount;
    }

    if (!destination.commit()) {
        result->error = destination.lastError().text();
        closeConnection(shared, sharedName);
        closeConnection(destination, localName);
        return false;
    }
    closeConnection(shared, sharedName);
    closeConnection(destination, localName);
    result->error.clear();
    return true;
}
