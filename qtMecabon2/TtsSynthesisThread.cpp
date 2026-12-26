// TtsSynthesisThread.cpp
#include "TtsSynthesisThread.h"
#include "profilemanager.h"
#include "PlayState.h"
#include "Globals.h"
#include "profilemanager.h"
#include "SapiTtsEngine.h"
#include "VoiceVoxTtsEngine.h"
#include "TtsStallTrace.h"
#include "WebNovelFetchDialog.h"
#include "PipelineWaitTrace.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QDir>
#include <QMap>
#include <QSet>
#include <QUuid>
#include <QElapsedTimer>
#include <QThreadPool>

struct AutoCollectTargetMatch {
    QString target;
    int first = -1;
    int last = -1;
};

static AutoCollectTargetMatch findCompleteTokenSpan(const QStringList& tokens, const QString& target)
{
    AutoCollectTargetMatch result;
    result.target = target;
    if (target.isEmpty()) return result;
    // Learning is only valid when the registered homograph is one complete
    // MeCab token.  Do not treat a substring of a compound or a concatenation
    // of adjacent tokens as an occurrence of the target vocabulary.
    int matched = -1;
    for (int i = 0; i < tokens.size(); ++i) {
        if (tokens[i] != target) continue;
        if (matched >= 0) return result; // ambiguous repeated target in one sample
        matched = i;
    }
    result.first = matched;
    result.last = matched;
    return result;
}

// Only exact, unique MeCab-token matches are collection targets.  Registered
// compounds and component vocabulary no longer compete by longest match.
static QStringList selectLongestAutoCollectTargets(const QStringList& tokens,
                                                   const QStringList& registeredTargets)
{
    QStringList selected;
    QSet<QString> seen;
    for (const QString& target : registeredTargets) {
        if (!seen.contains(target) && findCompleteTokenSpan(tokens, target).first >= 0) {
            seen.insert(target);
            selected.append(target);
        }
    }
    return selected;
}

// 実際のBERT補正で読み込む配備済みheadを持つ表記は、BERT側で管理済みのため
// 誤読N-best用の自動収集FIFOには重複投入しない。BERT本体も起動中はheadを
// 再読込しないので、ここも初回に一覧を固定して同じライフサイクルに合わせる。
static bool hasDeployedBertHead(const QString& surface)
{
    static const QSet<QString> deployedSurfaces = [] {
        QSet<QString> result;
        const QDir dir(ProfileManager::bertModelDir());
        const QStringList heads = dir.entryList(QStringList() << QStringLiteral("head_*.bin"),
                                                QDir::Files, QDir::Name);
        for (const QString& fileName : heads) {
            result.insert(fileName.mid(5, fileName.size() - 5 - 4)); // head_<surface>.bin
        }
        return result;
    }();
    return deployedSurfaces.contains(surface);
}

static QString normalizedAutoCollectReading(QString reading)
{
    reading.remove(u' ');
    reading.remove(QChar(0x3000));
    reading.remove(u'\'');
    reading.remove(u'_');
    reading.remove(u'/');
    for (QChar& ch : reading) {
        const ushort code = ch.unicode();
        if (code >= 0x3041 && code <= 0x3096)
            ch = QChar(code + 0x60); // ひらがなをカタカナへ統一
    }
    return reading;
}

static QSet<QString> autoCollectContextWindow(const QStringList& tokens,
                                              const QString& target)
{
    QSet<QString> window;
    const AutoCollectTargetMatch span = findCompleteTokenSpan(tokens, target);
    if (span.first < 0) return window;
    const int first = qMax(0, span.first - 4);
    const int last = qMin(tokens.size() - 1, span.last + 4);
    for (int i = first; i <= last; ++i) {
        if (i < span.first || i > span.last)
            window.insert(tokens[i]);
    }
    return window;
}

static double autoCollectContextSimilarity(const QSet<QString>& a,
                                           const QSet<QString>& b)
{
    if (a.isEmpty() || b.isEmpty()) return 0.0;
    int intersection = 0;
    for (const QString& token : a) {
        if (b.contains(token)) ++intersection;
    }
    const int unionSize = a.size() + b.size() - intersection;
    return unionSize > 0 ? static_cast<double>(intersection) / unionSize : 0.0;
}

