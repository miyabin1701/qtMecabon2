
#include "Jumanpp.h"
#include "profilemanager.h"
#include "Globals.h"
#include "AiAnalysisEntry.h"
#include "VocabularyDb.h"
//#include "FastTextEntry.h"
//#include "VoiceEntry.h"
#include "KanaConverter.h"
#include <QThread>
#include <QProcess>
#include <QMutex>
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QDebug>
#include <QFile>


extern QString convertKanaToVoiceVoxStyle(const QString& src);


#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QStringList>
#include <QDebug>


// 指定フォルダ内のCSVを全部検索して、surfaceに一致する読みをリスト化
QString searchMecabCsvDicReadings( const QString &surface )
{	const QString workDir = ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder;
	QDir dir( workDir + "\\seed" );
    QStringList csvFiles = dir.entryList(QStringList() << "*.csv", QDir::Files);
	QStringList readings;

    for (const QString &fileName : csvFiles)
    {	QFile file(dir.filePath(fileName));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
		{	qWarning() << "Cannot open file:" << file.fileName();
            continue;
        }
        QTextStream in(&file);
        while ( !in.atEnd())
        {	QString line = in.readLine();
            if (line.isEmpty()) continue;
            QStringList fields = line.split(',', Qt::SkipEmptyParts);
            if (fields.size() < 2) continue; // 少なくとも表層形と読みがあることを確認
            QString csvSurface = fields[0].trimmed();
            QString csvReading = fields[11].trimmed();
            if (csvSurface == surface)
            {	if (!readings.contains(csvReading))	// 同じ読みの重複は避ける
                    readings.append(csvReading);
        }	}
        file.close();
    }
    return readings.isEmpty() ? "未知語" : readings.join('/');
}


static QMutex s_jumanProcessMutex;

static QString execJumanpp(const QString& src, bool lowPriority = false)
{
	const auto& jset = ProfileManager::instance().settings().jyuman;
	if (!jset.isJumanEnabled()) return QString();
	if (lowPriority
	    && PlayStateManager::instance().getPlayState() == PlayState::Play
	    && playbackQueue.size() < 2)
		return QString();

    // PreVoiceVoxAnalysisThread と誤読ポスト処理の AnalysisThread から
    // 同時に Juman++ を起動すると、外部プロセス同士がCPU/メモリを奪い合い、
    // 後段キューが詰まって読み上げまで停止し得るため、プロセス実行を直列化する。
    QElapsedTimer lockWaitTimer;
    lockWaitTimer.start();
    QMutexLocker jumanLocker(&s_jumanProcessMutex);
    const qint64 lockWaitMs = lockWaitTimer.elapsed();
    if (lockWaitMs >= 100) {
        qWarning() << "Juman++ exclusive lock waited" << lockWaitMs << "ms";
		logQueue.push(QString("[PipelineWait] Juman排他待ち %1ms role=%2")
		              .arg(lockWaitMs).arg(lowPriority ? "post" : "playback"));
	}
	const QString pathJumanpp = jset.jumanExePath;
	// options は "--config=path" など複数引数をスペース区切りで持つ場合があるため split する
	const QStringList args = jset.jumanOptions.trimmed().isEmpty()
	                         ? QStringList()
	                         : jset.jumanOptions.trimmed().split(' ', Qt::SkipEmptyParts);
    const auto& tempFolder = ProfileManager::instance().settings().other.tempFolderPath;
	static bool outputcheckLog = false; 
	QProcess jumanProcess;

	jumanProcess.setProgram(pathJumanpp);
	jumanProcess.setArguments(args);
    jumanProcess.setWorkingDirectory(tempFolder);

	if ( !outputcheckLog )
	{	logQueue.push(QString(tempFolder ));
		logQueue.push(QString(pathJumanpp ));
		logQueue.push(QString(args.join(" ")));
		outputcheckLog = true;
	}
// 標準入力・出力を使えるようにする
	jumanProcess.setProcessChannelMode(QProcess::MergedChannels); // 標準出力と標準エラーをまとめる
	jumanProcess.start();
	if (!jumanProcess.waitForStarted()) {
		qDebug() << "Juman++ 起動失敗";
		return QString();
	}

// 渡す文字列（改行つき）
//	QString inputText = "両手はビシッと指を揃えて太ももに\n";
	jumanProcess.write(src.toUtf8());
	jumanProcess.closeWriteChannel(); // 標準入力はこれで終了

	// 誤読ポスト処理は低優先度。Pause中に開始した処理であっても、再生再開後に
	// 発声先読みが不足したら直ちに中断して排他ロックを読み上げ側へ譲る。
	QElapsedTimer processTimer;
	processTimer.start();
	while (!jumanProcess.waitForFinished(50)) {
		if (lowPriority
		    && PlayStateManager::instance().getPlayState() == PlayState::Play
		    && playbackQueue.size() < 2) {
			qDebug() << "Juman++ low-priority process preempted for playback";
			jumanProcess.kill();
			jumanProcess.waitForFinished(1000);
			return QString();
		}
		if (processTimer.elapsed() >= 30000) {
			qDebug() << "Juman++ が終了しなかった";
			jumanProcess.kill();
			jumanProcess.waitForFinished(1000);
			return QString();
		}
	}
	if (processTimer.elapsed() >= 10000) {
		logQueue.push(QString("[PipelineWait] Juman実行 %1ms role=%2 text=%3")
		              .arg(processTimer.elapsed())
		              .arg(lowPriority ? "post" : "playback")
		              .arg(src.left(40)));
	}

	QByteArray output = jumanProcess.readAll();
	QString result = ( QString::fromUtf8(output)).remove('\r');
//	result = result.remove('\r');
	qDebug() << "Juman++ 出力:\n" << result;
	return result;

}

