
#if 1

#include "ConfirmRequestDb.h"

ConfirmRequestDb::ConfirmRequestDb(const QString& dbPath) : dbPath_(dbPath) {}

ConfirmRequestDb::~ConfirmRequestDb() {
    if (opened_) {
        db_.close();
        opened_ = false;
    }
}

bool ConfirmRequestDb::isOpen() const {
    return opened_;
}

bool ConfirmRequestDb::open() {
    if (opened_) return true;

    if (!QSqlDatabase::isDriverAvailable("QSQLITE")) {
        qWarning() << "ConfirmRequestDb: QSQLITE driver not available";
        return false;
    }
    QString connName = QString("ConfirmRequestDb_%1").arg(reinterpret_cast<quintptr>(this));
    db_ = QSqlDatabase::addDatabase("QSQLITE", connName);
    db_.setDatabaseName(dbPath_);
    qDebug() << "ConfirmRequestDb: opening" << dbPath_ << "connName=" << connName;

    if (!db_.open()) {
        qWarning() << "ConfirmRequestDb: DB open failed:" << db_.lastError().text();
        return false;
    }
    opened_ = true;

    // 未知語・エンジン不一致検出のたびにinsert（読み上げ中に継続発生）するテーブルなので、
    // デフォルト設定(journal_mode=DELETE + synchronous=FULL)のままだと1件ごとにfsyncが
    // 走りHDDアクセスが増える。WAL+NORMALにしてfsync頻度を下げる（2026-08-17、HDDアクセス削減目的）
    QSqlQuery pragma(db_);
    pragma.exec("PRAGMA journal_mode = WAL");
    pragma.exec("PRAGMA synchronous = NORMAL");

    return true;
}

bool ConfirmRequestDb::createTables() {
    if (!open()) return false;

    QSqlQuery query(db_);
    bool ok = query.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS original_sentence (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            idfilePath INTEGER,
            lineNumber INTEGER,
            status INTEGER,
            createdAt INTEGER,
            originalSentence TEXT
        );
    )SQL") &&
    query.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS unconfirmed_word (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            status INTEGER,
            idoriginalSentence INTEGER,
            originalWord TEXT,
            correctedReading TEXT,
            readings_json TEXT
        );
    )SQL");
    // マイグレーション: 既存DBにカラムが無い場合のみ追加（エラーは無視）
    QSqlQuery mig(db_);
    mig.exec("ALTER TABLE unconfirmed_word ADD COLUMN readings_json TEXT");
    mig.exec("ALTER TABLE unconfirmed_word ADD COLUMN mecabReading TEXT");
    return ok;
}

bool ConfirmRequestDb::insertOriginalSentence(const OriginalSentence& sentence) {
    if (!open()) return false;

    QSqlQuery query(db_);
    query.prepare(R"SQL(
        INSERT INTO original_sentence (idfilePath, lineNumber, status, createdAt, originalSentence)
        VALUES (?, ?, ?, ?, ?)
    )SQL");
    query.addBindValue(sentence.idfilePath);
    query.addBindValue(sentence.lineNumber);
    query.addBindValue(sentence.status);
    query.addBindValue(sentence.createdAt);
    query.addBindValue(sentence.originalSentence);
    return query.exec();
}

bool ConfirmRequestDb::insertUnconfirmedWord(const UnconfirmedWord& word, bool* outAlreadyExisted) {
    if (outAlreadyExisted) *outAlreadyExisted = false;
    if (!open()) return false;

    // 同一 originalWord が「未確定（status=0）」で既存なら readings_json のみ更新して返す
    // 確定済み(1)・無視(2)の場合は再登録を許可して再レビュー可能にする
    QSqlQuery check(db_);
    check.prepare("SELECT 1 FROM unconfirmed_word WHERE originalWord = ? AND status = 0 LIMIT 1");
    check.addBindValue(word.originalWord);
    if (check.exec() && check.next()) {
        // readings_json だけ更新（correctedReading/status はユーザー編集を保持）
        QSqlQuery upd(db_);
        upd.prepare("UPDATE unconfirmed_word SET readings_json = ? WHERE originalWord = ? AND status = 0");
        upd.addBindValue(word.readingsJson);
        upd.addBindValue(word.originalWord);
        upd.exec();
        qDebug() << "[ConfirmDb] 既存エントリのreadings_jsonを更新:" << word.originalWord;
        if (outAlreadyExisted) *outAlreadyExisted = true;
        return true;
    }

    QSqlQuery query(db_);
    query.prepare(R"SQL(
        INSERT INTO unconfirmed_word (status, idoriginalSentence, originalWord, correctedReading, readings_json)
        VALUES (?, ?, ?, ?, ?)
    )SQL");
    query.addBindValue(word.status);
    query.addBindValue(word.idoriginalSentence);
    query.addBindValue(word.originalWord);
    query.addBindValue(word.correctedReading);
    query.addBindValue(word.readingsJson);
    return query.exec();
}