// 一度N-best学習DBへ登録された対象語彙の再出現を、後で人が正読/誤読確認する
// FIFOへ無通知で蓄積する。N-best生成は読み上げ中には行わない。
static void enqueueKnownMisreadOccurrence(const PlaybackHistoryEntry& current,
                                          const PlaybackHistoryEntry& previous,
                                          const QVector<bool>& dbCorrected)
{
    const QString dbPath = QDir(ProfileManager::misreadReportDir()).filePath(QStringLiteral("nbest_training.sqlite"));
    if (!QFileInfo::exists(dbPath)) return;
    const QString compact = current.originalText.simplified().remove(u' ');
    if (compact.isEmpty()) return;

    const QString connectionName = QStringLiteral("nbest_fifo_%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        db.setDatabaseName(dbPath);
        if (db.open()) {
            QSqlQuery q(db);
            q.exec(QStringLiteral(
                "CREATE TABLE IF NOT EXISTS pending_review ("
                "id INTEGER PRIMARY KEY, target_surface TEXT NOT NULL, previous_text TEXT, "
                "target_text TEXT NOT NULL, following_text TEXT, observed_reading TEXT, "
                "line_number INTEGER, chunk_id INTEGER, status TEXT NOT NULL DEFAULT 'pending', "
                "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, reviewed_at TEXT, "
                "UNIQUE(target_surface,target_text))"));
            q.exec(QStringLiteral(
                "CREATE TABLE IF NOT EXISTS auto_collection_vocabulary ("
                "surface TEXT PRIMARY KEY, readings TEXT NOT NULL, reading_count INTEGER NOT NULL, "
                "part_of_speech TEXT, source_files TEXT, enabled INTEGER NOT NULL DEFAULT 1, "
                "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)"));
            q.exec(QStringLiteral(
                "CREATE TABLE IF NOT EXISTS equivalent_readings ("
                "surface TEXT NOT NULL, reading TEXT NOT NULL, preferred INTEGER NOT NULL DEFAULT 0, "
                "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, PRIMARY KEY(surface,reading))"));

            // 自動収集DBは数十万行になる。対象語彙ごとの走査を毎発話で全表走査に
            // しないため、既存DBにも遅延作成できる索引を用意する。
            q.exec(QStringLiteral(
                "CREATE INDEX IF NOT EXISTS idx_imports_target_reading_id "
                "ON imports(target_surface,correct_reading,id DESC)"));
            q.exec(QStringLiteral(
                "CREATE INDEX IF NOT EXISTS idx_pending_target_status_id "
                "ON pending_review(target_surface,status,id DESC)"));
            q.exec(QStringLiteral(
                "CREATE INDEX IF NOT EXISTS idx_pending_status_id "
                "ON pending_review(status,id DESC)"));

            // 確認対象から除外した例も、将来のBERT学習・コーパス抽出と監査に使える
            // よう削除せず保持する。同一文の再出現は行を増やさず回数だけを加算する。
            QSet<QString> pendingReviewColumns;
            if (q.exec(QStringLiteral("PRAGMA table_info(pending_review)"))) {
                while (q.next()) pendingReviewColumns.insert(q.value(1).toString());
            }
            if (!pendingReviewColumns.contains(QStringLiteral("occurrence_count")))
                q.exec(QStringLiteral(
                    "ALTER TABLE pending_review ADD COLUMN occurrence_count INTEGER NOT NULL DEFAULT 1"));
            if (!pendingReviewColumns.contains(QStringLiteral("last_seen_at")))
                q.exec(QStringLiteral(
                    "ALTER TABLE pending_review ADD COLUMN last_seen_at TEXT"));
            if (!pendingReviewColumns.contains(QStringLiteral("resolution_source")))
                q.exec(QStringLiteral(
                    "ALTER TABLE pending_review ADD COLUMN resolution_source TEXT"));

            // Older executables may already have queued an occurrence before the equivalent
            // reading was registered.  Resolve those rows without deleting their audit trail.
            q.exec(QStringLiteral(
                "UPDATE pending_review SET status='equivalent_reading',reviewed_at=CURRENT_TIMESTAMP "
                "WHERE status='pending' AND EXISTS (SELECT 1 FROM equivalent_readings e "
                "WHERE e.surface=pending_review.target_surface "
                "AND e.reading=pending_review.observed_reading)"));

            // 今回の物理的な直前チャンクに属する自動収集例だけへ、後文を補完する。
            // 以前は「following_textが空の最新1件」を無条件更新していたため、対象語彙が
            // 何文も出ない区間を越えて、離れた文章同士が連結されていた。
            q.prepare(QStringLiteral(
                "UPDATE pending_review SET following_text=? "
                "WHERE status='pending' AND (following_text IS NULL OR following_text='') "
                "AND chunk_id=? AND target_text=?"));
            q.addBindValue(current.originalText);
            q.addBindValue(static_cast<qulonglong>(previous.chunkId));
            q.addBindValue(previous.originalText);
            q.exec();

            const QStringList surfaces = current.originalText.split(u' ', Qt::SkipEmptyParts);
            QStringList registeredTargets;
            // The collection catalogue is authoritative.  Past imports must
            // not silently turn an ordinary/compound component into a target.
            // Also require at least two distinct normalized readings.
            if (q.exec(QStringLiteral(
                    "SELECT surface,readings FROM auto_collection_vocabulary "
                    "WHERE enabled<>0 AND surface<>'' AND reading_count>=2"))) {
                while (q.next()) {
                    const QString target = q.value(0).toString();
                    QSet<QString> distinctReadings;
                    const QStringList listed = q.value(1).toString().split(u'/', Qt::SkipEmptyParts);
                    for (const QString& reading : listed) {
                        const QString normalized = normalizedAutoCollectReading(reading);
                        if (!normalized.isEmpty()) distinctReadings.insert(normalized);
                    }
                    if (distinctReadings.size() >= 2)
                        registeredTargets.append(target);
                }
            }
            // A target must equal one unique token; compound substrings and
            // adjacent-token concatenations are intentionally ignored.
            const QStringList targets = selectLongestAutoCollectTargets(surfaces, registeredTargets);
            const QStringList readings = current.mecabKana.split(u' ', Qt::SkipEmptyParts);
            for (const QString& target : targets) {
                // BERT / ContextReadingDb / VocabularyDb の補正が実際に最終読みへ
                // 適用された語彙は、既に補正経路で処理済みなので自動確認FIFOへ
                // 重複収集しない。dbCorrected は FastTextThread で「候補が存在した」
                // だけではなく、Juman++優先等のスキップ後に実際に適用された
                // トークンだけ true になる。手動の誤読レポートには影響しない。
                const AutoCollectTargetMatch matchedSpan = findCompleteTokenSpan(surfaces, target);
                bool correctedByDbOrBert = false;
                if (matchedSpan.first >= 0) {
                    for (int i = matchedSpan.first; i <= matchedSpan.last && i < dbCorrected.size(); ++i) {
                        if (dbCorrected[i]) {
                            correctedByDbOrBert = true;
                            break;
                        }
                    }
                }
                QString observed;
                if (matchedSpan.first >= 0) {
                    for (int i = matchedSpan.first; i <= matchedSpan.last && i < readings.size(); ++i)
                        observed += readings[i];
                }

                // pending以外の状態で保存すれば確認ダイアログには出ないが、文脈・
                // 観測読み・出現回数は学習候補として残る。既存の手動確認済み状態は
                // 上書きせず、pendingだけを安全に自動解決状態へ移す。
                const auto recordCoveredOccurrence = [&](const QString& status,
                                                          const QString& source) {
                    QSqlQuery audit(db);
                    audit.prepare(QStringLiteral(
                        "INSERT INTO pending_review("
                        "target_surface,previous_text,target_text,observed_reading,line_number,"
                        "chunk_id,status,reviewed_at,occurrence_count,last_seen_at,resolution_source) "
                        "VALUES(?,?,?,?,?,?,?,CURRENT_TIMESTAMP,1,CURRENT_TIMESTAMP,?) "
                        "ON CONFLICT(target_surface,target_text) DO UPDATE SET "
                        "occurrence_count=COALESCE(pending_review.occurrence_count,1)+1,"
                        "last_seen_at=CURRENT_TIMESTAMP,"
                        "status=CASE WHEN pending_review.status='pending' THEN excluded.status "
                        "ELSE pending_review.status END,"
                        "reviewed_at=CASE WHEN pending_review.status='pending' "
                        "THEN CURRENT_TIMESTAMP ELSE pending_review.reviewed_at END,"
                        "resolution_source=CASE WHEN pending_review.status='pending' "
                        "THEN excluded.resolution_source ELSE pending_review.resolution_source END"));
                    audit.addBindValue(target);
                    audit.addBindValue(previous.originalText);
                    audit.addBindValue(current.originalText);
                    audit.addBindValue(observed);
                    audit.addBindValue(current.lineNumber);
                    audit.addBindValue(static_cast<qulonglong>(current.chunkId));
                    audit.addBindValue(status);
                    audit.addBindValue(source);
                    audit.exec();
                };

                // 専用headがある語彙も消さず、BERT管理済みの標本として記録する。
                if (hasDeployedBertHead(target)) {
                    recordCoveredOccurrence(QStringLiteral("covered_bert"),
                                            QStringLiteral("deployed_bert_head"));
                    continue;
                }

                if (correctedByDbOrBert) {
                    recordCoveredOccurrence(QStringLiteral("covered_correction"),
                                            QStringLiteral("runtime_db_or_bert"));
                    continue;
                }

                // 同じ意味・用法で複数の読みが許容される語は、BERTで読み分けず、
                // いずれの許容読みでも正解としてFIFO収集を行わない。
                bool equivalentReadingAccepted = false;
                if (!observed.isEmpty()) {
                    QSqlQuery equivalentReadings(db);
                    equivalentReadings.prepare(QStringLiteral(
                        "SELECT reading FROM equivalent_readings WHERE surface=?"));
                    equivalentReadings.addBindValue(target);
                    if (equivalentReadings.exec()) {
                        const QString normalizedObserved = normalizedAutoCollectReading(observed);
                        while (equivalentReadings.next()) {
                            if (normalizedAutoCollectReading(equivalentReadings.value(0).toString())
                                    == normalizedObserved) {
                                equivalentReadingAccepted = true;
                                break;
                            }
                        }
                    }
                }
                if (equivalentReadingAccepted) {
                    recordCoveredOccurrence(QStringLiteral("equivalent_reading"),
                                            QStringLiteral("equivalent_readings"));
                    continue;
                }

                // 語彙全体ではなく「語彙＋読み」ごとに充足を管理する。20例に達した
                // 読みは通常収集を止めるが、既存例と周辺4語の重なりが小さい新文脈は
                // BERTの汎化に有益なので引き続き採用する。未出の読みは常に収集する。
                constexpr int kSaturatedReadingSamples = 20;
                constexpr double kCoveredContextSimilarity = 0.60;
                const QString normalizedObserved = normalizedAutoCollectReading(observed);
                int confirmedSameReadingCount = 0;
                bool contextAlreadyCovered = false;
                if (!normalizedObserved.isEmpty()) {
                    const QSet<QString> currentWindow = autoCollectContextWindow(surfaces, target);
                    QVector<QSet<QString>> learnedWindows;
                    QSqlQuery knownSamples(db);
                    knownSamples.prepare(QStringLiteral(
                        "SELECT correct_reading,target_text FROM imports "
                        "WHERE target_surface=? AND correct_reading<>'' ORDER BY id DESC"));
                    knownSamples.addBindValue(target);
                    if (knownSamples.exec()) {
                        while (knownSamples.next()) {
                            if (normalizedAutoCollectReading(knownSamples.value(0).toString())
                                    != normalizedObserved)
                                continue;
                            ++confirmedSameReadingCount;
                            const QStringList learnedTokens = knownSamples.value(1).toString()
                                .split(u' ', Qt::SkipEmptyParts);
                            learnedWindows.append(autoCollectContextWindow(learnedTokens, target));
                        }
                        if (confirmedSameReadingCount >= kSaturatedReadingSamples) {
                            for (const QSet<QString>& learnedWindow : learnedWindows) {
                                if (autoCollectContextSimilarity(currentWindow, learnedWindow)
                                        >= kCoveredContextSimilarity) {
                                    contextAlreadyCovered = true;
                                    break;
                                }
                            }
                        }
                    }
                }
                if (confirmedSameReadingCount >= kSaturatedReadingSamples && contextAlreadyCovered) {
                    recordCoveredOccurrence(QStringLiteral("covered_training"),
                                            QStringLiteral("confirmed_reading_context"));
                    continue;
                }

                // 未確認例同士も「語彙＋観測読み」単位で重複を抑える。
                // 以前は人が確認してimportsへ移すまで同じ読みが語彙ごと最大50件まで
                // 溜まり、似た文脈がFIFOを圧迫していた。異なる読みは別枠として残す。
                constexpr int kMaxPendingSamplesPerReading = 10;
                int pendingSameReadingCount = 0;
                bool pendingContextAlreadyCovered = false;
                const QSet<QString> currentPendingWindow =
                    autoCollectContextWindow(surfaces, target);
                QSqlQuery pendingSamples(db);
                pendingSamples.prepare(QStringLiteral(
                    "SELECT observed_reading,target_text FROM pending_review "
                    "WHERE target_surface=? AND status='pending' ORDER BY id DESC"));
                pendingSamples.addBindValue(target);
                if (pendingSamples.exec()) {
                    while (pendingSamples.next()) {
                        if (normalizedAutoCollectReading(pendingSamples.value(0).toString())
                                != normalizedObserved)
                            continue;
                        ++pendingSameReadingCount;
                        const QStringList pendingTokens = pendingSamples.value(1).toString()
                            .split(u' ', Qt::SkipEmptyParts);
                        const QSet<QString> pendingWindow =
                            autoCollectContextWindow(pendingTokens, target);
                        if (autoCollectContextSimilarity(currentPendingWindow, pendingWindow)
                                >= kCoveredContextSimilarity) {
                            pendingContextAlreadyCovered = true;
                            break;
                        }
                    }
                }
                if (pendingSameReadingCount >= kMaxPendingSamplesPerReading ||
                    pendingContextAlreadyCovered) {
                    recordCoveredOccurrence(QStringLiteral("covered_pending_cluster"),
                                            QStringLiteral("pending_reading_context"));
                    continue;
                }

                // すでに人が確認してimportsへ登録した同一対象語彙・同一文は、
                // 再確認しても学習例が増えないためFIFOへ入れない。分かち空白の
                // 有無だけが違う文も同一とみなす。
                QSqlQuery learned(db);
                learned.prepare(QStringLiteral(
                    "SELECT correct_reading FROM imports WHERE target_surface=? AND "
                    "REPLACE(REPLACE(target_text,' ',''),'　','')=? "
                    "ORDER BY id DESC"));
                learned.addBindValue(target);
                learned.addBindValue(compact);
                bool exactHandledReading = false;
                if (learned.exec()) {
                    while (learned.next()) {
                        if (normalizedAutoCollectReading(learned.value(0).toString())
                                == normalizedObserved) {
                            exactHandledReading = true;
                            break;
                        }
                    }
                }
                if (exactHandledReading) {
                    recordCoveredOccurrence(QStringLiteral("covered_import"),
                                            QStringLiteral("exact_context_and_reading"));
                    continue;
                }

                q.prepare(QStringLiteral(
                    "INSERT INTO pending_review(target_surface,previous_text,target_text,observed_reading,"
                    "line_number,chunk_id,occurrence_count,last_seen_at) "
                    "VALUES(?,?,?,?,?,?,1,CURRENT_TIMESTAMP) "
                    "ON CONFLICT(target_surface,target_text) DO UPDATE SET "
                    "occurrence_count=COALESCE(pending_review.occurrence_count,1)+1,"
                    "last_seen_at=CURRENT_TIMESTAMP"));
                q.addBindValue(target);
                q.addBindValue(previous.originalText);
                // N-best再生成時に対象位置を確実に特定できるよう、分かち空白を保持する。
                q.addBindValue(current.originalText);
                q.addBindValue(observed);
                q.addBindValue(current.lineNumber);
                q.addBindValue(static_cast<qulonglong>(current.chunkId));
                q.exec();

                // 頻出語による無制限増加を防ぐ（対象語彙ごとに未確認50件）。
                q.prepare(QStringLiteral(
                    "DELETE FROM pending_review WHERE id IN (SELECT id FROM pending_review "
                    "WHERE target_surface=? AND status='pending' ORDER BY id DESC LIMIT -1 OFFSET 50)"));
                q.addBindValue(target);
                q.exec();
            }
            // 大規模な複数小説走査でも同形異音語の候補を失わないよう、
            // キュー全体は20万件まで保持し、FIFOの最古から除外する。
            constexpr int kMaxPendingReviewCount = 200000;
            q.exec(QStringLiteral(
                "DELETE FROM pending_review WHERE id IN (SELECT id FROM pending_review "
                "WHERE status='pending' ORDER BY id DESC LIMIT -1 OFFSET %1)")
                .arg(kMaxPendingReviewCount));
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connectionName);
}

// 自動収集は学習用の低優先度処理であり、再生経路を待たせてはいけない。
// 専用1スレッドで直列化し、処理中の追加要求は捨てる。長時間Pause後にSQLiteの
// ページキャッシュが冷えていても、TTS/Playbackパイプラインは継続できる。
static bool scheduleKnownMisreadOccurrence(const PlaybackHistoryEntry& current,
                                           const PlaybackHistoryEntry& previous,
                                           const QVector<bool>& dbCorrected)
{
    static QThreadPool* pool = []() {
        auto* p = new QThreadPool;
        p->setMaxThreadCount(1);
        p->setExpiryTimeout(-1);
        p->setThreadPriority(QThread::LowPriority);
        return p;
    }();
    static std::atomic_uint skipped{0};

    const bool started = pool->tryStart([current, previous, dbCorrected]() {
        QElapsedTimer timer;
        timer.start();
        enqueueKnownMisreadOccurrence(current, previous, dbCorrected);
        const qint64 elapsed = timer.elapsed();
        if (elapsed >= 1000) {
            const QString message = QStringLiteral(
                "[MisreadAutoCollection] worker completed elapsed=%1ms line=%2")
                .arg(elapsed).arg(current.lineNumber);
            qWarning().noquote() << message;
            logQueue.push(message);
        }
    });
    if (!started) {
        const unsigned count = skipped.fetch_add(1, std::memory_order_relaxed) + 1;
        if (count == 1 || count % 100 == 0) {
            const QString message = QStringLiteral(
                "[MisreadAutoCollection] worker busy; sample skipped count=%1 line=%2")
                .arg(count).arg(current.lineNumber);
            qWarning().noquote() << message;
            logQueue.push(message);
        }
    }
    return started;
}

static void logAutoCollectionCoverageSummary()
{
    constexpr int kRequiredSamplesPerReading = 20;
    const QString dbPath = QDir(ProfileManager::misreadReportDir())
        .filePath(QStringLiteral("nbest_training.sqlite"));
    if (!QFileInfo::exists(dbPath)) return;

    struct Coverage { int confirmed = 0; int pending = 0; };
    QMap<QString, Coverage> coverage;
    const QString connectionName = QStringLiteral("nbest_coverage_%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        db.setDatabaseName(dbPath);
        if (db.open()) {
            QSqlQuery confirmed(db);
            if (confirmed.exec(QStringLiteral(
                    "SELECT i.target_surface,i.correct_reading,COUNT(*) FROM imports i "
                    "JOIN auto_collection_vocabulary v ON v.surface=i.target_surface AND v.enabled<>0 "
                    "WHERE i.target_surface<>'' AND i.correct_reading<>'' "
                    "GROUP BY i.target_surface,i.correct_reading"))) {
                while (confirmed.next()) {
                    const QString reading = normalizedAutoCollectReading(confirmed.value(1).toString());
                    if (reading.isEmpty()) continue;
                    const QString key = confirmed.value(0).toString() + QChar(0x001f) + reading;
                    coverage[key].confirmed += confirmed.value(2).toInt();
                }
            }
            QSqlQuery pending(db);
            if (pending.exec(QStringLiteral(
                    "SELECT p.target_surface,COALESCE(NULLIF(d.current_reading,''),p.observed_reading),COUNT(*) "
                    "FROM pending_review p LEFT JOIN pending_review_context_decisions d "
                    "ON d.pending_review_id=p.id JOIN auto_collection_vocabulary v "
                    "ON v.surface=p.target_surface AND v.enabled<>0 WHERE p.status='pending' "
                    "GROUP BY p.target_surface,COALESCE(NULLIF(d.current_reading,''),p.observed_reading)"))) {
                while (pending.next()) {
                    const QString reading = normalizedAutoCollectReading(pending.value(1).toString());
                    if (reading.isEmpty()) continue;
                    const QString key = pending.value(0).toString() + QChar(0x001f) + reading;
                    coverage[key].pending += pending.value(2).toInt();
                }
            }
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connectionName);

    int satisfiedPairs = 0;
    int insufficientPairs = 0;
    int pendingSamples = 0;
    qint64 confirmedShortageTotal = 0;
    qint64 projectedShortageTotal = 0;
    QStringList insufficientLines;
    QStringList satisfiedLines;
    for (auto it = coverage.cbegin(); it != coverage.cend(); ++it) {
        const int separator = it.key().indexOf(QChar(0x001f));
        const QString surface = it.key().left(separator);
        const QString reading = it.key().mid(separator + 1);
        pendingSamples += it.value().pending;
        const int projected = it.value().confirmed + it.value().pending;
        if (it.value().confirmed >= kRequiredSamplesPerReading) {
            ++satisfiedPairs;
            satisfiedLines.append(QStringLiteral("  [充足] %1 / %2 : 確定 %3件")
                .arg(surface, reading).arg(it.value().confirmed));
        } else {
            ++insufficientPairs;
            const int confirmedShortage = kRequiredSamplesPerReading - it.value().confirmed;
            const int projectedShortage = qMax(0, kRequiredSamplesPerReading - projected);
            confirmedShortageTotal += confirmedShortage;
            projectedShortageTotal += projectedShortage;
            insufficientLines.append(QStringLiteral(
                "  [不足] %1 / %2 : 確定 %3件、未確認 %4件、あと %5件"
                "（未確認採用後はあと %6件）")
                .arg(surface, reading).arg(it.value().confirmed).arg(it.value().pending)
                .arg(confirmedShortage).arg(projectedShortage));
        }
    }
    QStringList report;
    const QFileInfo dbInfo(dbPath);
    const qint64 currentBytes = dbInfo.size();
    qint64 knownSampleCount = 0;
    {
        const QString sizeConnectionName = QStringLiteral("nbest_coverage_size_%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        {
            QSqlDatabase sizeDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), sizeConnectionName);
            sizeDb.setDatabaseName(dbPath);
            if (sizeDb.open()) {
                QSqlQuery count(sizeDb);
                if (count.exec(QStringLiteral("SELECT COUNT(*) FROM pending_review")) && count.next())
                    knownSampleCount = count.value(0).toLongLong();
                sizeDb.close();
            }
        }
        QSqlDatabase::removeDatabase(sizeConnectionName);
    }
    // pending_review is retained as the sample audit trail after confirmation, so file size
    // divided by its rows is a useful conservative observed cost per collected occurrence.
    const double measuredBytesPerSample = knownSampleCount > 0
        ? static_cast<double>(currentBytes) / knownSampleCount : 2048.0;
    const double reserveFactor = 1.5; // SQLite indexes/cache growth and new vocabulary margin
    const qint64 projectedAdditionalBytes = qRound64(
        projectedShortageTotal * measuredBytesPerSample * reserveFactor);
    const qint64 recommendedFreeBytes = qRound64(qMax(
        100.0 * 1024.0 * 1024.0, static_cast<double>(projectedAdditionalBytes) * 2.0));
    report << QStringLiteral("=== 読み上げ終了：語彙・読み別サンプル充足状況（目標 %1件） ===")
                  .arg(kRequiredSamplesPerReading)
           << QStringLiteral("充足 %1組／不足 %2組／今回を含む未確認 %3件")
                  .arg(satisfiedPairs).arg(insufficientPairs).arg(pendingSamples)
           << QStringLiteral("不足サンプル合計：確定基準 %1件／今回分採用後 %2件")
                  .arg(confirmedShortageTotal).arg(projectedShortageTotal)
           << QStringLiteral("収集DB：現在 %1 MB／実測 約%2 KB/サンプル")
                  .arg(currentBytes / 1048576.0, 0, 'f', 2)
                  .arg(measuredBytesPerSample / 1024.0, 0, 'f', 2)
           << QStringLiteral("充足までの追加予測：約%1 MB／推奨空き容量：約%2 MB")
                  .arg(projectedAdditionalBytes / 1048576.0, 0, 'f', 1)
                  .arg(recommendedFreeBytes / 1048576.0, 0, 'f', 0)
           << QStringLiteral("-- 不足一覧 --")
           << insufficientLines
           << QStringLiteral("-- 充足一覧 --")
           << satisfiedLines
           << QStringLiteral("=== 充足状況ここまで ===");
    logQueue.push(report.join(u'\n'));
}

