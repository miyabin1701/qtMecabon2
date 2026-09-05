/*
CREATE TABLE UnprocessedSentences (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    sentence TEXT NOT NULL,        -- 原文
    timestamp DATETIME DEFAULT CURRENT_TIMESTAMP
);

CREATE TABLE KnownKanjiWords (
    word TEXT PRIMARY KEY,         -- 漢字交じり語彙
    reading TEXT NOT NULL,         -- 確定読み
    source TEXT,                   -- mecab / jyumanpp など
    updated DATETIME DEFAULT CURRENT_TIMESTAMP
);

CREATE VIRTUAL TABLE UnprocessedSentencesFTS
USING fts5(sentence, content='UnprocessedSentences', content_rowid='id');

#include <QtSql>
#include <QString>

class CorpusDB {
public:
    CorpusDB(const QString &dbPath) {
        db = QSqlDatabase::addDatabase("QSQLITE");
        db.setDatabaseName(dbPath);
        if(!db.open()) {
            qFatal("Failed to open DB");
        }
        initializeTables();
    }

    ~CorpusDB() { db.close(); }

    // 未処理文章の登録
    void addUnprocessedSentence(const QString &sentence) {
        QSqlQuery query(db);
        query.prepare("INSERT INTO UnprocessedSentences(sentence) VALUES(?)");
        query.addBindValue(sentence);
        query.exec();
    }

    // 未処理文章の取得（FIFO）
    QString getNextUnprocessedSentence() {
        QSqlQuery query(db);
        query.exec("SELECT id, sentence FROM UnprocessedSentences ORDER BY id LIMIT 1");
        if(query.next()) {
            currentId = query.value(0).toInt();
            return query.value(1).toString();
        }
        return QString();
    }

    // 未処理文章を削除（出力済み）
    void removeCurrentUnprocessedSentence() {
        QSqlQuery query(db);
        query.prepare("DELETE FROM UnprocessedSentences WHERE id=?");
        query.addBindValue(currentId);
        query.exec();
    }

    // 漢字交じり語彙の読み登録
    void addKnownWord(const QString &word, const QString &reading, const QString &source="mecab") {
        QSqlQuery query(db);
        query.prepare("INSERT OR REPLACE INTO KnownKanjiWords(word, reading, source) VALUES(?, ?, ?)");
        query.addBindValue(word);
        query.addBindValue(reading);
        query.addBindValue(source);
        query.exec();
    }

    // 漢字交じり語彙の読み検索
    QString lookupWord(const QString &word) {
        QSqlQuery query(db);
        query.prepare("SELECT reading FROM KnownKanjiWords WHERE word=?");
        query.addBindValue(word);
        if(query.exec() && query.next()) {
            return query.value(0).toString();
        }
        return QString(); // 未登録
    }

private:
    QSqlDatabase db;
    int currentId = -1;

    void initializeTables() {
        QSqlQuery query(db);
        query.exec("CREATE TABLE IF NOT EXISTS UnprocessedSentences (id INTEGER PRIMARY KEY AUTOINCREMENT, sentence TEXT NOT NULL, timestamp DATETIME DEFAULT CURRENT_TIMESTAMP)");
        query.exec("CREATE TABLE IF NOT EXISTS KnownKanjiWords (word TEXT PRIMARY KEY, reading TEXT NOT NULL, source TEXT, updated DATETIME DEFAULT CURRENT_TIMESTAMP)");
    }
};

-- 読み補正用テーブル
CREATE TABLE IF NOT EXISTS ReadingDB (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    kanji       TEXT NOT NULL,       -- 漢字文字列（キー）
    reading     TEXT NOT NULL,       -- 確定した読み（VoiceVox補正済み）
    source      TEXT NOT NULL,       -- 解析元 ("mecab" / "jumanpp" / "mixed")
    split_info  TEXT,                -- 形態素区切り情報（JSON文字列など）
    last_seen   DATETIME DEFAULT CURRENT_TIMESTAMP
);

-- 漢字文字列検索用の高速 FTS5
CREATE VIRTUAL TABLE IF NOT EXISTS ReadingDB_FTS
USING fts5(kanji, reading, content='ReadingDB', content_rowid='id');

*/


