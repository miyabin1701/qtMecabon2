#include "PreVoiceVoxAnalysisThread.h"
#include "VoiceVoxCoreWrapper.h"
#include "PlayState.h"
//#include "OpenJtalkEntry.h"
#include "Globals.h"
#include "profilemanager.h"
#include "KanaConverter.h"
#include "Jumanpp.h"
#include "PipelineWaitTrace.h"
#include "LongTokenNBest.h"
#include <QCoreApplication>
#include <QDebug>
#include <QProcess>
#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QtConcurrent>
#include <QFuture>
#include <QElapsedTimer>
#include <QDateTime>
#include <QMutex>

namespace {

void appendLongTokenAuditFile(const QString& line)
{
    // 補正値調整中のデバッグ採取専用。通常利用時はファイルI/Oを発生させない。
    if (!ProfileManager::instance().settings().other.showReadingLog) return;

    static QMutex mutex;
    QMutexLocker locker(&mutex);
    const QString dirPath = ProfileManager::misreadReportDir();
    if (!QDir().mkpath(dirPath)) return;
    QFile file(QDir(dirPath).filePath(QStringLiteral("long_token_audit.log")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    QTextStream stream(&file);
    stream.setEncoding(QStringConverter::Utf8);
    stream << QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"))
           << ' ' << line << '\n';
}

} // namespace

// juman_correct.txt をアプリフォルダからロードして返す（起動後初回のみ読み込み）
const QSet<QString>& jumanCorrectSet()
{
    static QSet<QString> s;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        // ハードコードデフォルト（ファイルがなくても機能する）
        s = { "方", "間", "中", "玉", "体", "生", "話", "日当", "後", "大分", "大技", "行っ", "様", "表", "民", "場", "見せ場", "国", "異" };
        QString path = QCoreApplication::applicationDirPath() + "/juman_correct.txt";
        QFile f(path);
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QTextStream in(&f);
            in.setEncoding(QStringConverter::Utf8);
            while (!in.atEnd()) {
                QString line = in.readLine().trimmed();
                if (line.isEmpty() || line.startsWith('#')) continue;
                s.insert(line);
            }
            qDebug() << "[JumanCorrect] loaded" << s.size() << "entries from" << path;
        } else {
            qDebug() << "[JumanCorrect] file not found, using defaults:" << path;
        }
    }
    return s;
}

PreVoiceVoxAnalysisThread::PreVoiceVoxAnalysisThread(QObject* parent)
    : QThread(parent)
{
}

#if 0
void PreVoiceVoxAnalysisThread::stop()
{
    PreVoiceVoxAnalysisThread = true;
}
#endif

void PreVoiceVoxAnalysisThread::onLinePlaybackStarted(int lineNumber)
{	emit linePlaybackStarted(lineNumber);
}