// WAV の末尾に無音を追加する（VoiceVox 出力の PCM WAV に対応）
static void appendSilenceToWav(QByteArray& wav, int ms)
{
    if (wav.size() < 44) return;
    const uchar* h = reinterpret_cast<const uchar*>(wav.constData());
    if (memcmp(h, "RIFF", 4) != 0 || memcmp(h + 8, "WAVE", 4) != 0) return;

    // "data" チャンクを探す（fmt の後ろ、オフセット固定とは限らない）
    int dataOfs = -1;
    int p = 12;
    while (p + 8 <= wav.size()) {
        if (memcmp(h + p, "data", 4) == 0) { dataOfs = p; break; }
        uint32_t sz;
        memcpy(&sz, h + p + 4, 4);
        p += 8 + static_cast<int>(sz);
    }
    if (dataOfs < 0) return;

    uint16_t channels, bitsPerSample;
    uint32_t sampleRate;
    memcpy(&channels,      h + 22, 2);
    memcpy(&sampleRate,    h + 24, 4);
    memcpy(&bitsPerSample, h + 34, 2);

    int bytesPerFrame = channels * (bitsPerSample / 8);
    int silenceBytes  = static_cast<int>(sampleRate) * bytesPerFrame * ms / 1000;
    silenceBytes = (silenceBytes / bytesPerFrame) * bytesPerFrame;  // フレーム境界にアライン

    wav.append(silenceBytes, '\0');

    // data チャンクサイズ更新
    uint32_t dataSz;
    memcpy(&dataSz, wav.constData() + dataOfs + 4, 4);
    dataSz += static_cast<uint32_t>(silenceBytes);
    memcpy(wav.data() + dataOfs + 4, &dataSz, 4);

    // RIFF チャンクサイズ更新
    uint32_t riffSz;
    memcpy(&riffSz, wav.constData() + 4, 4);
    riffSz += static_cast<uint32_t>(silenceBytes);
    memcpy(wav.data() + 4, &riffSz, 4);
}