// VocabDb.cpp
#include "VocabDb.h"
#include "profilemanager.h"
#include <QDateTime>

VocabDb::VocabDb(const QString &dbPath)
    : dbPath_(dbPath)
{
    db_ = QSqlDatabase::addDatabase("QSQLITE", QUuid::createUuid().toString());
    db_.setDatabaseName(dbPath_);
	open();
}

VocabDb::~VocabDb() {
    if (db_.isOpen()) close();
}

bool VocabDb::open() {
    if (db_.isOpen()) return true;
    if (!db_.open()) {
        qDebug() << "Failed to open DB:" << db_.lastError().text();
        return false;
    }
//	qDebug() << "Opened DB at:" << db_.databaseName();
//	qDebug() << QSqlDatabase::drivers();	// → "QSQLITE" 含まれてるか確認

    return initTables();					// 初期テーブル作成
}

void VocabDb::close() {
    if(db_.isOpen()) db_.close();
}

bool VocabDb::initTables() {
    QSqlQuery query(db_);
    if (!query.exec(R"(
        CREATE TABLE IF NOT EXISTS UnconfirmedLines (
            id             INTEGER PRIMARY KEY AUTOINCREMENT,
            filePath       TEXT NOT NULL,
            lineNumber     INTEGER NOT NULL,
            originalText   TEXT NOT NULL,
            readings       TEXT,
            isCorpusOutput INTEGER DEFAULT 0,
            createdAt      INTEGER
        )
    )")) return false;
    return query.exec(R"(CREATE TABLE IF NOT EXISTS vocabulary (
        kanji        TEXT PRIMARY KEY,
        reading      TEXT NOT NULL,
        source       TEXT DEFAULT 'manual',
        split_info   TEXT,
        mecab_pos    INTEGER,
        prev_pos     INTEGER,
        prev_reading TEXT,
        next_pos     INTEGER,   -- 追加
        next_reading TEXT,      -- 追加
        example      TEXT,
        ref_count    INTEGER DEFAULT 0,
        last_used_at DATETIME,
        created_at   DATETIME DEFAULT CURRENT_TIMESTAMP,
        updated_at   DATETIME DEFAULT CURRENT_TIMESTAMP
        )
    )");
}

bool VocabDb::insertUnconfirmedLine(const QString &filePath, int lineNumber,
                                    const QString &originalText,
                                    const QString &mecabReading,
                                    const QString &jyumanReading,
                                    const QString &voicevoxReading,
                                    const QString &claudeReading)  // 追加
{
    // 関数内でJSON変換
    QJsonObject readings;
    if (!mecabReading.isEmpty())   readings["mecab"]    = mecabReading;
    if (!jyumanReading.isEmpty())  readings["juman"]    = jyumanReading;
    if (!voicevoxReading.isEmpty()) readings["voicevox"] = voicevoxReading;
    if (!claudeReading.isEmpty())  readings["claude"]   = claudeReading;

    const QString readingsJson = QString::fromUtf8(
        QJsonDocument(readings).toJson(QJsonDocument::Compact));

    QSqlQuery query(db_);
    query.prepare(R"(
        INSERT INTO UnconfirmedLines
        (filePath, lineNumber, originalText, readings, createdAt)
        VALUES (:filePath, :lineNumber, :originalText, :readings, :createdAt)
    )");
    query.bindValue(":filePath", filePath);
    query.bindValue(":lineNumber", lineNumber);
    query.bindValue(":originalText", originalText);
    query.bindValue(":readings", readingsJson);
    query.bindValue(":createdAt", QDateTime::currentSecsSinceEpoch());
    return query.exec();
}