QVector<UnconfirmedWord> ConfirmRequestDb::getUnconfirmedWords() {
    QVector<UnconfirmedWord> list;
    if (!open()) return list;

    QSqlQuery query(db_);
    if (!query.exec("SELECT id, status, idoriginalSentence, originalWord, correctedReading, readings_json FROM unconfirmed_word"
                    " WHERE status = 0 AND (correctedReading IS NULL OR correctedReading = '')"))
        return list;

    while (query.next()) {
        UnconfirmedWord w;
        w.id = query.value(0).toInt();
        w.status = query.value(1).toInt();
        w.idoriginalSentence = query.value(2).toInt();
        w.originalWord = query.value(3).toString();
        w.correctedReading = query.value(4).toString();
        w.readingsJson = query.value(5).toString();
        list.append(w);
    }
    return list;
}

QVector<UnconfirmedWord> ConfirmRequestDb::getConfirmedWords() {
    QVector<UnconfirmedWord> list;
    if (!open()) return list;

    QSqlQuery query(db_);
    if (!query.exec("SELECT id, status, idoriginalSentence, originalWord, correctedReading, readings_json"
                    " FROM unconfirmed_word WHERE status = 1 ORDER BY id DESC"))
        return list;

    while (query.next()) {
        UnconfirmedWord w;
        w.id                 = query.value(0).toInt();
        w.status             = query.value(1).toInt();
        w.idoriginalSentence = query.value(2).toInt();
        w.originalWord       = query.value(3).toString();
        w.correctedReading   = query.value(4).toString();
        w.readingsJson       = query.value(5).toString();
        list.append(w);
    }
    return list;
}

bool ConfirmRequestDb::updateCorrectedReading(int wordId, const QString& corrected) {
    if (!open()) return false;

    QSqlQuery query(db_);
    query.prepare("UPDATE unconfirmed_word SET correctedReading = ?, status = 1 WHERE id = ?");
    query.addBindValue(corrected);
    query.addBindValue(wordId);
    return query.exec();
}

bool ConfirmRequestDb::clearCorrectedReading(int wordId) {
    if (!open()) return false;

    QSqlQuery query(db_);
    query.prepare("UPDATE unconfirmed_word SET correctedReading = '' WHERE id = ?");
    query.addBindValue(wordId);
    return query.exec();
}

bool ConfirmRequestDb::updateStatus(int wordId, int status) {
    if (!open()) return false;

    QSqlQuery query(db_);
    query.prepare("UPDATE unconfirmed_word SET status = ? WHERE id = ?");
    query.addBindValue(status);
    query.addBindValue(wordId);
    return query.exec();
}

bool ConfirmRequestDb::deleteWord(int wordId) {
    // 物理削除すると再起動時に registerIfNotExists が「未登録」と判断して再登録してしまう。
    // status=2（無視済み）にすることでリストから消しつつ、再登録も防ぐ。
    return updateStatus(wordId, 2);
}

bool ConfirmRequestDb::registerIfNotExists(const VocabEntry& entry,
                                           unsigned short mecabPosid,
                                           int lineNumber,
                                           unsigned short prevPos,
                                           const QString& prevKana,
                                           const QString& example,
                                           const QString& readingsJson)
{
    if (!open()) return false;

    // 既登録チェック: (originalWord + mecabReading) 単位でユニーク
    // 同じ surface でも読みが違えば別エントリ（カク/カド/ツノ それぞれ登録可能）
    // status=1(確定済み) / status=2(無視) なら何もしない
    QSqlQuery check(db_);
    check.prepare("SELECT status FROM unconfirmed_word WHERE originalWord = ? AND mecabReading = ? LIMIT 1");
    check.addBindValue(entry.kanji);
    check.addBindValue(entry.reading);
    if (check.exec() && check.next()) {
        int status = check.value(0).toInt();
        if (status == 0 && !readingsJson.isEmpty()) {
            QSqlQuery upd(db_);
            // readings_json のみ更新（行番号・原文は最初の出現箇所を保持）
            upd.prepare("UPDATE unconfirmed_word SET readings_json = ? WHERE originalWord = ? AND mecabReading = ? AND status = 0");
            upd.addBindValue(readingsJson);
            upd.addBindValue(entry.kanji);
            upd.addBindValue(entry.reading);
            upd.exec();
            qDebug() << "[ConfirmDb] readings_json更新:" << entry.kanji << entry.reading;
        }
        return true;
    }

    UnconfirmedWord word;
    word.status             = 0;
    word.idoriginalSentence = lineNumber;
    word.originalWord       = entry.kanji;
    word.correctedReading   = QString();
    word.mecabReading       = entry.reading;
    word.jyumanReading      = QString();
    word.voicevoxReading    = QString();
    word.readingsJson       = readingsJson;
    return insertUnconfirmedWord(word);
}