// src WAV の PCM データのみを dst WAV の末尾に追記してサイズ更新
static void appendWavData(QByteArray& dst, const QByteArray& src)
{
    if (dst.size() < 44 || src.size() < 44) return;
    const uchar* sh = reinterpret_cast<const uchar*>(src.constData());
    const uchar* dh = reinterpret_cast<const uchar*>(dst.constData());

    auto findData = [](const uchar* h, int size, int* outOfs) {
        int p = 12;
        while (p + 8 <= size) {
            if (memcmp(h + p, "data", 4) == 0) { *outOfs = p; return true; }
            uint32_t sz; memcpy(&sz, h + p + 4, 4);
            p += 8 + static_cast<int>(sz);
        }
        return false;
    };

    int srcDataOfs = -1, dstDataOfs = -1;
    if (!findData(sh, src.size(), &srcDataOfs)) return;
    if (!findData(dh, dst.size(), &dstDataOfs)) return;

    uint32_t srcDataSz; memcpy(&srcDataSz, sh + srcDataOfs + 4, 4);
    dst.append(src.constData() + srcDataOfs + 8, static_cast<int>(srcDataSz));

    uint32_t v;
    memcpy(&v, dst.constData() + dstDataOfs + 4, 4); v += srcDataSz;
    memcpy(dst.data() + dstDataOfs + 4, &v, 4);
    memcpy(&v, dst.constData() + 4, 4); v += srcDataSz;
    memcpy(dst.data() + 4, &v, 4);
}