QVector<UnconfirmedLine> VocabDb::fetchUnconfirmedLines(int maxCount, int offset) {
    QVector<UnconfirmedLine> lines;
    QSqlQuery query(db_);
qDebug() << "[DB path being read]" << db_.databaseName();
#if 1
	query.prepare(R"(
		SELECT * FROM UnconfirmedLines
		ORDER BY id ASC
		LIMIT :maxCount OFFSET :offset
	)");
#else
	query.prepare(R"(
        SELECT * FROM UnconfirmedLines
        WHERE isCorpusOutput = 0
        ORDER BY id ASC
        LIMIT :maxCount OFFSET :offset
    )");
#endif
    query.bindValue(":maxCount", maxCount);
    query.bindValue(":offset", offset);
//    if (query.exec()) {
if (!query.exec()) {
    qWarning() << "fetchUnconfirmedLines failed:" << query.lastError().text();
}
else
{

		while (query.next()) {
            UnconfirmedLine l;
            l.id = query.value("id").toInt();
            l.filePath = query.value("filePath").toString();
            l.lineNumber = query.value("lineNumber").toInt();
            l.originalText = query.value("originalText").toString();
            l.readings = QJsonDocument::fromJson(
                query.value("readings").toString().toUtf8()).object();
            l.isCorpusOutput = query.value("isCorpusOutput").toInt() != 0;
            lines.append(l);
        }
    }
    return lines;
}

bool VocabDb::markAsCorpusOutput(int id) {
    QSqlQuery query(db_);
    query.prepare(R"(
        UPDATE UnconfirmedLines
        SET isCorpusOutput = 1
        WHERE id = :id
    )");
    query.bindValue(":id", id);
    return query.exec();
}

bool VocabDb::deleteLine(int id) {
    QSqlQuery query(db_);
    query.prepare(R"(
        DELETE FROM UnconfirmedLines
        WHERE id = :id
    )");
    query.bindValue(":id", id);
    return query.exec();
}


// JSON 文字列（'["形","態","素"]'）→ QStringList
QStringList VocabDb::parseSplitInfo(const QString& raw) {
    if (raw.isEmpty())
        return {};

    // まず JSON として試す
    QJsonParseError err{};
    auto doc = QJsonDocument::fromJson(raw.toUtf8(), &err);
    if (err.error == QJsonParseError::NoError && doc.isArray()) {
        QStringList out;
        for (const auto& v : doc.array()) out << v.toString();
        return out;
    }

    // JSON でなければ、スペース区切りで妥協
    return raw.split(QLatin1Char(' '), Qt::SkipEmptyParts);
}


// 既存互換：kanji のみを返す
QStringList VocabDb::searchVocabulary(const QString& keyword) const {
    QStringList results;
    if (!db_.isOpen()) {
        qWarning() << "VocabDb: database not open";
        return results;
    }

    // 部分一致。SQLite の LIKE は日本語は大小の概念が薄いのでそのままでOK
    QSqlQuery q(db_);
    q.prepare(R"(
        SELECT DISTINCT kanji
        FROM vocabulary
        WHERE kanji LIKE :kw
        ORDER BY LENGTH(kanji) ASC, kanji ASC
        LIMIT 500
    )");
    q.bindValue(":kw", "%" + keyword + "%");

    if (!q.exec()) {
        qWarning() << "searchVocabulary failed:" << q.lastError().text();
        return results;
    }

    while (q.next())
        results << q.value(0).toString();

    return results;
}


// 詳細版：VocabEntry 一式を返す
QList<VocabEntry> VocabDb::searchEntries(const QString& keyword, int limit) const {
    QList<VocabEntry> out;
    if (!db_.isOpen()) {
        qWarning() << "VocabDb: database not open";
        return out;
    }

    QSqlQuery q(db_);
    q.prepare(R"(
        SELECT kanji, reading, source, split_info
        FROM vocabulary
        WHERE kanji LIKE :kw
        ORDER BY LENGTH(kanji) ASC, kanji ASC
        LIMIT :lim
    )");
    q.bindValue(":kw", "%" + keyword + "%");
    q.bindValue(":lim", limit);

    if (!q.exec()) {
        qWarning() << "searchEntries failed:" << q.lastError().text();
        return out;
    }

    while (q.next()) {
        VocabEntry e;
        e.kanji    = q.value(0).toString();
        e.reading  = q.value(1).toString();
        e.source   = q.value(2).toString();
        e.splitInfo= parseSplitInfo(q.value(3).toString());
        out.push_back(std::move(e));
    }
    return out;
}


