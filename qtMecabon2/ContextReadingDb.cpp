// ContextReadingDb.cpp
#include "ContextReadingDb.h"
#include <QSqlError>
#include <QSqlRecord>
#include <QDebug>
#include <limits>

ContextReadingDb::ContextReadingDb(const QString& dbPath)
    : dbPath_(dbPath),
      connectionName_(QString("context_reading_%1").arg(reinterpret_cast<quintptr>(this)))
{}

ContextReadingDb::~ContextReadingDb()
{
    if (opened_) {
        db_.close();
        opened_ = false;
    }
    if (QSqlDatabase::contains(connectionName_))
        QSqlDatabase::removeDatabase(connectionName_);
}

bool ContextReadingDb::isOpen() const { return opened_; }

bool ContextReadingDb::open()
{
    if (opened_) return true;

    if (QSqlDatabase::contains(connectionName_)) {
        db_ = QSqlDatabase::database(connectionName_);
    } else {
        db_ = QSqlDatabase::addDatabase("QSQLITE", connectionName_);
        db_.setDatabaseName(dbPath_);
    }

    if (!db_.open()) {
        qWarning() << "ContextReadingDb: failed to open:" << db_.lastError().text();
        return false;
    }
    opened_ = true;
    QSqlQuery q(db_);
    q.exec("PRAGMA foreign_keys = ON");
    // 実行時のこのDBは事実上read-only（アプリ側はlookup()しか呼ばない。書き込みは
    // Claudeが直接sqlite3経由で行う運用）。WALは書き込み高速化用の機構で、読み取り専用の
    // 使い方だと-wal/-shmファイルへの余分なタッチが増えるだけなのでOFFにする
    // （2026-08-17、HDDアクセス削減目的）
    q.exec("PRAGMA journal_mode = OFF");
    q.exec("PRAGMA cache_size = 2000");
    migrateSchema();
    loadCache();
    return true;
}

void ContextReadingDb::loadCache()
{
    cache_.clear();

    QSqlQuery q(db_);
    if (!q.exec("SELECT id, surface, reading, confidence FROM context_readings")) {
        qWarning() << "loadCache readings:" << q.lastError().text();
        return;
    }

    QVector<ContextReading> all;
    while (q.next()) {
        ContextReading cr;
        cr.id         = q.value(0).toLongLong();
        cr.surface    = q.value(1).toString();
        cr.reading    = q.value(2).toString();
        cr.confidence = q.value(3).toInt();
        all.append(cr);
    }

    QSqlQuery lq(db_);
    if (!lq.exec("SELECT reading_id, position, pos, surface, weight FROM context_links")) {
        qWarning() << "loadCache links:" << lq.lastError().text();
        return;
    }
    QHash<qint64, QVector<ContextLink>> linksByReadingId;
    while (lq.next()) {
        qint64 readingId = lq.value(0).toLongLong();
        ContextLink lk;
        lk.position = lq.value(1).toInt();
        lk.pos      = lq.value(2).toString();
        lk.surface  = lq.value(3).toString();
        QVariant weightV = lq.value(4);
        lk.hasWeight = !weightV.isNull();
        lk.weight    = weightV.isNull() ? 0 : weightV.toInt();
        linksByReadingId[readingId].append(lk);
    }

    for (ContextReading& cr : all) {
        cr.links = linksByReadingId.value(cr.id);
        cache_[cr.surface].append(cr);
    }

    cacheLoaded_ = true;
}

void ContextReadingDb::migrateSchema()
{
    // context_links.weight 列が無ければ追加（2026-08-08、負スコア=ペナルティリンク対応）
    QSqlQuery info(db_);
    if (!info.exec("PRAGMA table_info(context_links)")) return;
    bool hasWeight = false;
    while (info.next()) {
        if (info.value(1).toString() == QStringLiteral("weight")) { hasWeight = true; break; }
    }
    if (!hasWeight) {
        QSqlQuery alter(db_);
        alter.exec("ALTER TABLE context_links ADD COLUMN weight INTEGER");
        // テーブルがまだ存在しない場合はここで失敗するが無視してよい
        // （この後 createTables() が weight 列込みで新規作成する）
    }
}