bool ConfirmRequestDb::registerForceConfirm(const VocabEntry& entry,
                                             unsigned short mecabPosid,
                                             int lineNumber,
                                             unsigned short prevPos,
                                             const QString& prevKana,
                                             const QString& example,
                                             const QString& readingsJson)
{
    if (!open()) return false;

    // セッション内dedupに加え、過去セッションの完全同一例も再登録しない。
    // status=2で確認済みにした旧字体・ルビ由来の例が、再起動後に同じ内容で
    // 未確認へ戻る問題を防ぐ。異なる文脈はreadings_jsonが異なるため保持される。
    QSqlQuery check(db_);
    check.prepare("SELECT 1 FROM unconfirmed_word WHERE originalWord = ? AND readings_json = ? LIMIT 1");
    check.addBindValue(entry.kanji);
    check.addBindValue(readingsJson);
    if (check.exec() && check.next())
        return true;

    QSqlQuery query(db_);
    query.prepare(R"SQL(
        INSERT INTO unconfirmed_word (status, idoriginalSentence, originalWord, correctedReading, readings_json)
        VALUES (0, ?, ?, ?, ?)
    )SQL");
    query.addBindValue(lineNumber);
    query.addBindValue(entry.kanji);
    query.addBindValue(QString());
    query.addBindValue(readingsJson);
    return query.exec();
}

#else

#include "ConfirmRequestDb.h"

ConfirmRequestDb::ConfirmRequestDb(const QString& dbPath)
    : dbPath_(dbPath.isEmpty() ? getDefaultPath() : dbPath) {
    db_ = QSqlDatabase::addDatabase("QSQLITE", QUuid::createUuid().toString());
    db_.setDatabaseName(dbPath_);
}

ConfirmRequestDb::~ConfirmRequestDb() {
    if (db_.isOpen()) db_.close();  // ← Auto Close
}

QString ConfirmRequestDb::getDefaultPath() {
    return "confirm_requests.sqlite";
}

bool ConfirmRequestDb::open() {
    return db_.open();
}

void ConfirmRequestDb::close() {
    if (db_.isOpen()) db_.close();
}

bool ConfirmRequestDb::ensureOpen() {
    if (!db_.isOpen()) {
        if (!db_.open()) {
            qWarning() << "ConfirmRequestDb: DB open failed:" << db_.lastError().text();
            return false;
        }
    }
    return true;
}

bool ConfirmRequestDb::insertUnconfirmedLine(const QString& filePath, int lineNumber,
                                             const QString& originalText,
                                             const QString& mecabReading,
                                             const QString& jyumanReading,
                                             const QString& voicevoxReading,
                                             int statusFlags)
{
    if (!ensureOpen()) return false;
    QSqlQuery q(db_);
    q.prepare(R"(
        INSERT INTO UnconfirmedLines (
            filePath, lineNumber, originalText,
            mecabReading, jyumanReading, voicevoxReading,
            status, createdAt
        ) VALUES (
            :file, :line, :text, :mecab, :juman, :vox,
            :status, strftime('%s','now')
        )
    )");

    q.bindValue(":file", filePath);
    q.bindValue(":line", lineNumber);
    q.bindValue(":text", originalText);
    q.bindValue(":mecab", mecabReading);
    q.bindValue(":juman", jyumanReading);
    q.bindValue(":vox", voicevoxReading);
    q.bindValue(":status", statusFlags);

    if (!query.exec()) {
        qWarning() << "insertUnconfirmedLine failed:" << query.lastError().text();
        return false;
    }

    return true;
}

QVector<UnconfirmedLine> ConfirmRequestDb::fetchLinesByStatus(int mask, int value, int maxCount, int offset)
{
    QVector<UnconfirmedLine> results;

    if (!ensureOpen()) return results;
    QSqlQuery q(db_);
    q.prepare(R"(
        SELECT * FROM UnconfirmedLines
        WHERE (status & :mask) = :value
        ORDER BY createdAt ASC
        LIMIT :limit OFFSET :offset
    )");

    q.bindValue(":mask", mask);
    q.bindValue(":value", value);
    q.bindValue(":limit", maxCount);
    q.bindValue(":offset", offset);

    if (q.exec()) {
        while (q.next()) {
            UnconfirmedLine l;
            l.id = q.value("id").toInt();
            l.filePath = q.value("filePath").toString();
            l.lineNumber = q.value("lineNumber").toInt();
            l.originalText = q.value("originalText").toString();
            l.mecabReading = q.value("mecabReading").toString();
            l.jyumanReading = q.value("jyumanReading").toString();
            l.voicevoxReading = q.value("voicevoxReading").toString();
            l.status = q.value("status").toInt();
            results.append(l);
        }
    } else {
        qWarning() << "fetchLinesByStatus failed:" << q.lastError().text();
    }

    return results;
}

bool ConfirmRequestDb::updateStatus(int id, int newStatus) {
    if (!ensureOpen()) return false;
    QSqlQuery q(db_);
    q.prepare("UPDATE UnconfirmedLines SET status = :status WHERE id = :id");
    q.bindValue(":status", newStatus);
    q.bindValue(":id", id);
    return q.exec();
}

#endif