// 完全一致を 1 件取得
bool VocabDb::getEntryExact(const QString& kanji, VocabEntry& out) const {
    if (!db_.isOpen()) {
        qWarning() << "VocabDb: database not open";
        return false;
    }

    QSqlQuery q(db_);
    q.prepare(R"(
        SELECT kanji, reading, source, split_info
        FROM vocabulary
        WHERE kanji = :k
        LIMIT 1
    )");
    q.bindValue(":k", kanji);

    if (!q.exec()) {
        qWarning() << "getEntryExact failed:" << q.lastError().text();
        return false;
    }
    if (!q.next())
        return false;

    out.kanji     = q.value(0).toString();
    out.reading   = q.value(1).toString();
    out.source    = q.value(2).toString();
    out.splitInfo = parseSplitInfo(q.value(3).toString());
    return true;
}


//#include <QSqlQuery>
//#include <QSqlError>
//#include <QJsonArray>
//#include <QJsonDocument>
//#include <QDebug>


static inline QString norm(const QString& s) {
    // 空白除去など軽い正規化（必要に応じて拡張）
    return s.trimmed();
}

QString VocabDb::toJsonArray(const QStringList& list) {
    if (list.isEmpty()) return {};
    QJsonArray arr = QJsonArray::fromStringList(list);
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}


bool VocabDb::registerReading(const QString& kanji,
                              const QString& reading,
                              const QString& source,
                              const QStringList& splitInfo) const
{
    if (!db_.isOpen()) { qWarning() << "VocabDb: DB not open"; return false; }

    const QString k = norm(kanji);
    const QString r = norm(reading);
    const QString s = source.trimmed().isEmpty() ? "manual" : source.trimmed();
    const QString splitJson = toJsonArray(splitInfo);

    QSqlQuery q(db_);
    q.prepare(R"(
        INSERT INTO vocabulary (kanji, reading, source, split_info, created_at, updated_at)
        VALUES (:k, :r, :s, :sp, CURRENT_TIMESTAMP, CURRENT_TIMESTAMP)
        ON CONFLICT(kanji) DO UPDATE SET
            reading    = excluded.reading,
            source     = excluded.source,
            split_info = excluded.split_info,
            updated_at = CURRENT_TIMESTAMP
    )");
    q.bindValue(":k", k);
    q.bindValue(":r", r);
    q.bindValue(":s", s);
    q.bindValue(":sp", splitJson);

    if (!q.exec()) {
        qWarning() << "registerReading failed:" << q.lastError().text();
        return false;
    }
    return true;
}


bool VocabDb::registerIfAgreement(const QString& kanji,
                                  const QString& mecabReading,
                                  const QString& jumanReading,
                                  const QStringList& splitInfo) const
{
    const QString mr = norm(mecabReading);
    const QString jr = norm(jumanReading);

    if (mr.isEmpty() || jr.isEmpty()) return false;
    if (mr != jr) return false;

    // 一致 → mixed として登録（後で manual で自由に上書き可）
    return registerReading(kanji, mr, "mixed", splitInfo);
}


bool VocabDb::updateReading(const QString& kanji,
                            const QString& newReading,
                            const QString& source,
                            const QStringList& splitInfo) const
{
    // GUI からの修正用：常に上書き（source 既定 "manual"）
    return registerReading(kanji, newReading, source.isEmpty() ? "manual" : source, splitInfo);
}


#if 1
bool VocabDb::registerIfNotExists(
	const VocabEntry &entry,
	const unsigned short &mecabPos,
	const unsigned short &prevPos,
	const int lineNumber,
	const QString &prevReading,
	const QString &example
) {
    QSqlQuery query(db_);
    query.prepare(R"(
        INSERT OR IGNORE INTO vocabulary
        (kanji, reading, mecab_pos, prev_pos, prev_reading, example, source)
        VALUES (:kanji, :reading, :mecab_pos, :prev_pos, :prev_reading, :example, :source)
    )");

    query.bindValue(":kanji", entry.kanji);
    query.bindValue(":reading", entry.reading);
    query.bindValue(":mecab_pos", static_cast<int>(mecabPos));
    query.bindValue(":prev_pos", static_cast<int>(prevPos));
    query.bindValue(":prev_reading", prevReading);
    query.bindValue(":example", example);
    query.bindValue(":source", entry.source);

    bool success = query.exec();

	if (!success) {
		qWarning() << "[vocab insert failed]" << query.lastError().text();
	}
//    if (success || query.lastError().type() == QSqlError::NoError)
	{
        // UnconfirmedLine にも記録（必要であれば条件付きにしてもOK）
        QString filePath = ProfileManager::instance().GetCurrentFilePath();
        QString mecabReading = entry.reading;
        QString jyumanReading = "";              // 必要なら別途取得
        QString voicevoxReading = entry.reading; // 仮読み同一で記録（修正可）

        insertUnconfirmedLine(
            filePath,
            lineNumber,
            example,
            mecabReading,
            jyumanReading,
            voicevoxReading
        );
    }

    return success;
}