bool ContextReadingDb::createTables()
{
    if (!open()) return false;

    QSqlQuery q(db_);

    if (!q.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS context_readings (
            id         INTEGER PRIMARY KEY AUTOINCREMENT,
            surface    TEXT NOT NULL,
            reading    TEXT NOT NULL,
            confidence INTEGER NOT NULL DEFAULT 1,
            updated_at TEXT NOT NULL DEFAULT (datetime('now','localtime')),
            UNIQUE (surface, reading)
        )
    )SQL")) {
        qWarning() << "createTables context_readings:" << q.lastError().text();
        return false;
    }

    if (!q.exec("CREATE INDEX IF NOT EXISTS idx_cr_surface ON context_readings(surface)")) {
        qWarning() << "createTables idx_cr_surface:" << q.lastError().text();
        return false;
    }

    if (!q.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS context_links (
            reading_id INTEGER NOT NULL
                REFERENCES context_readings(id) ON DELETE CASCADE,
            position   INTEGER NOT NULL,
            pos        TEXT,
            surface    TEXT,
            weight     INTEGER,
            PRIMARY KEY (reading_id, position)
        )
    )SQL")) {
        qWarning() << "createTables context_links:" << q.lastError().text();
        return false;
    }

    return true;
}

bool ContextReadingDb::insertOrUpdate(const ContextReading& entry)
{
    if (!open()) return false;
    if (entry.surface.isEmpty() || entry.reading.isEmpty()) return false;

    db_.transaction();

    // UNIQUE(surface, reading) に対して INSERT OR IGNORE → confidence++ or INSERT
    QSqlQuery q(db_);
    q.prepare(R"SQL(
        INSERT INTO context_readings (surface, reading, confidence)
        VALUES (?, ?, 1)
        ON CONFLICT(surface, reading)
        DO UPDATE SET confidence = confidence + 1,
                      updated_at = datetime('now','localtime')
    )SQL");
    q.addBindValue(entry.surface);
    q.addBindValue(entry.reading);
    if (!q.exec()) {
        qWarning() << "insertOrUpdate readings:" << q.lastError().text();
        db_.rollback();
        return false;
    }

    // id を取得
    qint64 id = 0;
    QSqlQuery idq(db_);
    idq.prepare("SELECT id FROM context_readings WHERE surface=? AND reading=?");
    idq.addBindValue(entry.surface);
    idq.addBindValue(entry.reading);
    if (!idq.exec() || !idq.next()) {
        db_.rollback();
        return false;
    }
    id = idq.value(0).toLongLong();

    // links: まず全削除して再登録
    QSqlQuery del(db_);
    del.prepare("DELETE FROM context_links WHERE reading_id=?");
    del.addBindValue(id);
    del.exec();

    for (const ContextLink& lk : entry.links) {
        // position==0 は「対象トークン自身の品詞」を表す特殊値として許可
        // ANY_FORWARD/ANY_BACKWARD も範囲チェックの対象外（特殊値として許可）
        if (lk.position != ContextReadingDb::ANY_FORWARD &&
            lk.position != ContextReadingDb::ANY_BACKWARD &&
            qAbs(lk.position) > LINK_MAX) continue;
        QSqlQuery ins(db_);
        ins.prepare(R"SQL(
            INSERT OR REPLACE INTO context_links (reading_id, position, pos, surface, weight)
            VALUES (?, ?, ?, ?, ?)
        )SQL");
        ins.addBindValue(id);
        ins.addBindValue(lk.position);
        ins.addBindValue(lk.pos.isEmpty()     ? QVariant() : lk.pos);
        ins.addBindValue(lk.surface.isEmpty() ? QVariant() : lk.surface);
        ins.addBindValue(lk.hasWeight ? QVariant(lk.weight) : QVariant());
        if (!ins.exec()) {
            qWarning() << "insertOrUpdate links:" << ins.lastError().text();
            db_.rollback();
            return false;
        }
    }

    db_.commit();
    loadCache();  // insertOrUpdate直後はキャッシュを再構築して整合性を保つ
    return true;
}