QString getReadingsJumanpp(const QString& src)
{	// jumanpp_v2はユーザー辞書非対応
	QStringList readingList;

	QString jumanppOut = execJumanpp( src );
	if ( jumanppOut.isEmpty()) return ( QString());
//	if ( jumanppOut.isEmpty()) return ( readingList );

    QStringList lines = jumanppOut.split('\n', Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        if (line == "EOS") break;			// EOS は無視
        QStringList fields = line.split(' ', Qt::SkipEmptyParts);
        if (fields.size() >= 2) {
			QString surface = fields[0];		// 先頭が @ や * の行は無視
			if (surface.startsWith('@') || surface.startsWith('*')) continue;
			QString reading = fields[1];		// 2項目目：読み
			reading = KanaConverter::hiraganaToKatakana(reading);
			reading = convertKanaToVoiceVoxStyle(reading);
            readingList.append(reading);
			QRegularExpression re(u"[一-龠々〆〇]"_qs); // CJK 漢字ブロックと補助文字
			QRegularExpressionMatch match = re.match(reading, 0, QRegularExpression::PartialPreferCompleteMatch);
			if (match.hasMatch()) {
//			QRegularExpression re("[一-龠]");
//			if(re.match(reading).hasMatch()) {	// 読みに漢字が含まれている
				logQueue.push(src);
				logQueue.push(reading);
				QString combined = fields.value(11) + fields.value(12) + fields.value(13) + fields.value(14);
				if (combined.contains("未知語") || combined.contains("読み不明"))
//				if (( fields[11].contains( u"未知語"_qs )) ||
//					( fields[12].contains( u"未知語"_qs )))
				{	QString mecabreading = searchMecabCsvDicReadings(surface);
					// jumanpp_v2はユーザー辞書非対応のため userdic.mdic への書き出しは廃止
					// VocabularyDB に juman_unknown フラグ付きで登録（将来のJuman++辞書ビルド用）
					{
						VocabularyDb vocabDb(ProfileManager::vocabDbPath());
						Vocabulary vocab;
						vocab.surface      = surface;
						vocab.reading      = mecabreading;
						vocab.jumanUnknown = true;
						vocabDb.insertOrReplace(vocab);
					}
					// 確認ウィジェット未知語タブへも送る
					AiAnalysisEntry unknownEntry;
					unknownEntry.originalText = surface;
					unknownEntry.mecabKana    = mecabreading;  // MeCab辞書から取得した読み（空の場合あり）
					unknownEntry.unknownWord  = surface;
					unknownEntry.lineNumber   = -1;
					unknownEntry.sourceType   = AiAnalysisEntry::UnknownByMecab;
					unknownWordQueue.push(unknownEntry);
				}
				qDebug() << "漢字あり：" << reading;
			}
        } else {
            readingList.append("");			// 読みが取れない場合は空文字
        }
    }
    return  readingList.join("");
}

// Juman++の生出力をそのまま返す（InfoWindow表示用）
QString getRawOutputJumanpp(const QString& src)
{
    return execJumanpp(src);
}

// surface → reading リストのマップを返す（トークン単位照合用）
// @行（代替候補）も収集してQStringListに追加する
QMap<QString, QStringList> getJumanppTokenMap(const QString& src)
{
    return getJumanppTokenMap(src, false);
}

QMap<QString, QStringList> getJumanppTokenMap(const QString& src, bool lowPriority)
{
    QMap<QString, QStringList> result;
    QString jumanppOut = execJumanpp(src, lowPriority);
    if (jumanppOut.isEmpty()) return result;

    static const QRegularExpression reKanji(u"[一-龠々〆〇]"_qs);
    QString currentSurface;  // 直前の通常行のsurface（@行の対象surface）

    QStringList lines = jumanppOut.split('\n', Qt::SkipEmptyParts);
    for (const QString& line : lines) {
        if (line == "EOS") break;
        QStringList fields = line.split(' ', Qt::SkipEmptyParts);
        if (fields.size() < 2) continue;

        bool isAlt = fields[0].startsWith('@');  // @行 = 代替候補
        if (fields[0].startsWith('*')) continue; // *行は無視

        QString surface = isAlt ? currentSurface : fields[0];
        if (surface.isEmpty()) continue;

        // @行フォーマット: "@ surface reading ..." → fields[0]="@", [1]=surface, [2]=reading
        // 通常行フォーマット: "surface reading ..." → fields[0]=surface, [1]=reading
        if (isAlt && fields.size() < 3) continue;
        QString reading = isAlt ? fields[2] : fields[1];
        reading = KanaConverter::hiraganaToKatakana(reading);
        reading = convertKanaToVoiceVoxStyle(reading);
        // Juman++ が未知語扱いすると reading に漢字が残る → 照合不能なのでスキップ
        if (reKanji.match(reading).hasMatch()) {
            if (!isAlt) currentSurface = surface;
            continue;
        }

        if (!isAlt) {
            currentSurface = surface;
            if (!result.contains(surface))
                result[surface] = QStringList();
            if (!result[surface].contains(reading))
                result[surface].append(reading);
        } else {
            // @行：currentSurfaceに対する代替候補を追加
            if (!currentSurface.isEmpty() && result.contains(currentSurface)) {
                if (!result[currentSurface].contains(reading))
                    result[currentSurface].append(reading);
            }
        }
    }
    return result;
}