#else
bool VocabDb::registerIfNotExists(
        const VocabEntry &entry,
        const unsigned short &pos,
        const QString &example = QString(),
        const QString &prevKana = QString()
) {
    if (!db_.isOpen()) {
        qWarning() << "[DB] Not open!";
        return false;
    }

    QSqlQuery query(db_);

    // --- トランザクション開始 ---
    if (!db_.transaction()) {
        qWarning() << "[DB] Transaction start failed:" << db_.lastError();
        return false;
    }

    // --- readingsテーブルに語彙登録 ---
    query.prepare(R"(
        INSERT INTO readings(surface, reading, pos, status, source)
        VALUES(:surface, :reading, :pos, 0, :source)
        ON CONFLICT(surface, reading) DO NOTHING;
    )");
    query.bindValue(":surface", entry.kanji);
    query.bindValue(":reading", entry.reading);
    query.bindValue(":pos", pos);
    query.bindValue(":source", entry.source.isEmpty() ? "auto" : entry.source);

    if (!query.exec()) {
        qWarning() << "[DB] Insert readings failed:" << query.lastError();
        db_.rollback();
        return false;
    }

    // --- 語彙ID取得 ---
    query.prepare(R"(
        SELECT id FROM readings
        WHERE surface = :surface AND reading = :reading
    )");
    query.bindValue(":surface", entry.kanji);
    query.bindValue(":reading", entry.reading);

    if (!query.exec() || !query.next()) {
        qWarning() << "[DB] Failed to get reading_id:" << query.lastError();
        db_.rollback();
        return false;
    }
    int readingId = query.value(0).toInt();

    // --- 文例追加（あれば） ---
    if (!example.isEmpty()) {
        QString exampleWithContext = prevKana.isEmpty()
            ? example
            : prevKana + " " + example;

        query.prepare(R"(
            INSERT INTO examples(reading_id, example, prev_kana)
            VALUES(:reading_id, :example, :prev_kana)
            ON CONFLICT(reading_id, example) DO NOTHING;
        )");
        query.bindValue(":reading_id", readingId);
        query.bindValue(":example", exampleWithContext);
        query.bindValue(":prev_kana", prevKana);

        if (!query.exec()) {
            qWarning() << "[DB] Insert examples failed:" << query.lastError();
            db_.rollback();
            return false;
        }

        // --- 文例数の上限管理 ---
        const int MAX_EXAMPLES = 5;
        query.prepare(R"(
            DELETE FROM examples
            WHERE id IN (
                SELECT id FROM examples
                WHERE reading_id = :reading_id
                ORDER BY created_at ASC
                LIMIT (
                    SELECT COUNT(*) - :max FROM examples
                    WHERE reading_id = :reading_id
                )
            )
        )");
        query.bindValue(":reading_id", readingId);
        query.bindValue(":max", MAX_EXAMPLES);

        if (!query.exec()) {
            qWarning() << "[DB] Delete old examples failed:" << query.lastError();
            db_.rollback();
            return false;
        }
    }

    // --- コミット ---
    if (!db_.commit()) {
        qWarning() << "[DB] Commit failed:" << db_.lastError();
        db_.rollback();
        return false;
    }

    return true;
}
#endif

#if 1
bool VocabDb::registerFromUnconfirmed(
    const UnconfirmedLine &line,
    const unsigned short &mecabPos,
    const unsigned short &prevPos,
    const QString &prevReading,
    const QString &example
) {
    VocabEntry entry;
    entry.kanji = line.originalText;
    entry.reading = line.readings["mecab"].toString();  // MeCabとJuman++一致前提
    entry.source = "auto";
    return registerIfNotExists(
		entry,
		mecabPos,
		prevPos,
		line.lineNumber,
		prevReading,
		example );
}