// src WAV と同じフォーマットで PCM データが空の WAV を生成（先頭無音挿入用）
static QByteArray makeEmptyWav(const QByteArray& templateWav)
{
    if (templateWav.size() < 44) return {};
    const uchar* h = reinterpret_cast<const uchar*>(templateWav.constData());
    if (memcmp(h, "RIFF", 4) != 0 || memcmp(h + 8, "WAVE", 4) != 0) return {};

    int dataOfs = -1;
    int p = 12;
    while (p + 8 <= templateWav.size()) {
        if (memcmp(h + p, "data", 4) == 0) { dataOfs = p; break; }
        uint32_t sz; memcpy(&sz, h + p + 4, 4);
        p += 8 + static_cast<int>(sz);
    }
    if (dataOfs < 0) return {};

    // "data" チャンクヘッダまでコピーし、data サイズ = 0 / RIFF サイズを更新
    QByteArray empty(templateWav.constData(), dataOfs + 8);
    uint32_t zero = 0;
    memcpy(empty.data() + dataOfs + 4, &zero, 4);
    uint32_t riffSz = static_cast<uint32_t>(dataOfs);  // file_size - 8 = dataOfs + 8 - 8
    memcpy(empty.data() + 4, &riffSz, 4);
    return empty;
}

// ンテウト/ンテク でテキストを分割し、各セグメントと直後の休符時間を返す
// pauseMultiplier: 設定ダイヤログVoiceVoxタブ「無音」ダイヤル（settings.vvox.intonation、
// 既定1.0・範囲0.5〜2.0）を反映する倍率。基準値(400/200/300ms)に掛けて使う。
struct PausedSegment { QString text; int pauseMs; };
static QVector<PausedSegment> splitOnPauseMarkers(const QString& kana, float pauseMultiplier = 1.0f)
{
    QVector<PausedSegment> segs;
    QString rem = kana;
    while (!rem.isEmpty()) {
        int posUto = rem.indexOf("ンテウト");
        int posKu  = rem.indexOf("ンテク");
        int pos = -1, ms = 0, mlen = 0;
        if (posKu >= 0 && (posUto < 0 || posKu <= posUto)) {
            pos = posKu;  ms = qRound(400 * pauseMultiplier); mlen = 3;  // 句点(ンテク)相当: 400ms基準
        } else if (posUto >= 0) {
            pos = posUto; ms = qRound(200 * pauseMultiplier); mlen = 4;  // 読点(ンテウト)相当: 200ms基準
        }
        if (pos < 0) {
            QString t = rem.trimmed();
            if (!t.isEmpty()) segs.append({t, qRound(300 * pauseMultiplier)});  // 末尾: 300ms基準
            break;
        }
        QString t = rem.left(pos).trimmed();
        if (!t.isEmpty()) segs.append({t, ms});
        else if (!segs.isEmpty()) segs.last().pauseMs = qMax(segs.last().pauseMs, ms);
        rem = rem.mid(pos + mlen);
    }
    return segs;
}

