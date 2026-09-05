// TtsSynthesisThread.cpp
#include "TtsSynthesisThread.h"
#include "profilemanager.h"
#include "PlayState.h"
#include "Globals.h"
#include "profilemanager.h"
#include "SapiTtsEngine.h"
#include "VoiceVoxTtsEngine.h"
#include "WebNovelFetchDialog.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QDir>
#include <QSet>
#include <QUuid>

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
    for (int first = 0; first < tokens.size(); ++first) {
        QString joined;
        for (int i = first; i < tokens.size(); ++i) {
            joined += tokens[i];
            if (joined == target) {
                result.first = first;
                result.last = i;
                return result;
            }
            if (!target.startsWith(joined)) break;
        }
    }
    return result;
}

// 同じ箇所に「側」「側に」や「木」「実」「木の実」が登録されている場合、
// 助詞を末尾に巻き込んだ対象を除外した上で、包含する最長の語彙だけを収集する。
static QStringList selectLongestAutoCollectTargets(const QStringList& tokens,
                                                   const QStringList& registeredTargets)
{
    static const QSet<QString> trailingParticles = {
        QStringLiteral("は"), QStringLiteral("が"), QStringLiteral("を"), QStringLiteral("に"),
        QStringLiteral("へ"), QStringLiteral("と"), QStringLiteral("で"), QStringLiteral("の"),
        QStringLiteral("も"), QStringLiteral("や"), QStringLiteral("か"), QStringLiteral("ね"),
        QStringLiteral("よ"), QStringLiteral("ぞ"), QStringLiteral("さえ"), QStringLiteral("まで"),
        QStringLiteral("から"), QStringLiteral("より"), QStringLiteral("だけ"), QStringLiteral("しか"),
        QStringLiteral("ばかり"), QStringLiteral("など"), QStringLiteral("って")
    };

    QList<AutoCollectTargetMatch> matches;
    for (const QString& target : registeredTargets) {
        const AutoCollectTargetMatch match = findCompleteTokenSpan(tokens, target);
        if (match.first < 0) continue;
        // 1トークン語彙は除外しない。複数トークン対象の末尾が独立した助詞なら、
        // 「側に」「殿は」のような誤った対象範囲なので収集しない。
        if (match.last > match.first && trailingParticles.contains(tokens[match.last])) continue;
        matches.append(match);
    }

    QStringList selected;
    for (int i = 0; i < matches.size(); ++i) {
        bool containedByLonger = false;
        for (int j = 0; j < matches.size(); ++j) {
            if (i == j) continue;
            const bool containsSpan = matches[j].first <= matches[i].first &&
                                      matches[j].last >= matches[i].last;
            const bool strictlyLonger = matches[j].first < matches[i].first ||
                                        matches[j].last > matches[i].last;
            if (containsSpan && strictlyLonger) {
                containedByLonger = true;
                break;
            }
        }
        if (!containedByLonger) selected.append(matches[i].target);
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

            // ひとつ前の自動収集例には、今回の文を後文として補完できる。
            q.prepare(QStringLiteral(
                "UPDATE pending_review SET following_text=? WHERE id=("
                "SELECT id FROM pending_review WHERE status='pending' AND (following_text IS NULL OR following_text='') "
                "ORDER BY id DESC LIMIT 1)"));
            q.addBindValue(current.originalText);
            q.exec();

            const QStringList surfaces = current.originalText.split(u' ', Qt::SkipEmptyParts);
            QStringList registeredTargets;
            if (q.exec(QStringLiteral("SELECT DISTINCT target_surface FROM imports WHERE target_surface<>''"))) {
                while (q.next()) {
                    const QString target = q.value(0).toString();
                    registeredTargets.append(target);
                }
            }
            // 単字の対象（例: 力）を複合語（魔力、魅力など）の内部で誤検出せず、
            // 同一トークン範囲に複数候補がある場合は助詞除外付き最長一致にする。
            const QStringList targets = selectLongestAutoCollectTargets(surfaces, registeredTargets);
            const QStringList readings = current.mecabKana.split(u' ', Qt::SkipEmptyParts);
            for (const QString& target : targets) {
                // BERT補正フォルダーに専用headがある語彙は、予測結果や元読みとの
                // 一致に関係なくBERT管理済みとして自動収集から外す。
                if (hasDeployedBertHead(target))
                    continue;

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
                if (correctedByDbOrBert)
                    continue;

                QString observed;
                if (matchedSpan.first >= 0) {
                    for (int i = matchedSpan.first; i <= matchedSpan.last && i < readings.size(); ++i)
                        observed += readings[i];
                }

                // 辞書等の現在の解析で一語のまま既知の正読になっている語は、
                // 誤読候補として繰り返し収集しない。異なる正読候補が複数ある
                // 同形語は文脈判定が必要なので、この除外を適用しない。
                if (matchedSpan.first >= 0 && matchedSpan.first == matchedSpan.last && !observed.isEmpty()) {
                    QSet<QString> confirmedReadings;
                    QSqlQuery knownReadings(db);
                    knownReadings.prepare(QStringLiteral(
                        "SELECT DISTINCT correct_reading FROM imports "
                        "WHERE target_surface=? AND correct_reading<>''"));
                    knownReadings.addBindValue(target);
                    if (knownReadings.exec()) {
                        while (knownReadings.next()) {
                            const QString normalized = normalizedAutoCollectReading(knownReadings.value(0).toString());
                            if (!normalized.isEmpty()) confirmedReadings.insert(normalized);
                        }
                    }
                    if (confirmedReadings.size() == 1
                        && confirmedReadings.contains(normalizedAutoCollectReading(observed)))
                        continue;
                }

                // すでに人が確認してimportsへ登録した同一対象語彙・同一文は、
                // 再確認しても学習例が増えないためFIFOへ入れない。分かち空白の
                // 有無だけが違う文も同一とみなす。
                QSqlQuery learned(db);
                learned.prepare(QStringLiteral(
                    "SELECT 1 FROM imports WHERE target_surface=? AND "
                    "REPLACE(REPLACE(target_text,' ',''),'　','')=? LIMIT 1"));
                learned.addBindValue(target);
                learned.addBindValue(compact);
                if (learned.exec() && learned.next())
                    continue;

                q.prepare(QStringLiteral(
                    "INSERT OR IGNORE INTO pending_review(target_surface,previous_text,target_text,observed_reading,line_number,chunk_id) "
                    "VALUES(?,?,?,?,?,?)"));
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
            // キュー全体も1000件を上限とし、FIFOの最古から除外する。
            q.exec(QStringLiteral(
                "DELETE FROM pending_review WHERE id IN (SELECT id FROM pending_review "
                "WHERE status='pending' ORDER BY id DESC LIMIT -1 OFFSET 1000)"));
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connectionName);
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
	while (true) {
        TtsEntry entry;
        if (!ttsQueue.empty()) {
            entry = ttsQueue.waitAndPop();
            if (!entry.isValid()) {
                // waitAndPop が Stop 検出で T() を返した場合
                auto s = PlayStateManager::instance().getPlayState();
                if (s == PlayState::Stop || s == PlayState::PreStop) break;
                continue;
            }
        } else {
            // キューが空のときだけ Stop チェック（開始直後の誤終了を防ぐ）
            auto currentState = PlayStateManager::instance().getPlayState();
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
                PlayStateManager::instance().setPlayState(PlayState::PreStop);
                ttsQueue.clear();
                break;
            }
            QThread::msleep(10);
            continue;
        }
		PipelineBusyGuard busyGuard;  // 音声合成・再生キューpushし終えるまで「処理中」を表明（全文終端の自動Stop誤判定防止）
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
				for (const PausedSegment& seg : splitOnPauseMarkers(correctedKana, settings.vvox.intonation)) {
					QByteArray segWav;
					QString segVvox;
					// CPU高負荷時などの一時的なVOICEVOX失敗で文を丸ごと飛ばさないよう、
					// 少し間隔を空けて同じ経路を再試行する。永久停止を避けるため最大3回。
					auto synthesizeWithRetry = [&](auto&& fn, const char* route) {
						for (int attempt = 1; attempt <= 3; ++attempt) {
							segWav.clear();
							segVvox.clear();
							if (fn() && !segWav.isEmpty())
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
					bool ok = vvEngine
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
					// 再生キューに追加（historyIndexを紐付け、チャンク単位反転用にoriginalText/rawOriginalText/chunkIdも保持）
					PlaybackEntry pbEntry(wavData, entry.lineNumber, playbackHistory.currentIndex(),
										  entry.originalText, entry.rawOriginalText, entry.chunkId);
					while (playbackQueue.full()) {
						if (PlayStateManager::instance().getPlayState() == PlayState::Stop ||
							PlayStateManager::instance().getPlayState() == PlayState::PreStop) {
							ttsQueue.clear();  // 不要なテキストは破棄
							runFlags.fetch_and(~Thread_Synth);
							return;  // 再生停止中なら抜ける
						}
						QThread::msleep(10);
					}
					playbackQueue.push(pbEntry);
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
				const PlaybackHistoryEntry previousHistory = playbackHistory.current();
				PlaybackHistoryEntry he;
				he.lineNumber   = entry.lineNumber;
				he.chunkId      = entry.chunkId;  // ★ 同一行内チャンク識別用
				he.originalText = entry.originalText;
				he.rawOriginalText = entry.rawOriginalText;  // ★数字読み変換前の原文
				he.mecabKana     = entry.mecabKana;
				he.mecabBaseForm = entry.mecabBaseForm;
				he.voicevoxKana  = entry.voicevoxKana;
				if (ProfileManager::instance().settings().other.misreadAutoCollectionEnabled)
					enqueueKnownMisreadOccurrence(he, previousHistory, entry.dbCorrected);
				playbackHistory.push(he);
				qDebug() << "[HistoryNav] push line=" << he.lineNumber << "text=" << he.originalText << "size=" << playbackHistory.size();
			}
			// 学習用ポスト処理が有効な場合だけ誤読峻別キューへ積む。
			// 通常のリアルタイム読み補正は、この処理より前ですでに完了している。
			if (ProfileManager::instance().settings().other.misreadPostProcessingEnabled) {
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
				aiAnalysisQueue.pushWait(aiEntry);  // 満杯なら Stop まで待機（ドロップしない）
			}
        }
    }
	runFlags.fetch_and(~Thread_Synth);
}