#else
bool VocabDb::registerFromUnconfirmed(
    const UnconfirmedLine &line,
    const QString &mecabPos,
    const QString &example,
    const QString &prevKana
) {
    VocabEntry entry;
    entry.kanji = line.originalText;
    entry.reading = line.mecabReading;  // MeCabとJuman++一致前提
    entry.source = "auto";
    return registerIfNotExists(entry, mecabPos, example, prevKana);
#endif


#if 0
#include "VocabDb.h"
#include <QSqlError>
#include <QDebug>

VocabDb::VocabDb(const QString& dbPath)
    : dbPath_(dbPath)
{
    db_ = QSqlDatabase::addDatabase("QSQLITE", "VocabDbConnection");
    db_.setDatabaseName(dbPath_);
}

VocabDb::~VocabDb()
{
    close();
}

bool VocabDb::open()
{
    if (!db_.open()) {
        qDebug() << "Failed to open DB:" << db_.lastError().text();
        return false;
    }
    return initDb();
}

void VocabDb::close()
{
    if (db_.isOpen())
        db_.close();
    QSqlDatabase::removeDatabase("VocabDbConnection");
}

bool VocabDb::initDb()
{
    QSqlQuery query(db_);
    QString sql = R"(
        CREATE TABLE IF NOT EXISTS vocab (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            originalText TEXT NOT NULL,
            kanaText TEXT NOT NULL,
            fileName TEXT,
            lineNumber INTEGER,
            startCol INTEGER,
            charCount INTEGER,
            source TEXT,
            timestamp INTEGER
        );
    )";
    if (!query.exec(sql)) {
        qDebug() << "Failed to create table:" << query.lastError().text();
        return false;
    }
    return true;
}

bool VocabDb::addEntry(const VocabEntry& entry)
{
    // 同じ原文+開始位置+文字数で重複チェック
    QSqlQuery check(db_);
    check.prepare("SELECT COUNT(*) FROM vocab WHERE originalText=? AND startCol=? AND charCount=?");
    check.addBindValue(entry.originalText);
    check.addBindValue(entry.startCol);
    check.addBindValue(entry.charCount);
    if (!check.exec()) return false;
    if (check.next() && check.value(0).toInt() > 0) return true; // 既存なら追加しない

    QSqlQuery query(db_);
    query.prepare(R"(
        INSERT INTO vocab 
        (originalText, kanaText, fileName, lineNumber, startCol, charCount, source, timestamp)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?)
    )");
    query.addBindValue(entry.originalText);
    query.addBindValue(entry.kanaText);
    query.addBindValue(entry.fileName);
    query.addBindValue(entry.lineNumber);
    query.addBindValue(entry.startCol);
    query.addBindValue(entry.charCount);
    query.addBindValue(entry.source);
    query.addBindValue(QDateTime::currentSecsSinceEpoch());

    if (!query.exec()) {
        qDebug() << "Failed to insert entry:" << query.lastError().text();
        return false;
    }
    return true;
}

QVector<VocabEntry> VocabDb::getOldestEntries(int maxCount)
{
    QVector<VocabEntry> results;
    QSqlQuery query(db_);
    query.prepare("SELECT * FROM vocab ORDER BY timestamp ASC LIMIT ?");
    query.addBindValue(maxCount);
    if (!query.exec()) return results;

    while (query.next()) {
        VocabEntry e;
        e.id = query.value("id").toLongLong();
        e.originalText = query.value("originalText").toString();
        e.kanaText = query.value("kanaText").toString();
        e.fileName = query.value("fileName").toString();
        e.lineNumber = query.value("lineNumber").toInt();
        e.startCol = query.value("startCol").toInt();
        e.charCount = query.value("charCount").toInt();
        e.source = query.value("source").toString();
        e.timestamp = query.value("timestamp").toLongLong();
        results.append(e);
    }
    return results;
}