TtsSynthesisThread::TtsSynthesisThread(QObject* parent)
    : QThread(parent)
{
}

TtsSynthesisThread::~TtsSynthesisThread()
{
//    stop();
    wait(); // スレッド終了待機
}

void TtsSynthesisThread::setTtsEngine(AbstractTtsEngine* engine)
{
	auto currentState = PlayStateManager::instance().getPlayState();
	if (currentState != PlayState::Stop) {
		return;
	}
//	QMutexLocker locker(&mutex);
    this->engine = engine;
}

#if 0
void TtsSynthesisThread::enqueueKanaText(const QString& kanaText)
{
    QMutexLocker locker(&mutex);
    textQueue.enqueue(kanaText);
    hasText.wakeOne();  // run()側に通知
}

void TtsSynthesisThread::stop()
{
    QMutexLocker locker(&mutex);
    exiting = true;
    hasText.wakeOne();
}
#endif

void TtsSynthesisThread::run()
{    const SettingValues& settings = ProfileManager::instance().settings();
    bool naturalCompletion = false;

    if (settings.ttsSelector == TTSNAME::VVoxCore) {
        engine = new VoiceVoxTtsEngine();
    } else {
        engine = new SapiTtsEngine();
    }
//	engine = ( settings.ttsSelector == TTSNAME::VVoxCore )? VoiceVoxTtsEngine: SapiTtsEngine;
//	ttsQueue.clear();  // 不要なテキストは破棄
	playbackQueue.clear();
	// aiAnalysisQueue はクリアしない（前回分をAnalysisThreadが処理し終えるまで保持）
	runFlags.fetch_or(Thread_Synth);
	PipelineWaitTrace inputWait("TTS", "ttsQueue-empty");
	PipelineWaitTrace outputBackpressure("TTS", "playbackQueue-full");
	QElapsedTimer starvationTimer;
	qint64 lastStarvationLogMs = 0;
	while (true) {
        TtsEntry entry;
        if (!ttsQueue.empty()) {
			inputWait.setWaiting(false);
            entry = ttsQueue.waitAndPop();
			starvationTimer.invalidate();
			lastStarvationLogMs = 0;
            if (!entry.isValid()) {
                // waitAndPop が Stop 検出で T() を返した場合
                auto s = PlayStateManager::instance().getPlayState();
                if (s == PlayState::Stop || s == PlayState::PreStop) break;
                continue;
            }
        } else {
			inputWait.setWaiting(true);
            // キューが空のときだけ Stop チェック（開始直後の誤終了を防ぐ）
            auto currentState = PlayStateManager::instance().getPlayState();
			if (currentState == PlayState::Play && playbackQueue.empty()) {
				if (!starvationTimer.isValid()) {
					starvationTimer.start();
					lastStarvationLogMs = 0;
				}
				const qint64 waited = starvationTimer.elapsed();
				if (waited >= 10000 && waited - lastStarvationLogMs >= 10000) {
					lastStarvationLogMs = waited;
					const QString diag = QString(
						"[PipelineStall] 発声音声なし %1ms queues mecab=%2 preVV=%3 db=%4 fast=%5 tts=%6 playback=%7 ai=%8 busy=%9 flags=0x%10")
						.arg(waited).arg(mecabQueue.size()).arg(openjtalkQueue.size())
						.arg(dbLookupQueue.size()).arg(fastTextQueue.size()).arg(ttsQueue.size())
						.arg(playbackQueue.size()).arg(aiAnalysisQueue.size())
						.arg(g_pipelineBusyCount.load()).arg(runFlags.load(), 0, 16);
					qWarning().noquote() << diag;
					logQueue.push(diag);
				}
			} else {
				starvationTimer.invalidate();
				lastStarvationLogMs = 0;
			}
            if (currentState == PlayState::Stop || currentState == PlayState::PreStop) {
                ttsQueue.clear();
                break;
            }
            // ★ 全文終端検知: TextCanvasが最後まで行送りを終え(g_feedExhausted)、
            //    かつ全パイプラインキューが空 → 自動Stop
            //    (旧実装は runFlags の Mecab/VoiceVox/FastText ビットで判定していたが、
            //     各スレッドは Stop/PreStop が既に設定された後にしか自分のビットを
            //     下ろさない実装のため、この条件は自然完了では原理的に成立しなかった
            //     ＝再生が最後まで終わってもStopに遷移できないバグの原因だった)
            // Pause中は誤発動しないようにチェック
            // Web小説取得中（バックグラウンドでtextcanvas末尾に追記され続けている）は、
            // 読み上げが一時的に現在の末尾に追いついただけで本当の全文終端ではないため、
            // 誤って自動Stopしないようにガードする（appendTextAtEnd()完了後に
            // onMecabFeedRequested()が再度呼ばれ、新しく追記された行がmecabQueueに
            // 供給されて読み上げが自然に継続する）。
            if (g_feedExhausted.load()
                && mecabQueue.empty() && openjtalkQueue.empty() && dbLookupQueue.empty()
                && fastTextQueue.empty() && ttsQueue.empty() && playbackQueue.empty()
                && g_pipelineBusyCount.load() == 0
                && currentState != PlayState::Pause
                && !WebNovelFetchDialog::isAnyFetchInProgress()) {
                naturalCompletion = true;
                PlayStateManager::instance().setPlayState(PlayState::PreStop);
                ttsQueue.clear();
                break;
            }
            QThread::msleep(10);
            continue;
        }
		PipelineBusyGuard busyGuard;  // 音声合成・再生キューpushし終えるまで「処理中」を表明（全文終端の自動Stop誤判定防止）
		// エントリ取得直後から履歴・ポスト解析投入まで全体を監視する。従来は
		// セグメント分割後に監視を開始していたため、その手前の停止を観測できなかった。
		TtsStallTrace stallTrace(entry.lineNumber, entry.originalText.size(), 0);
		stallTrace.setStage(QStringLiteral("entry-acquired"));
		// ★ プリ解析カナ vs 合成カナ 不一致ログ
		if (entry.voicevoxKana != entry.correctedKana) {
			qDebug() << "[KanaDiff] L:" << entry.lineNumber
			         << "vvox=" << entry.voicevoxKana
			         << "corrected=" << entry.correctedKana;
		}

        if (entry.isValid() && engine) {
            QByteArray wavData;
            QString vvoxKana, correctedKana;
			if (!settings.oper.soundOutputSkip) {
				correctedKana = entry.correctedKana;
				// mecabKana の先頭ンテク/ンテウトを検出 → 音声前に無音を挿入する
				// （settings.vvox.intonation ＝ VoiceVoxタブ「無音」ダイヤルの倍率を反映）
				int leadingPauseMs = 0;
				{
					QString mk = entry.mecabKana.trimmed();
					if (mk.startsWith(QStringLiteral("ンテク")))       leadingPauseMs = qRound(400 * settings.vvox.intonation);  // 句点
					else if (mk.startsWith(QStringLiteral("ンテウト"))) leadingPauseMs = qRound(200 * settings.vvox.intonation);  // 読点
				}
				// ★実験: VoiceVoxエンジンの場合、テキスト入力ではなくAquesTalk風記法（カナ+アクセント記号）を
				// 直接渡す create_audio_query_from_kana 経由で合成する（アクセント記号がVoiceVox自身の
				// 再推定で握り潰される問題の検証用）。
				VoiceVoxTtsEngine* vvEngine = dynamic_cast<VoiceVoxTtsEngine*>(engine);
				// ンテウト/ンテク でセグメント分割 → 個別合成 → WAV結合 + 無音挿入
				const QVector<PausedSegment> pausedSegments =
					splitOnPauseMarkers(correctedKana, settings.vvox.intonation);
				stallTrace.setSegmentCount(pausedSegments.size());
				stallTrace.setStage(QStringLiteral("segments-ready"));
				int segmentIndex = 0;
				for (const PausedSegment& seg : pausedSegments) {
					++segmentIndex;
					QByteArray segWav;
					QString segVvox;
					// CPU高負荷時などの一時的なVOICEVOX失敗で文を丸ごと飛ばさないよう、
					// 少し間隔を空けて同じ経路を再試行する。永久停止を避けるため最大3回。
					auto synthesizeWithRetry = [&](auto&& fn, const char* route) {
						for (int attempt = 1; attempt <= 3; ++attempt) {
							stallTrace.setSegment(segmentIndex, attempt, seg.text.left(80));
							stallTrace.setStage(QStringLiteral("dispatch-%1").arg(QString::fromLatin1(route)));
							QElapsedTimer synthTimer;
							synthTimer.start();
							segWav.clear();
							segVvox.clear();
							const bool synthOk = fn() && !segWav.isEmpty();
							stallTrace.setStage(QStringLiteral("returned-%1").arg(QString::fromLatin1(route)));
							if (synthTimer.elapsed() >= 10000) {
								logQueue.push(QString("[PipelineWait] VoiceVox合成 %1ms route=%2 attempt=%3 line=%4 text=%5")
								              .arg(synthTimer.elapsed()).arg(route).arg(attempt)
								              .arg(entry.lineNumber).arg(seg.text.left(40)));
							}
							if (synthOk)
								return true;
							if (attempt < 3) {
								qWarning() << "VoiceVox temporary failure; retrying"
								           << route << "attempt=" << attempt
								           << "line=" << entry.lineNumber;
								QThread::msleep(50 * attempt);
							}
						}
						return false;
					};
					// テキスト入力経路（engine->synthesize）はVOICEVOX自身がOpenJTalkで
					// 一から読み・アクセントを解析するため、AquesTalk風記法のマーカー
					// （'=アクセント核 / _=無声化 / /=アクセント句区切り）が付いたままだと
					// 文字として誤解析される（例: "イマ'" → "イマイ" に化ける = 今→いまい の原因）。
					// テキスト経路に渡す直前だけマーカーを除去した素のカナに変換する。
					auto stripAccentMarkers = [](const QString& s) {
						QString r = s;
						r.remove(u'\'');
						r.remove(u'_');
						r.replace(u'/', u' ');
						return r;
					};
					// create_audio_query_from_kana は各アクセント句にアクセント情報が必要。
					// マーカーが一つもない読み（例: "ミツ ノ サ ... ミタイ、"）を
					// スペース→/変換だけで渡すと result=13 になるため、この場合は最初から
					// 通常のテキスト経路へ送り、VOICEVOX にアクセントを推定させる。
					const bool hasAccentMarkers = seg.text.contains(u'\'') || seg.text.contains(u'_');
					bool ok = (vvEngine && hasAccentMarkers)
						? synthesizeWithRetry([&]() { return vvEngine->synthesizeFromKana(seg.text, segVvox, segWav); }, "kana")
						: synthesizeWithRetry([&]() { return engine->synthesize(stripAccentMarkers(seg.text), segVvox, segWav); }, "text");
					if (!ok && vvEngine) {
						// AquesTalk風記法の解釈に失敗（未対応文字混入等）した場合、無音のまま
						// スキップさせず、従来のテキスト入力経路（アクセント記号は再推定されるが
						// 必ず何かしら発声される）にフォールバックする。
						// （失敗理由コードはVoicevoxTtsEngine::synthesizeFromKana側でログ出力済み）
						QString stripped = stripAccentMarkers(seg.text);
						ok = synthesizeWithRetry([&]() { return vvEngine->synthesize(stripped, segVvox, segWav); }, "fallback-text");
						if (!ok) {
							// フォールバックのテキスト経路まで失敗＝この区間は無音になる
							logQueue.push(QString("  VoiceVox: [エラー] フォールバックtext経路も失敗 stripped=\"%1\"")
								.arg(stripped));
						}
					}
					if (!ok || segWav.isEmpty()) {
						qWarning() << "VoiceVox segment skipped after retries"
						           << "line=" << entry.lineNumber
						           << "text=" << entry.originalText
						           << "segment=" << seg.text;
						continue;
					}
					vvoxKana += (vvoxKana.isEmpty() ? "" : " ") + segVvox;
					stallTrace.setStage(QStringLiteral("wav-merge"));
					if (wavData.isEmpty()) {
						if (leadingPauseMs > 0) {
							wavData = makeEmptyWav(segWav);
							if (!wavData.isEmpty()) {
								appendSilenceToWav(wavData, leadingPauseMs);
								appendWavData(wavData, segWav);
							} else {
								wavData = segWav;
							}
							leadingPauseMs = 0;
						} else {
							wavData = segWav;
						}
					} else {
						appendWavData(wavData, segWav);
					}
					appendSilenceToWav(wavData, seg.pauseMs);
				}
				if (!wavData.isEmpty())
				{
					stallTrace.setStage(QStringLiteral("playback-queue-wait"));
					// 再生キューに追加（historyIndexを紐付け、チャンク単位反転用にoriginalText/rawOriginalText/chunkIdも保持）
					PlaybackEntry pbEntry(wavData, entry.lineNumber, playbackHistory.currentIndex(),
										  entry.originalText, entry.rawOriginalText, entry.chunkId);
					while (playbackQueue.full()) {
						outputBackpressure.setWaiting(true);
						if (PlayStateManager::instance().getPlayState() == PlayState::Stop ||
							PlayStateManager::instance().getPlayState() == PlayState::PreStop) {
							ttsQueue.clear();  // 不要なテキストは破棄
							runFlags.fetch_and(~Thread_Synth);
							return;  // 再生停止中なら抜ける
						}
						QThread::msleep(10);
					}
					outputBackpressure.setWaiting(false);
					stallTrace.setStage(QStringLiteral("playback-queue-push"));
					playbackQueue.push(pbEntry);
					stallTrace.setStage(QStringLiteral("playback-queue-pushed"));
					qDebug() << "TtsSynthesisThread::run()push:" << entry.lineNumber;
				}
			}
			else
			{	// soundOutputSkip 中もポーズ状態を尊重して待機
				while (PlayStateManager::instance().getPlayState() == PlayState::Pause) {
					QThread::msleep(50);
				}
				auto skipState = PlayStateManager::instance().getPlayState();
				if (skipState == PlayState::Stop || skipState == PlayState::PreStop) {
					ttsQueue.clear();
					runFlags.fetch_and(~Thread_Synth);
					return;
				}
				// emit linePlaybackStarted(entry.lineNumber);
				lineQueue.push(PlaybackLineEvent{entry.lineNumber, entry.originalText, entry.rawOriginalText, entry.chunkId});		// エディターの行反転キュー
			}
			// 再生済み履歴に追加（soundOutputSkip有無に関わらず記録）
			{
				stallTrace.setStage(QStringLiteral("history-current"));
				const PlaybackHistoryEntry previousHistory = playbackHistory.current();
				PlaybackHistoryEntry he;
				he.lineNumber   = entry.lineNumber;
				he.chunkId      = entry.chunkId;  // ★ 同一行内チャンク識別用
				he.originalText = entry.originalText;
				he.rawOriginalText = entry.rawOriginalText;  // ★数字読み変換前の原文
				he.mecabKana     = entry.mecabKana;
				he.mecabBaseForm = entry.mecabBaseForm;
				he.voicevoxKana  = entry.voicevoxKana;
				if (ProfileManager::instance().settings().other.misreadAutoCollectionEnabled) {
					stallTrace.setStage(QStringLiteral("misread-auto-collection-schedule"));
					scheduleKnownMisreadOccurrence(he, previousHistory, entry.dbCorrected);
				}
				stallTrace.setStage(QStringLiteral("history-push"));
				playbackHistory.push(he);
				qDebug() << "[HistoryNav] push line=" << he.lineNumber << "text=" << he.originalText << "size=" << playbackHistory.size();
			}
			// 学習用ポスト処理が有効な場合だけ誤読峻別キューへ積む。
			// 通常のリアルタイム読み補正は、この処理より前ですでに完了している。
			if (ProfileManager::instance().settings().other.misreadPostProcessingEnabled) {
				stallTrace.setStage(QStringLiteral("analysis-post-prepare"));
				AiAnalysisEntry aiEntry;
				aiEntry.originalText	= entry.originalText;
				aiEntry.mecabKana		= entry.mecabKana;
				aiEntry.mecabPosid		= entry.mecabPosid;
				aiEntry.openjtalkKana	= entry.voicevoxKana;
				aiEntry.dbCorrected		= entry.dbCorrected;   // ★ DB補正済みフラグを引き継ぐ
				aiEntry.lineNumber		= entry.lineNumber;    // タグジャンプ用行番号
				aiEntry.prevChunkTailPosid = entry.prevChunkTailPosid;
				aiEntry.jumanMap		= entry.jumanMap;   // Juman++結果を引き継ぐ（再呼び出し不要）
				aiEntry.sourceType		= AiAnalysisEntry::KanaMismatch;
				// ポスト解析は低優先度の学習処理。長時間 Pause で満杯になっても、
				// TTS を待たせると playbackQueue=0 のまま循環待ちになるため待機しない。
				stallTrace.setStage(QStringLiteral("analysis-post-queue"));
				if (!aiAnalysisQueue.tryPush(aiEntry)) {
					const QString message = QStringLiteral(
						"[AnalysisPost] queue-full: optional post analysis skipped line=%1")
						.arg(entry.lineNumber);
					qWarning().noquote() << message;
					logQueue.push(message);
				}
			}
			stallTrace.setStage(QStringLiteral("entry-complete"));
        }
    }
	if (naturalCompletion && settings.other.misreadAutoCollectionEnabled)
		logAutoCollectionCoverageSummary();
	runFlags.fetch_and(~Thread_Synth);
}