void PreVoiceVoxAnalysisThread::run()
{
    // --- DLLロードチェックと初期化 ---
    VoiceVoxCoreWrapper& wrapper = VoiceVoxCoreWrapper::instance();
	if (!wrapper.ensureInitialized()) {
		qWarning() << "VoiceVoxCoreWrapper: Failed to load DLL at startup";
		return;
	}
	int speakerId = ProfileManager::instance().settings().vvox.speakerId;
	bool useGpu = ProfileManager::instance().settings().vvox.useGpu;
	if (!wrapper.initialize(speakerId, useGpu)) {
//	if (!wrapper.initialize(-1, useGpu)) {
		qWarning() << "VoiceVoxCoreWrapper: Failed to initialize voicevox-core";
		return;
	}
	if (!m_fastTextThread || !m_fastTextThread->isRunning()) {
		if (m_fastTextThread) {
			delete m_fastTextThread;
			m_fastTextThread = nullptr;
		}
		m_fastTextThread = new FastTextThread();
		connect(m_fastTextThread, &QThread::finished, this, [=]() {
			m_fastTextThread->deleteLater();
			m_fastTextThread = nullptr;
		});
		connect(m_fastTextThread, &FastTextThread::linePlaybackStarted,
				this, &PreVoiceVoxAnalysisThread::onLinePlaybackStarted, Qt::QueuedConnection);
		m_fastTextThread->start();
	}
//	openjtalkQueue.clear();
	ttsQueue.clear();  // 不要なテキストは破棄

	runFlags.fetch_or(Thread_VoiceVox);
	PipelineWaitTrace inputWait("PreVoiceVox", "openjtalkQueue-empty");
	PipelineWaitTrace outputBackpressure("PreVoiceVox", "fastTextQueue-full");
	qint64 longTokenExamined = 0;
	qint64 longTokenAdopted = 0;
	qint64 longTokenNoAlternative = 0;
	qint64 longTokenCostRange = 0;
	qint64 longTokenNoLengthGain = 0;
	qint64 longTokenAuditCases = 0;
	qint64 longTokenBestWins = 0;
	qint64 longTokenSplitWins = 0;
	qint64 longTokenReranked = 0;
	auto logLongTokenSummary = [&]() {
		const QString line = QString("[LongTokenSummary] 検査=%1 / 置換=%2 / 長語監査=%3 / 長語1位=%4 / 分割1位=%5 / 再順位付け=%6 / 長語候補なし=%7 / コスト範囲外=%8 / 長さ利得なし=%9")
		              .arg(longTokenExamined).arg(longTokenAdopted)
		              .arg(longTokenAuditCases).arg(longTokenBestWins)
		              .arg(longTokenSplitWins).arg(longTokenReranked)
		              .arg(longTokenNoAlternative).arg(longTokenCostRange)
		              .arg(longTokenNoLengthGain);
		logQueue.push(line);
		appendLongTokenAuditFile(line);
	};
    while (true) {
        if (openjtalkQueue.empty()) {
			inputWait.setWaiting(true);
            // キューが空のときだけ Stop チェック
            auto currentState = PlayStateManager::instance().getPlayState();
            if (currentState == PlayState::Stop || currentState == PlayState::PreStop) {
                openjtalkQueue.clear();
                break;
            }
            QThread::msleep(10);
            continue;
        }
		inputWait.setWaiting(false);

        PreVoiceVoxEntry entry = openjtalkQueue.waitAndPop();
		if (!entry.isValid()) continue;
		PipelineBusyGuard busyGuard;  // 次段へpushし終えるまで「処理中」を表明（全文終端の自動Stop誤判定防止）

		// ★ predictKana の前に PreStop チェック（キューに多数残っていても速やかに抜ける）
		{
			auto s = PlayStateManager::instance().getPlayState();
			if (s == PlayState::Stop || s == PlayState::PreStop) {
				openjtalkQueue.clear();
				logLongTokenSummary();
				runFlags.fetch_and(~Thread_VoiceVox);
				return;
			}
		}

		qDebug() << "PreVoiceVoxAnalysisThread::run():" << entry.originalText << entry.mecabPosid;

		// VoiceVox/Juman++ と同時に、独立した tagger/lattice で N-best 長語彙候補を探索する。
		// 共有するのは読み取り専用の MeCab model だけで、通常解析の lattice には触れない。
		const QString nbestInput = QString(entry.originalText).remove(u' ');
		QElapsedTimer longTokenTotalTimer;
		longTokenTotalTimer.start();
		QFuture<LongTokenNBestResult> longTokenFuture = QtConcurrent::run([nbestInput]() {
			return selectLongTokenNBest(nbestInput, 20, 1500);
		});

		QString text = entry.originalText.trimmed();
		text = KanaConverter::convertNumericText(text);

		// Juman++で同形異音語補正（predictKanaと並行して実行）
		const QSet<QString>& homographSet = jumanCorrectSet();
		QStringList surfaces = entry.originalText.split(u' ', Qt::SkipEmptyParts);
		bool hasHomograph = false;
		for (int i = 0; i < surfaces.size(); ++i) {
			if (homographSet.contains(surfaces[i])) { hasHomograph = true; break; }
			// MeCab分割された隣接2語の結合形がhomographSetに登録されている場合も対象
			if (i + 1 < surfaces.size() && homographSet.contains(surfaces[i] + surfaces[i + 1]))
				{ hasHomograph = true; break; }
			// 隣接3語の結合形（例: 見+せ+場→見せ場）が登録されている場合も対象
			if (i + 2 < surfaces.size() && homographSet.contains(surfaces[i] + surfaces[i + 1] + surfaces[i + 2]))
				{ hasHomograph = true; break; }
		}
QFuture<QMap<QString, QStringList>> jumanFuture;
		if (hasHomograph) {
			// 前チャンク末尾を先頭に付加して文脈を与える
			// 例: チャンク「止めた。」単独では とどめ/とめる/やめる が判定困難
			//     前チャンク末尾「動きを」を付加→「動きを止めた。」として解析→正しくトメと判定
			QString jumanInput = entry.prevChunkTailSurface + surfaces.join(QString()).replace('\n', QString()).replace('\r', QString());
			jumanFuture = QtConcurrent::run([jumanInput]() {
				return getJumanppTokenMap(jumanInput);
			});
		}

		text = text.replace(" ", "");	// 語彙区切りの' 'で誤読が増えるので削除
if (text.isEmpty()) continue;

        // VoiceVoxで kana（分かち書き読み）取得
        QString kanaOutput;

        qDebug() << "predictKana START:" << text;

        QString kanaOutputRaw;
        QElapsedTimer predictTimer;
        predictTimer.start();
        if (!wrapper.predictKana(text, kanaOutput, &kanaOutputRaw)) {
            // predictKana失敗時にcontinueで丸ごと読み飛ばすと、「第40話」等の短い見出し行が
            // ログにも音声にも一切現れず「読み上げが消える」不具合になる（原因不明のまま報告されていた）。
            // MeCab読みにフォールバックしてチャンク自体は必ず後段へ流す。
            qWarning() << "VoiceVox kana prediction failed for line:" << entry.lineNumber
                       << "- falling back to MeCab kana:" << entry.mecabKana;
            kanaOutput = entry.mecabKana;
            kanaOutputRaw.clear();
        }
        if (predictTimer.elapsed() >= 10000) {
            logQueue.push(QString("[PipelineWait] predictKana %1ms line=%2 text=%3")
                          .arg(predictTimer.elapsed()).arg(entry.lineNumber).arg(text.left(40)));
        }
        qDebug() << "predictKana END:" << kanaOutput;

		// VoiceVox予測中に並列実行していた長語彙候補をここで合流する。
		// 明確な長語化がない場合は adopted=false となり、従来経路を完全に維持する。
		QElapsedTimer longTokenWaitTimer;
		longTokenWaitTimer.start();
		const LongTokenNBestResult longToken = longTokenFuture.result();
		++longTokenExamined;
		switch (longToken.outcome) {
		case LongTokenNBestResult::Outcome::Adopted:       ++longTokenAdopted; break;
		case LongTokenNBestResult::Outcome::NoAlternative: ++longTokenNoAlternative; break;
		case LongTokenNBestResult::Outcome::CostRange:     ++longTokenCostRange; break;
		case LongTokenNBestResult::Outcome::NoLengthGain:  ++longTokenNoLengthGain; break;
		}
		if (longToken.auditAvailable) {
			++longTokenAuditCases;
			const QString longPath = longToken.longestSurfaces.join(QStringLiteral("+"));
			const QString splitPath = longToken.splitSurfaces.join(QStringLiteral("+"));
			if (longToken.bestIsLongest) {
				++longTokenBestWins;
				const QString auditLine = QString("[LongTokenAudit] LONG_SELECTED / long=%1 / split=%2 / 余裕=%3")
				              .arg(longPath, splitPath)
				              .arg(longToken.splitCost - longToken.longestCost);
				logQueue.push(auditLine);
				appendLongTokenAuditFile(auditLine);
			} else {
				++longTokenSplitWins;
				const qint64 shortage = qMax<qint64>(0, longToken.longestCost - longToken.bestCost + 1);
				const bool rerankedToLongest = longToken.adopted
				    && longToken.surfaces == longToken.longestSurfaces;
				if (rerankedToLongest) ++longTokenReranked;
				const QString auditLine = QString("[LongTokenAudit] %1 / split=%2 / long=%3 / cost不足=%4 / 推奨追加補正=-%4以下")
				              .arg(rerankedToLongest ? QStringLiteral("RERANKED")
				                                     : QStringLiteral("SPLIT_SELECTED"),
				                   splitPath, longPath)
				              .arg(shortage);
				logQueue.push(auditLine);
				appendLongTokenAuditFile(auditLine);
			}
		}
		const qint64 longTokenWaitMs = longTokenWaitTimer.elapsed();
		if (longToken.adopted) {
			const QString before = entry.originalText;
			entry.originalText = longToken.surfaces.join(u' ');
			entry.mecabKana = longToken.readings.join(u' ');
			entry.mecabBaseForm = longToken.baseForms.join(u' ');
			entry.mecabPosid = longToken.posids;
			surfaces = longToken.surfaces;
			// predictKana はN-bestと並列で旧分割を基に完了しているため、その結果を
			// 残すとログ上だけ直って実際の発声が変わらない。採用したMeCab読みを
			// VoiceVox入力にも反映し、旧境界のアクセント列は再利用しない。
			kanaOutput = entry.mecabKana;
			kanaOutputRaw.clear();
			const QString fixLine = QString("[LongTokenFix] %1 -> %2 / cost差=%3 / total=%4ms / joinWait=%5ms")
			              .arg(before, entry.originalText)
			              .arg(longToken.adoptedCost - longToken.bestCost)
			              .arg(longTokenTotalTimer.elapsed())
			              .arg(longTokenWaitMs);
			logQueue.push(fixLine);
			appendLongTokenAuditFile(fixLine);
		}

		// Juman++結果でVoiceVox読みとMeCab読みを補正
		QStringList mecabKanas = entry.mecabKana.split(u' ');  // SkipEmptyParts禁止: ？→""等の空スロットを保持してsurfacesとインデックスを揃える
		const QString origMecabKana = entry.mecabKana;  // Juman++補正前の生MeCab読み（ログ用）

		// 実レポートで反復確認でき、表層だけで安全に限定できる読みを先に確定する。
		// origMecabKana は補正前のまま保持するため、FastTextThread側でも
		// 「既補正トークン」と判定され、旧tokenIndexのDB補正に上書きされない。
		bool lexicalReadingCorrected = false;
		for (int i = 0; i < surfaces.size() && i < mecabKanas.size(); ++i) {
			// 「今日使う分だけ」の数量・範囲を表す「分」はブン。
			if (surfaces[i] == QStringLiteral("分") && i + 1 < surfaces.size()
			    && surfaces[i + 1] == QStringLiteral("だけ")
			    && mecabKanas[i] != QStringLiteral("ブン")) {
				mecabKanas[i] = QStringLiteral("ブン");
				lexicalReadingCorrected = true;
				logQueue.push(QStringLiteral("  LexicalFix: 分 だけ→ブンダケ"));
			}
			// 慣用句「溜息を吐く」は「つく」。単独の「吐く」には適用しない。
			if (surfaces[i] == QStringLiteral("吐い") && i >= 2
			    && surfaces[i - 2] == QStringLiteral("溜息")
			    && surfaces[i - 1] == QStringLiteral("を")
			    && mecabKanas[i] != QStringLiteral("ツイ")) {
				mecabKanas[i] = QStringLiteral("ツイ");
				lexicalReadingCorrected = true;
				logQueue.push(QStringLiteral("  LexicalFix: 溜息 を 吐い→タメイキヲツイ"));
			}
			// 汚染辞書により名詞「食べに（ショクベニ）」が選ばれた場合の防御。
			if (surfaces[i] == QStringLiteral("食べに")
			    && mecabKanas[i] == QStringLiteral("ショクベニ")) {
				mecabKanas[i] = QStringLiteral("タベニ");
				lexicalReadingCorrected = true;
				logQueue.push(QStringLiteral("  LexicalFix: 食べに ショクベニ→タベニ"));
			}
			// 報告例「丸い水の玉」。水＋の全般には広げず対象表現に限定する。
			if (surfaces[i] == QStringLiteral("水") && i + 2 < surfaces.size()
			    && surfaces[i + 1] == QStringLiteral("の")
			    && surfaces[i + 2] == QStringLiteral("玉")
			    && mecabKanas[i] != QStringLiteral("ミズ")) {
				mecabKanas[i] = QStringLiteral("ミズ");
				lexicalReadingCorrected = true;
				logQueue.push(QStringLiteral("  LexicalFix: 水 の 玉→ミズノタマ"));
			}
			// MeCabが「一」「家」に分けても、連続表記「一家」は常にイッカ。
			if (surfaces[i] == QStringLiteral("一") && i + 1 < surfaces.size()
			    && i + 1 < mecabKanas.size() && surfaces[i + 1] == QStringLiteral("家")) {
				mecabKanas[i] = QStringLiteral("イッカ");
				mecabKanas[i + 1].clear();
				lexicalReadingCorrected = true;
				logQueue.push(QStringLiteral("  LexicalFix: 一 家→イッカ"));
				++i;
				continue;
			}
			// 独立語「他」+格助詞「に」は「ほかに」。音読みタは複合語側に限定する。
			if (surfaces[i] == QStringLiteral("他") && i + 1 < surfaces.size()
			    && surfaces[i + 1] == QStringLiteral("に")
			    && mecabKanas[i] != QStringLiteral("ホカ")) {
				mecabKanas[i] = QStringLiteral("ホカ");
				lexicalReadingCorrected = true;
				logQueue.push(QStringLiteral("  LexicalFix: 他 に→ホカニ"));
			}
		}
		if (lexicalReadingCorrected) {
			entry.mecabKana = mecabKanas.join(u' ');
			kanaOutput = entry.mecabKana;
			kanaOutputRaw.clear();
		}

		// VoiceVoxがスペース区切りで返さなかった（単一ブロック）場合の補正:
		// surfacesが複数あるのにvvPartsが1つの場合でも、
		// VoiceVoxの結果がMeCab読みの単純結合と一致する場合は正常（例: "ヤメタ"="ヤメ"+"タ"）→フォールバック不要
		// 一致しない場合のみMeCab読みに差し替え（例: "コオイダンガン" vs MeCab"タカイ ダンガン"）
		{
			QStringList vvCheck = kanaOutput.trimmed().split(u' ', Qt::SkipEmptyParts);
			// 有効なMeCab読みトークン数（句読点等の空スロットを除く）
			int validMecab = 0;
			QString mecabJoined;
			for (const QString& k : mecabKanas) {
				if (!k.isEmpty() && k != QStringLiteral("ンテウト") && k != QStringLiteral("ンテク")) {
					++validMecab;
					mecabJoined += k;
				}
			}
			if (vvCheck.size() == 1 && validMecab > 1) {
				// VoiceVox単一トークンがMeCab読みの結合と一致 → VoiceVoxが正しい（スペースを入れるだけ）
				if (vvCheck.first() == mecabJoined) {
					kanaOutput = mecabKanas.join(u' ');
					qDebug() << "predictKana split (VV==MeCab concat):" << kanaOutput;
				} else {
					// 読みが全く異なる → MeCab読みに差し替え
					kanaOutput = mecabKanas.join(u' ');
					qDebug() << "predictKana fallback to MeCab kana:" << kanaOutput;
				}
			}
		}

		if (hasHomograph && jumanFuture.isValid()) {
			QElapsedTimer jumanResultTimer;
			jumanResultTimer.start();
			QMap<QString, QStringList> jumanMap = jumanFuture.result();
			if (jumanResultTimer.elapsed() >= 10000) {
				logQueue.push(QString("[PipelineWait] playback Juman結果待ち %1ms line=%2 text=%3")
				              .arg(jumanResultTimer.elapsed()).arg(entry.lineNumber).arg(text.left(40)));
			}
			QStringList vvParts = kanaOutput.trimmed().split(u' ', Qt::SkipEmptyParts);
			for (int i = 0; i < surfaces.size() && i < mecabKanas.size(); ++i) {
				// MeCabとJuman++でトークン境界が異なる場合に対応
				// 例: MeCab「行っ」+「た」→ Juman++「行った」
				// 例: MeCab「大」+「技」→ Juman++「大技」
				// 例: MeCab「見」+「せ」+「場」→ Juman++「見せ場」
				// まず単体で検索、なければ次トークンと結合して検索（2トークン→3トークンの順）
				QString jumanKey = surfaces[i];
				QString combinedJumanReading;
				int combinedCount = 1;
				if (homographSet.contains(surfaces[i])) {
					// 単体マッチ優先、なければcombined
					if (!jumanMap.contains(jumanKey) && i + 1 < surfaces.size()) {
						QString combined2 = surfaces[i] + surfaces[i + 1];
						if (jumanMap.contains(combined2)) {
							jumanKey = combined2;
							combinedCount = 2;
						} else if (i + 2 < surfaces.size()) {
							QString combined3 = combined2 + surfaces[i + 2];
							if (jumanMap.contains(combined3)) {
								jumanKey = combined3;
								combinedCount = 3;
							}
						}
					}
				} else if (i + 1 < surfaces.size()) {
					// combined2/combined3がhomographSetに登録されている場合のみ補正対象
					// （登録なしでcombinedマッチすると無関係な語が誤補正される）
					QString combined2 = surfaces[i] + surfaces[i + 1];
					if (homographSet.contains(combined2) && jumanMap.contains(combined2)) {
						jumanKey = combined2;
						combinedCount = 2;
					} else if (homographSet.contains(combined2)
					           && jumanMap.contains(surfaces[i])
					           && jumanMap.contains(surfaces[i + 1])
					           && !jumanMap.value(surfaces[i]).isEmpty()
					           && !jumanMap.value(surfaces[i + 1]).isEmpty()) {
						// 登録された結合表記をJuman++も2語へ分ける場合がある。
						// 例: MeCab「強い/られる」、Juman++「強い(シイ)/られる」。
						// 各語の読みを連結し、combined2補正として扱う。
						jumanKey = combined2;
						combinedCount = 2;
						combinedJumanReading = jumanMap.value(surfaces[i]).first()
						                     + jumanMap.value(surfaces[i + 1]).first();
					} else if (i + 2 < surfaces.size() &&
					           homographSet.contains(combined2 + surfaces[i + 2]) &&
					           jumanMap.contains(combined2 + surfaces[i + 2])) {
						jumanKey = combined2 + surfaces[i + 2];
						combinedCount = 3;
					} else {
						continue;
					}
				} else {
					continue;
				}
				if (combinedJumanReading.isEmpty() && !jumanMap.contains(jumanKey)) continue;

				QStringList jumanReadings = combinedJumanReading.isEmpty()
					? jumanMap.value(jumanKey)
					: QStringList{combinedJumanReading};
				if (jumanReadings.isEmpty()) continue;
				QString jumanReading = jumanReadings.first();
				// 「飛空場」は航空施設を表す複合語で「ヒクウジョウ」。
				// 後続が「へ」等の場合にJuman++が単独語の「場=バ」を返しても、
				// 直前語との複合条件を優先する。
				if (surfaces[i] == QStringLiteral("場") && i > 0
				    && surfaces[i - 1] == QStringLiteral("飛空")) {
					jumanReading = QStringLiteral("ジョオ");
				}
				// 「間を持たせる」は、会話などの空白をつなぐという意味の慣用句で「マ」。
				// Juman++が期間を表す「アイダ」と誤判定することがあり、「間」は
				// homographSetでJuman++優先のためVoiceVoxの正しい「マ」まで上書きしてしまう。
				// 活用形（持たせる／持たせた等）も同じ語幹で判定し、ここで読みを確定する。
				if (surfaces[i] == QStringLiteral("間") && i + 2 < surfaces.size()
				    && surfaces[i + 1] == QStringLiteral("を")
				    && surfaces[i + 2].startsWith(QStringLiteral("持たせ"))) {
					jumanReading = QStringLiteral("マ");
				}
				// 「中から」は内部を表す「ナカから」。Juman++が音読み「チュウ」を返す
				// 場合があるため、直後が格助詞「から」ならMeCabのナカを維持する。
				if (surfaces[i] == QStringLiteral("中") && i + 1 < surfaces.size()
				    && surfaces[i + 1] == QStringLiteral("から")) {
					jumanReading = QStringLiteral("ナカ");
				}
				// 話数・エピソードを表す接尾的な「話」は「ワ」。JMdictと現行CSVで
				// 「全話・各話・閑話・終話」および数詞+話を確認済み。Juman++は
				// 分割された単独の「話」を「ハナシ」と解析し、VoiceVoxの正しい読みを
				// 上書きするため、安全に判定できる直前表層だけここで「ワ」に確定する。
				// 「昔話・裏話・長話」等の「バナシ」はこの条件に含めない。
				if (surfaces[i] == QStringLiteral("話")) {
					QString prevSurface = (i > 0) ? surfaces[i - 1] : entry.prevChunkTailSurface;
					static const QSet<QString> waPrefixes = {
						QStringLiteral("最終"), QStringLiteral("全"), QStringLiteral("各"),
						QStringLiteral("閑"), QStringLiteral("終")
					};
					const QString kanjiNumerals = QStringLiteral("〇零一二三四五六七八九十百千万億兆壱弐参拾");
					bool isNumeric = !prevSurface.isEmpty();
					for (const QChar ch : prevSurface) {
						if (!ch.isDigit() && !kanjiNumerals.contains(ch)) {
							isNumeric = false;
							break;
						}
					}
					if (waPrefixes.contains(prevSurface) || isNumeric)
						jumanReading = QStringLiteral("ワ");
				}
				// 国：Juman++の結果は同一チャンク内で「国」が複数回出現すると
				// surface単位でしか読みを保持しないため、常に最初の出現の読みしか
				// 取得できない（例:「連合国」→コクの後、単独の「国」も誤ってコクになる）。
				// この語は音読み複合語（連合国・先進国等、直前が漢字で終わる）ならコク、
				// 独立した名詞（珍しい国、この国等、直前がひらがな等で終わる）ならクニ、
				// という表記上の規則性で機械的に判定できるため、Juman++の結果に頼らず
				// 直前文字種別から直接読みを決定する。
				if (surfaces[i] == "国") {
					QString prevTail = (i > 0) ? surfaces[i - 1] : entry.prevChunkTailSurface;
					// JMdictで同一表記にコク／クニ（またはグニ）の複数読みがある語は、
					// 前置語だけで確定せずMeCab/VoiceVoxの文脈判定を維持する。
					static const QSet<QString> ambiguousCountryPrefixes = {
						QStringLiteral("北"), QStringLiteral("外"), QStringLiteral("韓"),
						QStringLiteral("皇"), QStringLiteral("靖"), QStringLiteral("奴"),
						QStringLiteral("現"), QStringLiteral("日出")
					};
					if (ambiguousCountryPrefixes.contains(prevTail)) continue;
					// JMdictで読みがクニ／グニに一意だった複合語。漢字＋国を一律コクに
					// すると「島国・山国・雪国・我国・唐国・御国」を壊すため先に保護する。
					// 北国・外国・韓国・皇国・靖国等は複数読みがあるので含めない。
					static const QSet<QString> guniCompoundPrefixes = {
						QStringLiteral("島"), QStringLiteral("山"), QStringLiteral("雪")
					};
					static const QSet<QString> kuniCompoundPrefixes = {
						QStringLiteral("我"), QStringLiteral("唐"), QStringLiteral("御")
					};
					QChar prevLastChar = prevTail.isEmpty() ? QChar() : prevTail.back();
					bool prevIsKanji = !prevLastChar.isNull() &&
						prevLastChar.unicode() >= 0x4E00 && prevLastChar.unicode() <= 0x9FFF;
					// 「ニホン国」のようにカタカナ表記の国名（作中の異世界的表記揺れ）＋「国」も
					// 「日本国」と同じ音読み複合語のためコク。直前文字種別だけでは拾えない例外。
					bool prevIsKatakanaCountryName = (prevTail == QStringLiteral("ニホン"));
					if (guniCompoundPrefixes.contains(prevTail))
						jumanReading = QStringLiteral("グニ");
					else if (kuniCompoundPrefixes.contains(prevTail))
						jumanReading = QStringLiteral("クニ");
					else
						jumanReading = (prevIsKanji || prevIsKatakanaCountryName)
							? QStringLiteral("コク") : QStringLiteral("クニ");
				}
				// 札：JMdictでサツに一意だった複合語の前置語だけサツ、それ以外はフダ。
				// お札・出札・手札・落札・高札等は複数読みがあるため固定しない。
				if (surfaces[i] == "札") {
					QString prevTail = (i > 0) ? surfaces[i - 1] : entry.prevChunkTailSurface;
					// 同一表記にサツ／フダの両方がある語は前置語だけで固定しない。
					static const QSet<QString> ambiguousFudaPrefixes = {
						QStringLiteral("お"), QStringLiteral("御"), QStringLiteral("出"),
						QStringLiteral("利"), QStringLiteral("手"), QStringLiteral("落"),
						QStringLiteral("門"), QStringLiteral("高")
					};
					if (ambiguousFudaPrefixes.contains(prevTail)) continue;
					static const QSet<QString> satsuCompoundPrefixes = {
						QStringLiteral("円"), QStringLiteral("改"), QStringLiteral("入"),
						QStringLiteral("応"), QStringLiteral("開"), QStringLiteral("検"),
						QStringLiteral("新"), QStringLiteral("旧"), QStringLiteral("万"),
						QStringLiteral("ドル"), QStringLiteral("偽"), QStringLiteral("表"),
						QStringLiteral("鑑")
					};
					static const QSet<QString> fudaCompoundPrefixes = {
						QStringLiteral("値"), QStringLiteral("切り"), QStringLiteral("切"),
						QStringLiteral("名"), QStringLiteral("山"), QStringLiteral("守り"),
						QStringLiteral("守"), QStringLiteral("引き"), QStringLiteral("引"),
						QStringLiteral("張り"), QStringLiteral("張"), QStringLiteral("役"),
						QStringLiteral("持ち"), QStringLiteral("持"), QStringLiteral("捨て"),
						QStringLiteral("捨"), QStringLiteral("掛け"), QStringLiteral("数"),
						QStringLiteral("木"), QStringLiteral("株"), QStringLiteral("棟"),
						QStringLiteral("正"), QStringLiteral("番号"), QStringLiteral("種"),
						QStringLiteral("空"), QStringLiteral("立て"), QStringLiteral("立"),
						QStringLiteral("素"), QStringLiteral("組"), QStringLiteral("絵"),
						QStringLiteral("花"), QStringLiteral("荷"), QStringLiteral("読み"),
						QStringLiteral("読"), QStringLiteral("質"), QStringLiteral("赤"),
						QStringLiteral("辻"), QStringLiteral("迷子"), QStringLiteral("送り"),
						QStringLiteral("雨"), QStringLiteral("青"), QStringLiteral("香"),
						QStringLiteral("駒"), QStringLiteral("鬼"), QStringLiteral("黒")
					};
					if (satsuCompoundPrefixes.contains(prevTail))
						jumanReading = QStringLiteral("サツ");
					else if (fudaCompoundPrefixes.contains(prevTail))
						jumanReading = QStringLiteral("フダ");
				}
				// 角：カク/カド/ツノの3読みが同一品詞（名詞,一般）で競合しており文脈依存の
				// 判別は困難なため通常はJuman++補正を適用しない（Juman++自体もこの語は
				// 常にカドを返す＝信頼できない）。ただし「角」がチャンク末尾（句点直前・
				// 文末）に単独で現れると、MeCabが稀に名詞3候補ではなく形容詞「角い」の
				// 活用形（ガル接続、posid=10）に誤解析することがあり、これは正当な読みが
				// 存在しない完全な誤り（3読みの選択問題とは別種のバグ）。この場合のみ
				// 名詞読み（ツノ）へ機械的に補正する。posid=10以外（名詞側の3択）は
				// 判別できないため一切手を加えない。
				if (surfaces[i] == "角") {
					bool isAdjMisparse = (i < entry.mecabPosid.size() && entry.mecabPosid[i] == 10);
					if (!isAdjMisparse) continue;
					jumanReading = QStringLiteral("ツノ");
				}
				// combinedCount>1 の場合は MeCab 読みも結合トークン分を結合して比較・補正
				QString mecabReading = mecabKanas[i];
				for (int c = 1; c < combinedCount; ++c) {
					if (i + c < mecabKanas.size()) mecabReading += mecabKanas[i + c];
				}
				if (jumanReading == mecabReading) continue;
				// 「開ける」をMeCabがアケと選んでいる場合はその読みを維持する。
				// Juman++のヒラケは「道が開ける」等には正しいが、「扉を開ける」等の
				// 他動詞用法まで表層単位で上書きするため、正しい1-bestを壊さない。
				if (surfaces[i] == QStringLiteral("開け")
				    && mecabReading.startsWith(QStringLiteral("アケ"))
				    && jumanReading.startsWith(QStringLiteral("ヒラケ"))) {
					logQueue.push(QStringLiteral("  Juman++fix skip: 開け アケを維持"));
					continue;
				}
				// 「一目で分かる／分かる」は一見しただけで、の意なのでヒトメ。
				// Juman++の熟語読みイチモクによる上書きを限定的に防ぐ。
				const int afterJumanKey = i + combinedCount;
				if (jumanKey == QStringLiteral("一目")
				    && afterJumanKey + 1 < surfaces.size()
				    && surfaces[afterJumanKey] == QStringLiteral("で")
				    && (surfaces[afterJumanKey + 1].startsWith(QStringLiteral("分か"))
				        || surfaces[afterJumanKey + 1].startsWith(QStringLiteral("わか")))) {
					jumanReading = QStringLiteral("ヒトメ");
				}
				// 「〜て／で行った」は「行く」の移動・継続用法でイッタ。
				// Juman++が結合形「行った」を「行う」の過去形（オコナッタ）と
				// 誤判定しても、正しいMeCab/N-best読みを上書きしない。
				// 「処理を行った」等は直前が「て／で」ではないため対象外。
				if (surfaces[i] == QStringLiteral("行っ")
				    && mecabReading.startsWith(QStringLiteral("イッ"))
				    && i > 0
				    && (surfaces[i - 1] == QStringLiteral("て")
				        || surfaces[i - 1] == QStringLiteral("で"))) {
					continue;
				}
				// 様：人名接尾（サマ）としてのMeCab読みを優先、Juman++補正をスキップ
				// ヴァン様など改行分断でインデックスズレが起きてもサマを保護する
				if (surfaces[i] == "様") continue;
				// 体：MeCabが助数詞タイと判定済みならJuman++のカラダ補正をスキップ
				if (surfaces[i] == "体" && mecabReading == "タイ") continue;
				// 体：Juman++がタイ（助数詞）と誤判定した場合の防御。
				// タイ（助数詞）は直前が数詞（例:57体）のときのみ正当なので、
				// 直前が数詞でなければJuman++の補正を却下しMeCabの読み（通常カラダ）を維持する。
				// 例:「大きな体が」でJuman++が文脈を誤ってタイと解析するケースを防ぐ。
				if (surfaces[i] == "体" && jumanReading == "タイ" && mecabReading != "タイ") {
					int prevIdx = i - 1;
					bool prevIsNumeral = (prevIdx >= 0 && prevIdx < entry.mecabPosid.size()
					                      && entry.mecabPosid[prevIdx] == 48);  // 名詞,数
					if (!prevIsNumeral) continue;
				}
				// 方：次トークンが「が」、直前トークンが「の」、または直前が指示語(この/その/あの/どの)
				// 以外で次トークンが「の」のとき、または直前が「た」（動詞タ形連体：〜した方に）で
				// 次トークンが「に」のときは ホウ（種類・方向）として Juman++ のカタ補正をスキップ。
				// 「〜の方が」「〜の方に」「〜の方へ」→ ホウ、「知られた方の(パーティー)」→ ホウ、
				// 「示した方に」「向いた方に」（〜した方向に、の意）→ ホウ、
				// 「尖っている方」「尖った方」→ ホウ（物の側・端）、
				// 「応援していただける方は」「この方の」→ カタ（Juman++補正を適用）
				if (surfaces[i] == "方" && mecabReading == "ホオ") {
					bool nextIsGa = (i + 1 < surfaces.size() && surfaces[i + 1] == "が");
					bool prevIsNo = (i - 1 >= 0 && surfaces[i - 1] == "の");
					bool nextIsNo = (i + 1 < surfaces.size() && surfaces[i + 1] == "の");
					bool prevIsDemonstrative = (i - 1 >= 0 &&
						(surfaces[i - 1] == "この" || surfaces[i - 1] == "その" ||
						 surfaces[i - 1] == "あの" || surfaces[i - 1] == "どの"));
					bool prevIsTa = (i - 1 >= 0 && surfaces[i - 1] == "た");
					bool nextIsNi = (i + 1 < surfaces.size() && surfaces[i + 1] == "に");
					// 「〜ている方」は人物用法もあるため一般化せず、物の端を表す
					// 「尖っている／尖った方」だけを明示的にホウへ分類する。
					bool isPointedSide =
						(i >= 3 && surfaces[i - 3].startsWith("尖っ")
						 && surfaces[i - 2] == "て" && surfaces[i - 1] == "いる")
						|| (i >= 2 && surfaces[i - 2].startsWith("尖っ")
						    && surfaces[i - 1] == "た");
					// 「他の方」（他人・別の人物の意）は「の方が」パターンに一致してもカタが正解
					// 例：「他の方が使ったとして」
					bool prevPrevIsHoka = (i - 2 >= 0 && surfaces[i - 2] == "他" && prevIsNo);
					// 「全ての方／すべての方／皆の方」は方向ではなく、人物全員を指すカタ。
					// 例：「全ての方に返事は出来ない」。一般の「〜の方に」は方向用法も
					// 多いため、この人物集合語だけを限定的な例外として扱う。
					bool prevPrevIsPersonCollective = (i - 2 >= 0 && prevIsNo
						&& (surfaces[i - 2] == QStringLiteral("全て")
							|| surfaces[i - 2] == QStringLiteral("すべて")
							|| surfaces[i - 2] == QStringLiteral("皆")));
					if (!prevPrevIsHoka && !prevPrevIsPersonCollective &&
					    (nextIsGa || prevIsNo || (nextIsNo && !prevIsDemonstrative)
					    || (prevIsTa && nextIsNi) || isPointedSide)) continue;
				}
				// 方：MeCabが既にカタ（人物）と判定済みの場合、Juman++が文脈を考慮せず
				// ホウ（種類・方向）に誤補正することがある（例：「次の方、ビックリ」で
				// MeCab自体は文全体のコストから正しくカタを解析しているのに、Juman++が
				// 「の方」だけを見てホウと誤判定し上書きしてしまう）。
				// 「の方が」「の方に」「の方へ」のように後続に方向・比較の助詞が続く場合、
				// または「〜した方に」（〜した方向に、の意）の場合のみ真にホウの可能性が
				// あるためJuman++補正を適用し、それ以外（「次の方、」「どの方も」等の
				// 人物指示用法）はMeCabのカタを維持する。
				if (surfaces[i] == "方" && mecabReading == "カタ" && jumanReading == "ホオ") {
					bool nextIsGaNiHe = (i + 1 < surfaces.size() &&
						(surfaces[i + 1] == "が" || surfaces[i + 1] == "に" || surfaces[i + 1] == "へ"));
					bool prevIsTa = (i - 1 >= 0 && surfaces[i - 1] == "た");
					bool nextIsNi = (i + 1 < surfaces.size() && surfaces[i + 1] == "に");
					if (!nextIsGaNiHe && !(prevIsTa && nextIsNi)) continue;
				}
				// 間：「間の抜け」「間が抜け」（間抜け＝愚か・うっかりの意）、
				// 「間もない」（〜してから時間が経っていない、の意）はマ固定、
				// Juman++のアイダ補正をスキップ（Juman++はこの慣用句を時相名詞アイダと誤判定する）
				if (surfaces[i] == "間" && mecabReading == "マ") {
					bool isManukeContext = (i + 2 < surfaces.size()
						&& (surfaces[i + 1] == "の" || surfaces[i + 1] == "が")
						&& surfaces[i + 2].startsWith("抜け"));
					bool isMamonaiContext = (i + 2 < surfaces.size()
						&& surfaces[i + 1] == "も"
						&& surfaces[i + 2].startsWith("ない"));
					// 「応接の間」「茶の間」「床の間」「謁見の間」等、部屋を表す名詞＋の＋間はマ固定
					// （「食事の間に」のような期間用法のアイダとは異なり、直前が特定の
					// 部屋関連名詞の場合は名詞そのもの＝部屋の意）
					bool isRoomContext = (i >= 2 && surfaces[i - 1] == "の"
						&& (surfaces[i - 2] == "応接" || surfaces[i - 2] == "茶"
							|| surfaces[i - 2] == "床" || surfaces[i - 2] == "仏"
							|| surfaces[i - 2] == "居" || surfaces[i - 2] == "客"
							|| surfaces[i - 2] == "謁見"));
					if (isManukeContext || isMamonaiContext || isRoomContext) continue;
				}
				// 間：「七日間」「なのか間」等、日数＋間（期間を表す複合語）はMeCabの
				// 生読みカンが正しく、Juman++がアイダ（区切り・隔たりの意の名詞用法）に
				// 誤補正することがあるためスキップする。
				if (surfaces[i] == "間" && mecabReading == "カン" && jumanReading == "アイダ") {
					QString prevSurf = (i > 0) ? surfaces[i - 1] : entry.prevChunkTailSurface;
					static const QStringList kDayCountWords = {
						"ついたち", "ふつか", "みっか", "よっか", "いつか", "むいか",
						"なのか", "ようか", "ここのか", "とおか", "はつか"
					};
					bool prevIsDayCount = prevSurf.endsWith("日") || kDayCountWords.contains(prevSurf);
					if (prevIsDayCount) continue;
				}
				// 行っ：MeCabが既に行く(イッ)と判定済みならJuman++の行う(オコナッ)誤補正をスキップ。
				// 当初はposid=33(動詞,非自立、「出て行った」等の方向補助用法)限定だったが、
				// 「行ってくる」（posid=31、動詞,自立の主動詞用法）でもJuman++が同様にオコナッテと
				// 誤判定することが判明（実機検証: jumanpp_v2.exe単体でも再現、ガーベジ入力起因ではない）。
				// 行う(オコナウ)は補助動詞用法を持たない（自立用法のみ）ため、posidに関わらず
				// MeCab自身がイッと解析済みなら常にそちらが正しい。
				if (surfaces[i] == "行っ" && jumanReading.startsWith("オコナ")
				    && mecabReading == QStringLiteral("イッ")) continue;

				// VoiceVox仲裁: MeCab≠Juman++の場合、VoiceVoxがどちらに近いかで判断
				// VoiceVoxがmecabReadingを含む → MeCabが正しい → Juman++補正をスキップ
				// VoiceVoxがjumanReadingを含む（またはmecabReadingを含まない）→ Juman++を適用
				// combinedCount>1（複数トークン結合マッチ）の場合はVoiceVoxが複合語を認識できないため仲裁スキップ
				// homographSet に明示登録されている surface は Juman++ を無条件優先（VoiceVox仲裁スキップ）
				// 例: 止め（とめる/やめる）は VoiceVox も文脈によって誤読するため仲裁不可
				// 金：Juman++自身が文中の文脈判定を誤り、カネが正しい場面でキンを返すことがある
				// （例:「金を集めて」「少なくない金まで」）。止め等と異なりVoiceVoxは概ね正しく
				// カネ/キンを判別できるため、金だけは無条件優先せずVoiceVox仲裁を有効にする。
				// 生：「とりあえず、生」（生ビールの意）等でJuman++がナマを文脈誤判定しセイを返す
				// ことがある一方、VoiceVoxは概ねナマ/セイを正しく判別できるため、金と同様に
				// 無条件優先せずVoiceVox仲裁を有効にする。
				bool skipVvArbitration = homographSet.contains(surfaces[i])
					&& surfaces[i] != QStringLiteral("金") && surfaces[i] != QStringLiteral("生");
				if (!skipVvArbitration && combinedCount == 1 && mecabReading.length() >= 2) {
					bool vvHasMecab  = std::any_of(vvParts.begin(), vvParts.end(),
						[&](const QString& p){ return p.contains(mecabReading); });
					bool vvHasJuman  = std::any_of(vvParts.begin(), vvParts.end(),
						[&](const QString& p){ return p.contains(jumanReading); });
					// VoiceVoxがjumanReadingの末尾部分（mecabReading）のみ返している場合はJuman++を適用
					// 例: 入る MeCab=イル, Juman++=ハイル, VoiceVox=イル → ハイル.endsWith(イル) → 補正する
					bool vvIsShortJuman = std::any_of(vvParts.begin(), vvParts.end(),
						[&](const QString& p){ return jumanReading.endsWith(p) && p != jumanReading; });
					if (vvHasMecab && !vvHasJuman && !vvIsShortJuman) {
						qDebug() << "Jumanpp skip (VoiceVox agrees MeCab):" << surfaces[i]
						         << mecabReading << "!=" << jumanReading;
						if (ProfileManager::instance().settings().other.showReadingLog)
							logQueue.push(QString("  Juman++skip: %1 %2→%3(VV仲裁)")
								.arg(surfaces[i], mecabReading, jumanReading));
						continue;
					}
				}

				// VoiceVoxのkanaでMeCab読みを含む箇所をJuman++読みで置き換える
				// skipVvArbitration=true（homographSet明示登録）の場合はJuman++が正しいと確定済みなので短い読みでも置換を試みる
				if (mecabReading.length() >= 3 || skipVvArbitration) {
					bool replaced = false;
					for (QString& part : vvParts) {
						if (part.contains(mecabReading)) { part.replace(mecabReading, jumanReading); replaced = true; break; }
					}
					// combinedCount>1 の場合: vvPartsが分割されている（例: ["ヤメ","タ"]）ので隣接2/3パーツ結合で検索
					if (!replaced && combinedCount >= 2) {
						for (int vi = 0; vi + 1 < vvParts.size(); ++vi) {
							QString joined2 = vvParts[vi] + vvParts[vi + 1];
							if (joined2 == mecabReading) {
								vvParts[vi] = jumanReading;
								vvParts.removeAt(vi + 1);
								replaced = true;
								break;
							}
							if (combinedCount >= 3 && vi + 2 < vvParts.size()) {
								QString joined3 = joined2 + vvParts[vi + 2];
								if (joined3 == mecabReading) {
									vvParts[vi] = jumanReading;
									vvParts.removeAt(vi + 2);
									vvParts.removeAt(vi + 1);
									replaced = true;
									break;
								}
							}
						}
						// 上記のいずれでも置換できなかった場合、VoiceVoxのアクセント記号（_/'）が
						// mecabReadingの途中に挟まっていて単純contains()/完全一致が失敗した可能性がある
						// （例:「大掃除」でmecabReading="ダイソオジ"に対しVoiceVox生読みが
						// 「ダイソ'オジオ」とアクセント核の'を挟んで返るため通常のcontains()は不一致になる）。
						// 記号を無視した位置合わせで再走査し、見つかった範囲（記号込み）をjumanReadingで置換する。
						if (!replaced && !mecabReading.isEmpty()) {
							for (QString& part : vvParts) {
								int ti = 0;
								int matchStart = -1;
								for (int pi = 0; pi < part.size(); ++pi) {
									const QChar c = part.at(pi);
									if (c == QLatin1Char('_') || c == QLatin1Char('\'')) continue;
									if (c == mecabReading.at(ti)) {
										if (ti == 0) matchStart = pi;
										if (++ti == mecabReading.size()) {
											part.replace(matchStart, pi - matchStart + 1, jumanReading);
											replaced = true;
											break;
										}
									} else if (c == mecabReading.at(0)) {
										ti = 1;
										matchStart = pi;
									} else {
										ti = 0;
										matchStart = -1;
									}
								}
								if (replaced) break;
							}
						}
					}
				}
				// FastTextThreadのMeCabパスでも正しい読みが使われるよう mecabKana も補正
				mecabKanas[i] = jumanReading;
				for (int c = 1; c < combinedCount; ++c) {
					if (i + c < mecabKanas.size()) mecabKanas[i + c].clear();
				}
				qDebug() << "Jumanpp correction:" << jumanKey << mecabReading << "->" << jumanReading;
				if (ProfileManager::instance().settings().other.showReadingLog)
					logQueue.push(QString("  Juman++fix: %1 %2→%3")
						.arg(surfaces[i], mecabReading, jumanReading));
			}
			kanaOutput = vvParts.join(u' ');
		}

        // fasttext用エントリを構築（wavは生成しない）
        FastTextEntry fentry;
        fentry.chunkId = entry.chunkId;         // ★ chunkId を引き継ぐ
        fentry.lineNumber = entry.lineNumber;
        fentry.prevChunkTailPosid = entry.prevChunkTailPosid;
        fentry.prevChunkTailSurface = entry.prevChunkTailSurface;
        fentry.originalText = entry.originalText;
        fentry.rawOriginalText = entry.rawOriginalText;  // ★数字読み変換前の原文
        fentry.mecabKana     = mecabKanas.join(u' ');  // Juman++補正済み
        fentry.origMecabKana = origMecabKana;          // Juman++補正前（ログ用）
        fentry.mecabBaseForm = entry.mecabBaseForm;
        fentry.mecabPosid = entry.mecabPosid;
        fentry.longTokenNBestAdopted = longToken.adopted;
        fentry.voicevoxKana    = kanaOutput.trimmed();
        fentry.voicevoxKanaRaw = kanaOutputRaw.trimmed();  // _/'記号付き生カナ
        if (hasHomograph && jumanFuture.isValid())
            fentry.jumanMap = jumanFuture.result();  // Juman++結果を引き継ぐ（AnalysisThreadで再利用）
        fentry.correctedKana = QString();  // まだ未補正
        fentry.wavData = nullptr;          // wav は未生成

		while (fastTextQueue.full()) {
			outputBackpressure.setWaiting(true);
			if (PlayStateManager::instance().getPlayState() == PlayState::Stop ||
				PlayStateManager::instance().getPlayState() == PlayState::PreStop) {
				openjtalkQueue.clear();
				logLongTokenSummary();
				runFlags.fetch_and(~Thread_VoiceVox);
				return;  // 再生停止中なら抜ける
			}
			QThread::msleep(10);
		}
		outputBackpressure.setWaiting(false);
        fastTextQueue.push(fentry);
		qDebug() << "PreVoiceVoxAnalysisThread::run()fastTextQueue.push:" << fentry.voicevoxKana;
    }
	logLongTokenSummary();
	runFlags.fetch_and(~Thread_VoiceVox);
}