bool VocabDb::trimOldest(int maxCount)
{
    QSqlQuery query(db_);
    QString sql = R"(
        DELETE FROM vocab WHERE id IN (
            SELECT id FROM vocab ORDER BY timestamp ASC LIMIT (SELECT COUNT(*) - ? FROM vocab)
        )
    )";
    query.addBindValue(maxCount);
    return query.exec();
}

QVector<VocabEntry> VocabDb::getEntriesByPosition(const QString& fileName, int lineNumber)
{
    QVector<VocabEntry> results;
    QSqlQuery query(db_);
    query.prepare("SELECT * FROM vocab WHERE fileName=? AND lineNumber=? ORDER BY startCol ASC");
    query.addBindValue(fileName);
    query.addBindValue(lineNumber);
    if (!query.exec()) return results;

    while (query.next()) {
        VocabEntry e;
        e.id = query.value("id").toLongLong();
        e.originalText = query.value("originalText").toString();
        e.kanaText = query.value("kanaText").toString();
        e.fileName = query.value("fileName").toString();
        e.lineNumber = query.value("lineNumber").toInt();
        e.startCol = query.value("startCol").toInt();
        e.charCount = query.value("charCount").toInt();
        e.source = query.value("source").toString();
        e.timestamp = query.value("timestamp").toLongLong();
        results.append(e);
    }
    return results;
}