QString ContextReadingDb::lookup(const ContextQuery& query, bool* decided)
{
    if (decided) *decided = false;
    if (!open()) return QString();
    if (query.surface.isEmpty()) return QString();

    // 2026-08-17: SQL直叩きをやめ、起動時にオンメモリ化したcache_を参照する
    // （HDDアクセス削減目的。DBが小さい(数百行)ためメモリ化のコストは無視できる）
    const QVector<ContextReading> candidates = cache_.value(query.surface);

    if (candidates.isEmpty()) return QString();

    // 各候補のリンクをスコアリング
    // bestScoreの初期値はINT_MIN（負のweight＝ペナルティリンクにより候補全員が
    // マイナススコアになるケースでも正しく最大値を追跡できるようにするため）
    int    bestScore      = std::numeric_limits<int>::min();
    int    bestConfidence = 0;
    QString bestReading;
    bool   originalIsCandidate = false;
    int    originalScore = std::numeric_limits<int>::min();
    int defaultConfidence = std::numeric_limits<int>::min();
    int secondConfidence = std::numeric_limits<int>::min();
    QString defaultReading;
    QHash<QString, int> scores;
    for (const ContextReading& cand : candidates) {
        if (cand.confidence > defaultConfidence) {
            secondConfidence = defaultConfidence;
            defaultConfidence = cand.confidence;
            defaultReading = cand.reading;
        } else if (cand.confidence > secondConfidence) {
            secondConfidence = cand.confidence;
        }
    }
    // Generated DBs store confirmed sample counts in confidence. A unique
    // maximum is the default; minority readings require a positive link hit.
    // 候補が1件だけの場合もconfidence>1でなければ無条件補正にしない。
    const bool hasGeneratedDefault = defaultConfidence > 1
        && (candidates.size() == 1 || defaultConfidence > secondConfidence);

    for (const ContextReading& cand : candidates) {
        int score = 0;
        int linkCount = 0;
        for (const ContextLink& lk : cand.links) {
            ++linkCount;
            int     pos     = lk.position;
            QString lkPos   = lk.pos;
            QString lkSurf  = lk.surface;
            bool    hasWeight   = lk.hasWeight;
            int     customWeight = lk.weight;
            int     surfaceScore = hasWeight ? customWeight : 4;
            int     posScore     = hasWeight ? customWeight : 2;

            // ANY_FORWARD/ANY_BACKWARD: 特定の1トークン位置ではなく、
            // 前後±LINK_MAX範囲内のどこかにヒットすればよい（位置非依存マッチ）
            if (pos == ContextReadingDb::ANY_FORWARD || pos == ContextReadingDb::ANY_BACKWARD) {
                const QVector<QString>& surfList = (pos == ContextReadingDb::ANY_FORWARD)
                    ? query.nextSurface : query.prevSurface;
                const QVector<QString>& posList = (pos == ContextReadingDb::ANY_FORWARD)
                    ? query.nextPos : query.prevPos;

                bool anySurfaceHit = false;
                if (!lkSurf.isEmpty()) {
                    static const QString endsPrefix = QStringLiteral("@ENDS:");
                    for (const QString& actualSurf : surfList) {
                        if (actualSurf.isEmpty()) continue;
                        for (const QString& c : lkSurf.split(',', Qt::SkipEmptyParts)) {
                            if (c == actualSurf) { anySurfaceHit = true; break; }
                            if (c.startsWith(endsPrefix) && c.endsWith(QLatin1Char('@'))) {
                                QString suffix = c.mid(endsPrefix.size(), c.size() - endsPrefix.size() - 1);
                                if (!suffix.isEmpty() && actualSurf.endsWith(suffix)) { anySurfaceHit = true; break; }
                            }
                        }
                        if (anySurfaceHit) break;
                    }
                }
                if (anySurfaceHit) {
                    score += surfaceScore;
                } else if (!lkPos.isEmpty()) {
                    for (const QString& actualPos : posList) {
                        if (actualPos.isEmpty()) continue;
                        if (lkPos.split(',', Qt::SkipEmptyParts).contains(actualPos)) { score += posScore; break; }
                    }
                }
                continue;
            }

            // 対応する実文脈を取得
            QString actualPos;
            QString actualSurf;
            if (pos == 0) {
                // 対象トークン自身の品詞（MeCab辞書側で既に文脈込みで確定している場合の照合用）
                actualPos = query.pos;
            } else if (pos < 0) {
                int idx = (-pos) - 1;  // -1→0, -2→1, ...
                if (idx >= 0 && idx < query.prevPos.size())     actualPos  = query.prevPos[idx];
                if (idx >= 0 && idx < query.prevSurface.size()) actualSurf = query.prevSurface[idx];
            } else {
                int idx = pos - 1;     // +1→0, +2→1, ...
                if (idx >= 0 && idx < query.nextPos.size())     actualPos  = query.nextPos[idx];
                if (idx >= 0 && idx < query.nextSurface.size()) actualSurf = query.nextSurface[idx];
            }

            // surface一致は pos一致の2倍のスコア
            // surface/pos はカンマ区切りで複数値を列挙可能（ORマッチ用）
            // surface側は完全一致に加え "@ENDS:サフィックス@" 形式で語尾一致も指定可能。
            // （KanaConverterが数字＋助数詞をカナ化した結果、次トークンが「センキュウヒャク
            //   ヨンジュウネン」のような任意のカナ列になり、posidも汎用の名詞一般(38)に
            //   潰れてしまうケースを拾うため。例：暦(レキ)の直後が「〜ネン」で終わる場合等）
            bool surfaceHit = false;
            if (!lkSurf.isEmpty() && !actualSurf.isEmpty()) {
                static const QString endsPrefix = QStringLiteral("@ENDS:");
                for (const QString& cand : lkSurf.split(',', Qt::SkipEmptyParts)) {
                    if (cand == actualSurf) { surfaceHit = true; break; }
                    if (cand.startsWith(endsPrefix) && cand.endsWith(QLatin1Char('@'))) {
                        QString suffix = cand.mid(endsPrefix.size(), cand.size() - endsPrefix.size() - 1);
                        if (!suffix.isEmpty() && actualSurf.endsWith(suffix)) { surfaceHit = true; break; }
                    }
                }
            }
            if (surfaceHit) score += surfaceScore;
            else if (!lkPos.isEmpty() && !actualPos.isEmpty() &&
                     lkPos.split(',', Qt::SkipEmptyParts).contains(actualPos)) score += posScore;
            // マッチしなかったリンクは無視（減点なし）。ペナルティを掛けたい場合は
            // 明示的にweightへ負の値を設定したリンクを一致条件として登録すること。
        }

        // リンクなしエントリはスコア0（候補が複数でもフォールバックとして使える）
        //
        // 2026-08-08 注記: 一時的に「スコア・confidence完全同点なら空文字列を返し
        // MeCab既定にフォールバックする」変更を試したが、実データで検証したところ
        // 「大(id101オオ/id102ダイ)」「炎(id8ホノオ/id12エン)」等、複数の既存エントリが
        // 「リンクなし・低いid＝意図的なデフォルト読み」という設計を（暗黙にではあるが）
        // 前提にしており、その変更は動いていたケースを壊すだけで方/間/様等の真の
        // タイ問題は直らないことが判明したため撤回した。タイブレークはid順（＝SQLの
        // 返却順、実質的に先に登録した候補が勝つ）のまま維持する。
        // 真の解決には、上のweight列（負の値でのペナルティリンク）を使って
        // 個別の誤爆パターンをピンポイントで抑制する方が筋が良い。
        if (score > bestScore || (score == bestScore && cand.confidence > bestConfidence)) {
            bestScore      = score;
            bestConfidence = cand.confidence;
            bestReading    = cand.reading;
        }
        if (!query.originalReading.isEmpty() && cand.reading == query.originalReading) {
            originalIsCandidate = true;
            originalScore = score;
        }
        scores.insert(cand.reading, score);
    }

    if (hasGeneratedDefault) {
        QString selected = defaultReading;
        int selectedMinorityScore = 0;
        const int defaultScore = scores.value(defaultReading, 0);
        for (const ContextReading& cand : candidates) {
            if (cand.reading == defaultReading) continue;
            const int score = scores.value(cand.reading, 0);
            if (score > selectedMinorityScore && score > defaultScore) {
                selectedMinorityScore = score;
                selected = cand.reading;
            }
        }
        if (decided) *decided = true;
        if (!query.originalReading.isEmpty() && selected == query.originalReading)
            return QString();
        return selected;
    }

    // 文脈リンクが何も決めていない、またはMeCab元読みも最高スコアに並んでいる場合は
    // confidence/登録順だけで別読みに上書きしない。例: 名詞「臭い/ニオイ」をリンク
    // 不一致時に高confidenceの形容詞「クサイ」へ変えてしまう逆補正を防ぐ。
    if (bestScore <= 0 && !hasGeneratedDefault)
        return QString();
    if (originalIsCandidate && originalScore == bestScore) {
        if (decided) *decided = true;
        return QString();
    }

    // 同じ読みを返しても後段の結果は変わらず、DB補正ログだけが増えるため抑制する。
    if (!query.originalReading.isEmpty() && bestReading == query.originalReading) {
        if (decided) *decided = true;
        return QString();
    }

    if (decided) *decided = true;
    return bestReading;
}