/*
#include "VocabDb.h"
#include <QSqlQuery>
#include <QSqlError>
#include <QDebug>
#include <QFile>


VocabDb::VocabDb(const QString &dbPath)
    : m_dbPath(dbPath)
{
}

bool VocabDb::initialize()
{
    bool newDb = !QFile::exists(m_dbPath); // DBファイルが無い場合
    m_db = QSqlDatabase::addDatabase("QSQLITE");
    m_db.setDatabaseName(m_dbPath);

    if (!m_db.open()) {
        qDebug() << "Failed to open DB:" << m_db.lastError().text();
        return false;
    }

    if (newDb) {
        return createTables();
    }

    return true;
}

QSqlDatabase& VocabDb::database()
{
    return m_db;
}

bool VocabDb::createTables()
{
    QSqlQuery query(m_db);

    // 語彙テーブル
    QString createTable = R"(
        CREATE TABLE IF NOT EXISTS vocab (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            source TEXT NOT NULL,
            reading TEXT NOT NULL,
            origin TEXT NOT NULL,
            timestamp DATETIME DEFAULT CURRENT_TIMESTAMP
        )
    )";

    if (!query.exec(createTable)) {
        qDebug() << "Table creation failed:" << query.lastError().text();
        return false;
    }

    // FTS5全文検索用テーブル
    QString createFts = R"(
        CREATE VIRTUAL TABLE IF NOT EXISTS vocab_fts
        USING fts5(source, reading, content='vocab', content_rowid='id')
    )";

    if (!query.exec(createFts)) {
        qDebug() << "FTS table creation failed:" << query.lastError().text();
        return false;
    }

    return true;
}


bool VocabDb::addVocabIfNotExists(const QString &source,
                                  const QString &reading,
                                  const QString &origin)
{
    if (!m_db.isOpen()) {
        qDebug() << "DB not open!";
        return false;
    }

    // すでに存在するかチェック
    QSqlQuery checkQuery(m_db);
    checkQuery.prepare("SELECT id FROM vocab WHERE source = ? AND origin = ?");
    checkQuery.addBindValue(source);
    checkQuery.addBindValue(origin);

    if (!checkQuery.exec()) {
        qDebug() << "Check query failed:" << checkQuery.lastError().text();
        return false;
    }

    if (checkQuery.next()) {
        // 既に登録済み
        return false;
    }

    // 新規登録
    QSqlQuery insertQuery(m_db);
    insertQuery.prepare("INSERT INTO vocab (source, reading, origin) VALUES (?, ?, ?)");
    insertQuery.addBindValue(source);
    insertQuery.addBindValue(reading);
    insertQuery.addBindValue(origin);

    if (!insertQuery.exec()) {
        qDebug() << "Insert failed:" << insertQuery.lastError().text();
        return false;
    }

    // FTS5 にも反映
    QSqlQuery ftsQuery(m_db);
    ftsQuery.prepare("INSERT INTO vocab_fts(rowid, source, reading) VALUES (?, ?, ?)");
    ftsQuery.addBindValue(insertQuery.lastInsertId());
    ftsQuery.addBindValue(source);
    ftsQuery.addBindValue(reading);

    if (!ftsQuery.exec()) {
        qDebug() << "FTS insert failed:" << ftsQuery.lastError().text();
        return false;
    }

    return true;
}


// 登録
void VocabDb::addSentence(const QString& text)
{
    QSqlQuery query(db_);
    query.prepare("INSERT INTO sentences(text, timestamp) VALUES(:text, :ts)");
    query.bindValue(":text", text);
    query.bindValue(":ts", QDateTime::currentSecsSinceEpoch());
    query.exec();
}

// FIFO取得
QString VocabDb::getOldestSentence()
{
    QSqlQuery query(db_);
    query.exec("SELECT text FROM sentences ORDER BY timestamp ASC LIMIT 1");
    if(query.next()) return query.value(0).toString();
    return QString();
}

// 削除（容量超過時）
void VocabDb::deleteOldest()
{
    QSqlQuery query(db_);
    query.exec("DELETE FROM sentences WHERE id IN (SELECT id FROM sentences ORDER BY timestamp ASC LIMIT 1)");
}

*/
/*
#include "VocabDb.h"

VocabDb::VocabDb(const QString &dbPath)
    : m_dbPath(dbPath) {}

VocabDb::~VocabDb() {
    close();
}

bool VocabDb::open() {
    if (QSqlDatabase::contains("VocabDbConnection"))
        m_db = QSqlDatabase::database("VocabDbConnection");
    else
        m_db = QSqlDatabase::addDatabase("QSQLITE", "VocabDbConnection");

    m_db.setDatabaseName(m_dbPath);
    if (!m_db.open()) {
        qWarning() << "Failed to open DB:" << m_db.lastError().text();
        return false;
    }

    return initTables();
}

void VocabDb::close() {
    if (m_db.isOpen()) m_db.close();
}

bool VocabDb::initTables() {
    QSqlQuery q(m_db);
    // メインテーブル
    if (!q.exec(R"(
        CREATE TABLE IF NOT EXISTS VocabDb (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            kanji TEXT NOT NULL,
            reading TEXT NOT NULL,
            source TEXT NOT NULL,
            split_info TEXT,
            last_seen DATETIME DEFAULT CURRENT_TIMESTAMP
        )
    )")) return false;

    // FTS5 仮想テーブル（部分一致検索用）
    if (!q.exec(R"(
        CREATE VIRTUAL TABLE IF NOT EXISTS VocabDb_FTS
        USING fts5(kanji, reading, content='VocabDb', content_rowid='id')
    )")) return false;

    return true;
}

bool VocabDb::getReading(const QString &kanji, QString &outReading) {
    QSqlQuery q(m_db);
    q.prepare("SELECT reading FROM VocabDb WHERE kanji = :k LIMIT 1");
    q.bindValue(":k", kanji);
    if (!q.exec()) return false;

    if (q.next()) {
        outReading = q.value(0).toString();
        return true;
    }
    return false;
}

bool VocabDb::insertIfNotExists(const VocabEntry &entry) {
    QString existing;
    if (getReading(entry.kanji, existing)) return false;

    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO VocabDb (kanji, reading, source, split_info)
        VALUES (:kanji, :reading, :source, :split_info)
    )");

    q.bindValue(":kanji", entry.kanji);
    q.bindValue(":reading", entry.reading);
    q.bindValue(":source", entry.source);

    // splitInfo を JSON 文字列で保存
    QJsonArray arr;
    for (const QString &s : entry.splitInfo) arr.append(s);
    q.bindValue(":split_info", QJsonDocument(arr).toJson(QJsonDocument::Compact));

    return q.exec();
}


/*
VocabDb db("vocab_corpus.db");
if (!db.open()) return;

VocabEntry entry;
entry.kanji = "風邪";
entry.reading = "カゼ";       // VoiceVox補正済み
entry.source = "mecab";
entry.splitInfo = {"風", "邪"};

db.insertIfNotExists(entry);

QString reading;
if (db.getReading("風邪", reading)) {
    qDebug() << "補正後の読み:" << reading;
}

*/
#endif