QVector<ContextReading> ContextReadingDb::getAll()
{
    QVector<ContextReading> results;
    if (!open()) return results;

    QSqlQuery q(db_);
    if (!q.exec("SELECT id, surface, reading, confidence FROM context_readings ORDER BY surface"))
        return results;

    while (q.next()) {
        ContextReading cr;
        cr.id         = q.value(0).toLongLong();
        cr.surface    = q.value(1).toString();
        cr.reading    = q.value(2).toString();
        cr.confidence = q.value(3).toInt();

        QSqlQuery lq(db_);
        lq.prepare("SELECT position, pos, surface, weight FROM context_links WHERE reading_id=? ORDER BY position");
        lq.addBindValue(cr.id);
        if (lq.exec()) {
            while (lq.next()) {
                ContextLink lk;
                lk.position = lq.value(0).toInt();
                lk.pos      = lq.value(1).toString();
                lk.surface  = lq.value(2).toString();
                QVariant weightV = lq.value(3);
                lk.hasWeight = !weightV.isNull();
                lk.weight    = weightV.isNull() ? 0 : weightV.toInt();
                cr.links.append(lk);
            }
        }
        results.append(cr);
    }
    return results;
}

bool ContextReadingDb::remove(qint64 id)
{
    if (!open()) return false;
    QSqlQuery q(db_);
    q.prepare("DELETE FROM context_readings WHERE id=?");
    q.addBindValue(id);
    return q.exec();
}
