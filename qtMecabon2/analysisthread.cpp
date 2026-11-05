#include "AnalysisThread.h"
#include <atomic>
#include "profilemanager.h"
#include "PlayState.h"
#include "Globals.h"
#include "UnidicRubyProvider.h"
#include "KanaConverter.h"
#include "Jumanpp.h"
#include "PipelineWaitTrace.h"
#include <QDebug>
#include <QRegularExpression>
#include <QDir>
#include <QCoreApplication>
#include "ForceConfirmManager.h"
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
//#include "VocabDb.h"
#include "ConfirmRequestDb.h"
#include "VocabularyDb.h"
#include "MecabDllWrapper.h"
#include <functional>

//#include <QDir>
//#include "messagebuff.h"

extern bool containsKanji(const QString& text);

//#pragma comment(lib, "llama.lib")
//#pragma comment(lib, "llama-cpph/llama.lib")
extern bool execProcessQt(const QString& processPath,
                   const QStringList& arguments,
                   const QString& execFolder,
                   int* exitCode = nullptr,
                   QString* output = nullptr,
                   std::function<void(const QString&)> logFn = nullptr,
                   const std::atomic<bool>* abortFlag = nullptr);

QHash<QString, short> wordCounters;

AnalysisThread::AnalysisThread(QObject* parent):
	QThread(parent), running(true),
    jmdict_(ProfileManager::instance().settings().koujien.jmdictDbPath),
    confirmDb_(ProfileManager::confirmDbPath()),
    dictLock_(ProfileManager::aiOutputDictPath() + ".lock") {
	// UniDic-CSJは辞書ビルド素材としてOpenJTalk形式へ変換・統合する。
	// 開発PC固有の別UniDicバイナリを使った比較解析は公開版では起動しない。
	
}

AnalysisThread::~AnalysisThread()
{
    delete rubyProvider_;
}


void AnalysisThread::stop() {
    running = false;
    aiAnalysisQueue.clear();   // 未処理分を捨てて即終了できるようにする
    unknownWordQueue.clear();
    wait();  // スレッドの終了を待つ
}


// ヂ↔ジ・ヅ↔ズ は現代語で同音のため比較時に統一する
static QString normalizeHomophones(QString s) {
    s.replace(QChar(u'ヂ'), QChar(u'ジ'));
    s.replace(QChar(u'ヅ'), QChar(u'ズ'));
    return s;
}

QString mergeWordsToMatchVoiceVox(const QString& mecabKana, const QString& voicevoxKana) {
    QStringList mecabWords = mecabKana.split(' ', Qt::SkipEmptyParts);
    QStringList voicevoxWords = voicevoxKana.split(' ', Qt::SkipEmptyParts);
    QStringList result;
    int mecabIndex = 0;
    constexpr int maxSkip = 3;  // 1トークンにつき最大3語彙スキップ

    for (const QString& vPart : voicevoxWords) {
        bool matched = false;
        for (int skip = 0; skip <= maxSkip; ++skip) {
            int tempIndex = mecabIndex + skip;
            if (tempIndex >= mecabWords.size()) break;

            QString combined;
            while (tempIndex < mecabWords.size() && combined.length() < vPart.length()) {
                combined += mecabWords[tempIndex++];
            }
            if (normalizeHomophones(combined) == normalizeHomophones(vPart)) {
                mecabIndex = tempIndex;
                result << combined;
                matched = true;
                break;
            }
        }
        if (!matched)
            return mecabKana;  // 補正できなければ元を返す
    }

    // 末尾に余分な mecab トークン（記号等）が残っても許容
    return result.join(' ');
}


QString stripSpaces(const QString& text) {
    QString temp = text;
    temp.remove('_');
    temp.remove("、");
    temp.remove("…");
    return temp.remove(' ');
}


// Mecab 文字列（語彙ごと半角スペース区切り） vs Juman++/VoiceVox 文字列（連結）比較
int compareReadings(const QString &mecabStr, const QString &voiceStr, const QString &jyumanStr) {
    int soui;
    int mChar = 0, vChar = 0, jChar = 0;

    while (mChar < mecabStr.size() &&
			vChar < voiceStr.size() && jChar < jyumanStr.size()) {
        QChar m = mecabStr[mChar];
        if (m.isSpace()) { // Mecab の語彙間空白をスキップ
            ++mChar;
            continue;
        }
        QChar v = voiceStr[vChar];
        QChar j = jyumanStr[jChar];
		while ( true )
		{	if (( m == j ) && ( m != v ))
			{	if (( m == QChar( u'ハ' )) && ( v == QChar( u'ワ' )))
				{	soui = 0;			// voicevoxが助詞「ハ」を「ワ」と読むので
					break;
			}	}
			soui = (( m != v )? 0x4: 0 ) |
						(( m != j )? 0x2: 0 ) | (( j != v )? 0x1: 0 );
			break;
		}
		if ( soui != 0 )	return ( soui );
		mChar++;
		vChar++;
		jChar++;
	}
	return ( 0 );
}


#if 1
void AnalysisThread::logKanaMismatch(const AiAnalysisEntry& entry) {
    static QFile file("kana_diff_debug.txt");

	if ( !rubyProvider_ )
	{	return;
	}
    // ---- 読みの正規化関数 ----
    auto normalize = [](QString kana) {
        kana.replace(QChar(' '), QString());
        kana.replace(QChar('_'), QString());
        kana.remove(QChar(0x2026)); // '…'
        kana.replace(QRegularExpression(QString(R"((^| )ハ( |$))")), " ワ ");
        kana = normalizeHomophones(kana);  // ヂ→ジ、ヅ→ズ
        if (kana.endsWith(u"、"))
            kana.chop(1);
        return kana;
    };

    // ---- UniDic 読みをここで取得 ----
    QString unidicKana = rubyProvider_->getReading(entry.originalText);

    QString mecabNorm   = normalize(entry.mecabKana);
    QString vvoxNorm    = normalize(entry.openjtalkKana);
    QString unidicNorm  = normalize(unidicKana);

    // 完全一致ならスキップ
    if (mecabNorm == vvoxNorm && unidicNorm == vvoxNorm)
        return;

    // Mecab 読みを VoiceVox に寄せて補正
    QString correctedMecab = mergeWordsToMatchVoiceVox(entry.mecabKana, entry.openjtalkKana);
    if (stripSpaces(correctedMecab) == stripSpaces(entry.openjtalkKana))
        return;

    // ---- ログ出力 ----
    if (file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Append)) {
        QTextStream out(&file);
        out.setEncoding(QStringConverter::Utf8);  // Qt 6 用

        out << "Orgin: " << entry.originalText << "\n";
        out << "Voice: " << entry.openjtalkKana << "\n";
        out << "Mecab: " << correctedMecab << "\n";
        out << "UniDi: " << unidicKana << "\n";
        out << "\n";

        file.close();
    }
}

#else
void logKanaMismatch(const AiAnalysisEntry&  entry) {
    static QFile file("kana_diff_debug.txt");
//    static bool initialized = false;
	{	QString textForMecab = entry.mecabKana;
		QString textForVVox = entry.openjtalkKana;

		textForMecab.replace(QChar(' '), QString());  // 半角スペース削除
		textForMecab.remove(QChar(0x2026));  // ← '…' のコードポイントは U+2026
		textForMecab.replace(QRegularExpression(QString(R"((^| )ハ( |$))")), " ワ ");
		QString normalizedMecab = textForMecab.endsWith(u"、") ? textForMecab.left(textForMecab.length() - 1) : textForMecab;
		textForVVox.replace(QChar(' '), QString());  // 半角スペース削除
		textForVVox.replace(QChar('_'), QString());  // 半角スペース削除
		if (normalizedMecab == textForVVox) {
			return;
	}	}
	QString correctedMecabWord = mergeWordsToMatchVoiceVox(entry.mecabKana, entry.openjtalkKana);
	if (stripSpaces(correctedMecabWord) == stripSpaces(entry.openjtalkKana)) {
		return;		// 完全一致 → 学習対象外としてスキップなど
	}

//	if (file.isOpen()) {
//		file.close();  // 前のオープンを確実に閉じる
//	}

	if (file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Append)) {
		QTextStream out(&file);
		out.setEncoding(QStringConverter::Utf8);  // Qt 6用：UTF-8 に設定
		out << "Orgin: " << entry.originalText << "\n";
//		out << "Mecab: " << entry.mecabKana << "\n";
		out << "Mecab: " << correctedMecabWord << "\n";
		out << "Voice: " << entry.openjtalkKana << "\n";
		out << "\n";  // 空行で区切る
		file.close();
	}
}
#endif

#include <QProcess>


/*
// 広辞苑などから語彙の読みを取得（例：「圧倒的」→「アットウテキ」）
//QString lookupReadingFromDictionary(const QString& word);
QString lookupPronunciationFromDictionary(const QString& word){
    const auto& tempFolder = ProfileManager::instance().settings().other.tempFolderPath;
	const QString commndPath = ProfileManager::instance().settings().koujien.koujienExePath;
	QString outputstr;
	int		exitCode;
	DWORD	stat;

	stat = execProcessQt( NULL, { commndPath, "/8", "/M=p", word },
			tempFolder, &exitCode, &outputstr );


}

QString getPronunciationForWord(const QString& word) {
    static QRegularExpression hasKanji(uR"([\p{Han}])");  // 漢字を含むか？

    if (hasKanji.match(word).hasMatch()) {
        // 漢字を含む → 辞書で引く
        QString reading = lookupPronunciationFromDictionary(word);
        return reading.isEmpty() ? u"？" : reading;
    } else {
        // ひらがな・カタカナ等 → カタカナに変換して返す
        return hiraganaToKatakana(word);  // 独自関数または Qt変換
    }
}


// 語彙リストに対して広辞苑読みを取得して空白区切りのカナ列にする
QString AnalysisThread::lookupPronunciationFromDictionary(const QStringList& words)
{	static QRegularExpression hasKanji(uR"([\p{Han}])");  // 漢字を含むか？
    QString kana;
    QStringList readings;

    for (const QString& word : words) {
        // 空白や句読点などはそのまま使用
        if (word.trimmed().isEmpty() || word == "、" ||
            word == "「" || word == "」" || word == "『" || word == "』") {
            readings << word;
            continue;
        }
        if (word == "。") {
            readings << "、";
            continue;
        }

		if (hasKanji.match(word).hasMatch()) {
			// 漢字を含む → 辞書で引く
			QString reading = lookupPronunciationFromDictionary(word);
			kana = reading.isEmpty() ? u"？" : reading;
			kana = hiraganaToKatakana(kana);  // 独自関数または Qt変換
		} else {
			// ひらがな・カタカナ等 → カタカナに変換して返す
			kana = hiraganaToKatakana(word);  // 独自関数または Qt変換
		}
        readings << kana + " ";
    }

    return readings.join(' ');
}


QStringList lookupPronunciationFromDictionary(const QString& surfaceForm) {
    QStringList readings;

    // 辞書検索（たとえばEPWINGで複数見つかる場合）
    // e.g. 許され → ユルサレ、ユルサレル
    readings << "ユルサレ";
    readings << "ユルサレル";

    return readings;
}
*/


// ひらがなのみか？
//static inline bool isPureHiragana(const QString& s) {
//    static const QRegularExpression re(uR"(^[ぁ-んゝゞー]+$)");
//    return re.match(s).hasMatch();
//}


QString splitKanjiAndOkurigana(const QString &word, QString &Okurigana) {
int i;

	Okurigana.clear();
	if (word.isEmpty()) return QString();
	for ( i = word.size() - 1; i >= 0; --i) {
//		QChar c = word[i];
		ushort code = word[i].unicode();
		bool isKana = (code >= 0x3040 && code <= 0x309F) ||
						(code >= 0x30A0 && code <= 0x30FF);
		if (!isKana) break;
	}
    Okurigana = word.mid(++i); // 空でもOK
    return word.left(i);
}


int dictionaryContains1word(const QString& surface, QString& yomistr) {
    const auto& tempFolder = ProfileManager::instance().settings().other.tempFolderPath;
	const QString commndPath = ProfileManager::instance().settings().koujien.koujienExePath;
	QString Kanji, Okurigana;
	QString outputstr, reading;
	QStringList readings;
	int		exitCode, machcnt = 0;
	DWORD	stat;

	Kanji = splitKanjiAndOkurigana(surface, Okurigana);
	stat = execProcessQt( commndPath,
		{ u"/O=t"_qs, u"/8"_qs, u"/M=e"_qs, u"/B=0"_qs, Kanji },
			tempFolder, &exitCode, &outputstr );
	if ( outputstr.isEmpty()) return ( 0 );
	    // まず元語彙（漢字）を検索
	int pos = outputstr.indexOf(Kanji + "　字形");
	if (pos < 0) return 0; // 見つからなければ空
	pos = outputstr.indexOf("\n", pos);
    QStringList lines = outputstr.mid(pos).split(
		QRegularExpression("[\r\n]"), Qt::SkipEmptyParts);

	const QRegularExpression reOn("〔音〕\\s*([\\p{Katakana}・]+)");
	const QRegularExpression reKun("〔訓〕\\s*([\\p{Hiragana}・]+)"); // ・で区切られてる場合もある
/*
--
傾　字形　筆順
〔人（亻・）部11画／13画／常用／2325・3739〕
〔音〕ケイ
〔訓〕かたむく・かたむける・かしげる
*/
	int	procedFlag = 0x03;
    for (const QString &line : lines) {
        QRegularExpressionMatch matchOn = reOn.match(line);
        if (matchOn.hasMatch()) {
            QString reading = KanaConverter::hiraganaToKatakana(matchOn.captured(1));
			readings = reading.split(QString("・"));
			procedFlag &= ~0x01;
//			continue;
        }
		else
		{	QRegularExpressionMatch matchKun = reKun.match(line);
			if (matchKun.hasMatch()) {
				 QString reading = KanaConverter::hiraganaToKatakana(matchKun.captured(1));
				readings = reading.split(QString("・"));
				procedFlag &= ~0x02;
//				continue;
        }	}
		if ( !procedFlag ) break;
        // 次の漢字見出しが出たら終了
        if (line.contains(QRegularExpression("^[^\\s]+　字形"))) break;
    }
	if ( readings.count() <= 0 ) return ( 0 );
	Okurigana = KanaConverter::hiraganaToKatakana(Okurigana);
	QStringList readingHosei;
	for (auto& word : readings) {
		int pos = word.lastIndexOf( Okurigana );
		if ( pos > 0 )
		{	readingHosei << word.left( pos ) + Okurigana;
//			break;
		}
	}
	if ( readingHosei.count() > 0 )
	{	yomistr = readingHosei.join('/');
		return readingHosei.count();
	}
	yomistr = readings.join('/');
    return readings.count();
}


// 見出し直後1行から、条件に合う読みを抽出
static QStringList extractReadingsFromNextLine(const QString& text, int headerEndPos) {
    int beg = headerEndPos + 1;
    if (beg <= 0 || beg >= text.size()) return {};
    int end = text.indexOf(u'\n', beg);
    if (end < 0) end = text.size();

    QString line = text.mid(beg, end - beg).trimmed();
    if (line.isEmpty()) return {};

    // ✅ 次の見出しならスキップ（例: よっ‐たり【四人】）
    if (line.contains(u'【')) return {};

    // 行頭ひらがなチェック（Qt6）
 //   if (!line.at(0).isLower()) return {};
	if (!QRegularExpression(uR"(^[ぁ-んゝゞー])"_qs).match(line).hasMatch()) return {};

    // ✅ 句読点までを対象
//    int cut = line.indexOf(QRegularExpression(uR"([、。．，])"_qs));
//    QString head = (cut >= 0) ? line.left(cut) : line;

    // ✅ 区切りで分割し、ひらがなのみ採用
    QStringList out;
    const auto toks = line.split(QRegularExpression(uR"([。]+)"_qs),
                                 Qt::SkipEmptyParts);
    static const QRegularExpression hiraOnly(uR"(^[ぁ-んゝゞー]+$)"_qs);
    for (const auto& t : toks) {
        if (hiraOnly.match(t).hasMatch()) out << t.trimmed();
    }
    return out;
}


int dictionaryContains(const QString& surface, QString& yomistr, QStringList* examples,
                       QMap<QString, QStringList>* examplesPerReading) {
    const auto& tempFolder = ProfileManager::instance().settings().other.tempFolderPath;
	const QString commndPath = ProfileManager::instance().settings().koujien.koujienExePath;
//	QString targetstr = "【" + surface + "】";
    // QRegularExpressionによる4つのパターンにマッチさせる
	QRegularExpressionMatch match;
	QString regexPattern = QString("【%1】|【%1・|・%1】|・%1・").arg(surface);
	QRegularExpression regex(regexPattern);
	QString outputstr, reading;
	QStringList readings;
	QSet<QString> seen;
	int		exitCode, machcnt = 0;
	DWORD	stat;

	auto insertUnique = [&](const QString& s){
		if (!s.isEmpty() && !seen.contains(s)) { seen.insert(s);
//			if ( machcnt > 0 ) {readings << "/";}
			readings << s; machcnt++; }
	};

	stat = execProcessQt( commndPath, { u"/O=t"_qs, u"/8"_qs, u"/M=e"_qs, u"/B=0"_qs, surface },
			tempFolder, &exitCode, &outputstr );
	if ( outputstr.isEmpty()) return ( 0 );
	int pos = 0, leftBracketPos = 0;
//	while ((pos = outputstr.indexOf(targetstr, pos)) >= 0 ) {
	while ((match = regex.match(outputstr, pos)).hasMatch()) {
		// 一致した位置を取得
		leftBracketPos = pos = match.capturedStart();			// 一致した位置のインデックス
		// もしマッチ位置の文字が【でなければ、左に【をサーチ
		if (outputstr[leftBracketPos] != QChar(L'【')) {
			leftBracketPos = outputstr.lastIndexOf(QChar(L'【'), leftBracketPos);
			if (leftBracketPos <= -1) leftBracketPos = pos;
		}
		size_t lineStart = outputstr.lastIndexOf(L'\n', leftBracketPos);		// 前方を読みの終端まで逆走
		size_t entryStart = (lineStart < 0) ? 0 : lineStart + 1;
		QString line = outputstr.mid(entryStart, leftBracketPos - entryStart);
		line.replace(QString("‐"), QString(""));
		line.replace(QString("・"), QString(""));
		qDebug() << surface << ":" << line;
		insertUnique( line );
//		if ( machcnt > 0 )	reading += "/";
//		reading += line;
//		machcnt++;
		pos++;	// += targetstr.length();  // 次へ
		QStringList alts = extractReadingsFromNextLine(outputstr, outputstr.lastIndexOf(L'\n', pos));
		for (const auto& a : alts) insertUnique(a);   // ★ 1語ずつ重複排除して追加

		// 読みごとの文例収集（per-reading examples map）
		if (examplesPerReading && !line.isEmpty()) {
			auto nextMatch = regex.match(outputstr, pos);
			int nextMatchStart = nextMatch.hasMatch() ? nextMatch.capturedStart() : outputstr.size();
			QString entryText = outputstr.mid(match.capturedStart(), nextMatchStart - match.capturedStart());
			QStringList entryExamples;
			QSet<QString> exSeen2;
			static const QRegularExpression reExEntry(uR"(「([^」]{1,30})」)"_qs);
			auto it2 = reExEntry.globalMatch(entryText);
			while (it2.hasNext()) {
				auto m2 = it2.next();
				QString ex = m2.captured(1);
				ex.replace(QChar(L'―'), surface);
				if (!ex.isEmpty() && !exSeen2.contains(ex)) {
					exSeen2.insert(ex);
					entryExamples << ex;
				}
			}
			(*examplesPerReading)[line.trimmed()] = entryExamples;
			for (const auto& a : alts)
				if (!a.isEmpty())
					(*examplesPerReading)[a] = entryExamples;
		}
	}
	if ( machcnt > 0 )	yomistr = readings.join( u"/"_qs );

    if (examples) {
        QSet<QString> exSeen;
        // 「...」 形式の文例（― は surface に置換、30文字以内）
        static const QRegularExpression reEx(uR"(「([^」]{1,30})」)"_qs);
        auto it = reEx.globalMatch(outputstr);
        while (it.hasNext()) {
            auto m = it.next();
            QString ex = m.captured(1);
            ex.replace(QChar(L'―'), surface);
            if (!ex.isEmpty() && !exSeen.contains(ex)) {
                exSeen.insert(ex);
                examples->append(ex);
            }
        }
        // 慣用句行（surface で始まり、【 〔 を含まない行）
        for (const QString& ln : outputstr.split(u'\n', Qt::SkipEmptyParts)) {
            QString t = ln.trimmed();
            if (t.startsWith(surface) && !t.contains(u'【') && !t.contains(u'〔')
                    && !exSeen.contains(t)) {
                exSeen.insert(t);
                examples->append(t);
            }
        }
    }

    return machcnt;
}


QString hiraToKata(QString s) {
    for (auto& ch : s) {
        ushort u = ch.unicode();
        if (u >= 0x3041 && u <= 0x3096) ch = QChar(u + 0x60); // ぁ-ゖ → ァ-ヶ
        // 伸ばし棒などはそのまま
    }
    return s;
}


QString extractKanji(const QString &text) {
    QString kanjiPart;		// 漢字部分を格納する変数

    if (text.isEmpty())		// 最初の文字が漢字でなければ空文字を返す
	{	return "";			// 最初の文字が漢字でない場合は空文字
	}
    // 最初の漢字が現れるとその後の漢字が続く限り抽出
    for (int i = 0; i < text.length(); ++i) {
        QChar c = text[i];

        // 漢字かどうかをチェック
        if (c.unicode() >= 0x4e00 && c.unicode() <= 0x9fff) {
            // 漢字の場合、漢字列に追加
            kanjiPart.append(c);
        } else {
            // 漢字以外が現れたら終了
            break;
        }
    }
    return kanjiPart;  // 漢字列を返す
}


extern QString convertKanaToVoiceVoxStyle(const QString& src);


QStringList searchWithContext(const QString originalText) {
	const QRegularExpression regex("[^、。ー\\w\\s一-龯ぁ-んァ-ン]");
	QStringList correctKanaList;
	QString reading;
	QString hit;
	QString cutSimbols = originalText;
	int match;

	cutSimbols.remove(regex);
	cutSimbols = cutSimbols.trimmed();
// 行頭・行末の半角/全角空白を削除
//	cutSimbols.remove(QRegularExpression("^[\\s\\u3000]+"));
//	cutSimbols.remove(QRegularExpression("[\\s\\u3000]+$"));
	QStringList tokens = cutSimbols.split(' ');
    for (int i = 0; i < tokens.size(); ++i) {
        const QString current = tokens[i];
		if (!containsKanji(current))    // 漢字交じり語彙のみ対象
		{	correctKanaList << hiraToKata(current);	// かなのみの語彙はそのまま連結 
			continue;
		}
        // ---- 3語連結（前 + 現在 + 次） ----
        if (i > 0 && i + 1 < tokens.size()) {
            QString term = tokens[i - 1] + current + tokens[i + 1];
            if (( match = dictionaryContains(term, reading)) > 0 ) {
                qDebug() << "3語ヒット" << match << ":" << term << ":" << reading;
//				if ( match >= 1 )
				{	correctKanaList.removeLast();
					reading = convertKanaToVoiceVoxStyle(hiraToKata(reading));
					correctKanaList << reading;	// 
					correctKanaList << "";
					correctKanaList << "";
				}
				i++;
                continue;
            }
        }
        // ---- 2語連結（現在 + 次） ----
        if (i + 1 < tokens.size()) {
            QString term = current + tokens[i + 1];
            if (( match = dictionaryContains(term, reading)) > 0 ) {
                qDebug() << "2語（後）ヒット" << match << ":" << term << ":" << reading;
//				if ( match == 1 )
				{
					reading = convertKanaToVoiceVoxStyle(hiraToKata(reading));
					correctKanaList << reading;	// 
					correctKanaList << "";
				}
				i++;
                continue;
            }
        }
        // ---- 2語連結（前 + 現在） ----
        if (i > 0) {
            QString term = tokens[i - 1] + current;
            if (( match = dictionaryContains(term, reading)) > 0 ) {
                qDebug() << "2語（前）ヒット" << match << ":" << term << ":" << reading;
//				if ( match == 1 )
				{	correctKanaList.removeLast();
					reading = convertKanaToVoiceVoxStyle(hiraToKata(reading));
					correctKanaList << reading;	// 
					correctKanaList << "";
				}
                continue;
            }
        }
        // ---- 1語（単独） ----
        QString term = current;
        if (( match = dictionaryContains(term, reading)) > 0 ) {
            qDebug() << "1語ヒット" << match << ":" << term << ":" << reading;
//			if ( match == 1 )
			{
				reading = convertKanaToVoiceVoxStyle(hiraToKata(reading));
				correctKanaList << reading;	// 
			}
           continue;
        }
//		term = extractKanji(current);
		term = current;
        if (( match = dictionaryContains1word(term, reading)) > 0 ) {
            qDebug() << "先頭の漢字列のみヒット" << match << ":" << term << ":" << reading;
//			if ( match == 1 )
			{
				reading = convertKanaToVoiceVoxStyle(hiraToKata(reading));
				correctKanaList << reading;	// 
				// + 先頭の漢字以外の部分を加える事 
			}
           continue;
        }
		// ---- ヒットしなかった ----
        qDebug() << "未登録語:" << current;
		correctKanaList << hiraToKata(current);
    }
	return correctKanaList;
}




/*	// 1. 広辞苑引き（漢字語彙の正しい読み一覧を取得）
	QStringList correctKanaList = lookupPronunciationFromDictionary(aiEntry.originalText);

	// 2. MeCab読みの検証
	bool mecabIsCorrect = correctKanaList.contains(aiEntry.mecabKana);

	// 3. VoiceVox読みの検証
	bool vvoxIsCorrect  = correctKanaList.contains(aiEntry.voicevoxKana);

	// 4. 判定分岐
	if (!mecabIsCorrect && vvoxIsCorrect) {
		// → MeCabが誤り → MeCab辞書コーパス作成
	} else if (mecabIsCorrect && !vvoxIsCorrect) {
		// → VoiceVoxが誤り → fastTextラーニングデータ作成
	} else if (!mecabIsCorrect && !vvoxIsCorrect) {
		// → 両者とも間違い（未知語または広辞苑にない）→ログ記録のみ
	} else {
		// 両方正しい → 何もしない
	}
*/



QString normalizeVoicevox(QString s) {
    // アクセント句境界や余計な空白を除去
//    s.replace('_', u' ');
    s = s.simplified();     // 連続空白を1つに
    return s;
}


// MeCabの読みを基にVoiceVoxの読みを区切る関数
QStringList adjustVoiceVoxReading(const QString& mecabReading, const QString& openjtalkReading) {
	// 記号を判定する正規表現（句読点、括弧、感嘆符、疑問符など）
	QRegularExpression punctuationRegex("[、。！？「」【】（）・]");
	// MeCabの読みを半角空白で分割
	QStringList mecabKanaList = mecabReading.split(" ");
	QStringList openjtalkKanaList;    // VoiceVoxの出力を区切る（MeCabの語彙ごとに分割）
	int startPos = 0;
	int inxMecab = 0;

	// MeCabの読みに基づいてVoiceVoxの出力を区切り
	for (inxMecab = 0; inxMecab < mecabKanaList.size(); inxMecab++) {
		QString mecabWord = mecabKanaList[inxMecab];
/*		if (punctuationRegex.match(mecabWord).hasMatch()) {
			inxMecab++;  // 次の語彙に進む
			openjtalkKanaList.append(mecabWord);
			continue;
		}
*/
	int index = openjtalkReading.indexOf(mecabWord, startPos);  // 現在の語彙位置を探す
		if (index != startPos) {
			if (( mecabWord == "ハ")) {
				int index2 = openjtalkReading.indexOf("ワ", startPos);  // voicevoxで　ハ　が　ワ　に置き換わる対応
				if (index2 == startPos)	index = index2;
			}
			else if (( mecabWord == "、") || ( mecabWord == "。")) {
				openjtalkKanaList.append(mecabWord);
				continue;
			}
		}
		if (index == startPos) {	// 読みが一致した場合、MeCabの語彙に対応する部分を追加
			openjtalkKanaList.append(mecabWord);
			startPos = startPos + mecabWord.length();  // 次の読みの位置
		} else {  // 読みが一致しない場合
			while (++inxMecab < mecabKanaList.size()) {
				QString nextMecabWord = mecabKanaList[inxMecab];
				int nextIndex = openjtalkReading.indexOf(nextMecabWord, startPos);
				if (nextIndex != -1) {	// 次の語彙が一致した場合、前の部分を追加
					openjtalkKanaList.append(openjtalkReading.mid(startPos, nextIndex - startPos));
					startPos = nextIndex + nextMecabWord.length();  // 次の読みの位置
					openjtalkKanaList.append(nextMecabWord);
					break;		// 次の語彙に進む
				} else {		// 次の語彙も一致しない場合、補完やスキップ
					qDebug() << "次の語彙も一致しません：MeCab語彙 = " << mecabWord;
					// 必要に応じてその語彙をスキップしたり、補完したりします
					openjtalkKanaList.append("[誤認識] " + mecabWord);  // 誤認識として＆mecabと語彙数を合わすために追加
				}
			}
		}
	}
	if (startPos < openjtalkReading.length()) {		// 最後の部分を追加
		openjtalkKanaList.append(openjtalkReading.mid(startPos));  // 残りの部分を追加
	}
	return openjtalkKanaList;
}


#include <QString>
#include <QRegularExpression>
#include <QVector>
#include <QPair>


// 漢字を含むか判定
bool containsKanji(const QString &text)
{
    for (const QChar &ch : text) {
        uint code = ch.unicode();
        if ((code >= 0x4E00 && code <= 0x9FFF) ||   // CJK統合漢字
            (code >= 0x3400 && code <= 0x4DBF) ||   // 拡張A
            (code >= 0xF900 && code <= 0xFAFF) ||   // 互換漢字
            code == 0x3005 ||   // 々
            code == 0x3006 ||   // 〆
            code == 0x30F5 ||   // ヵ
            code == 0x30F6) {   // ヶ
            return true;
        }
    }
    return false;
}


// アルファベットのみか判定
bool isAlphabetOnly(const QString &text)
{
    static const QRegularExpression reAlpha("^[A-Za-zＡ-Ｚａ-ｚ]+$");
    return reAlpha.match(text).hasMatch();
}


// 数字のみか判定
bool isNumericOnly(const QString &text)
{
    static const QRegularExpression reNum("^[0-9０-９]+$");
    return reNum.match(text).hasMatch();
}


// 登録対象かどうか判定
bool shouldRegisterWord(const QString &surface, const QString &reading, bool isPrevKana = false)
{
    if (surface.isEmpty() || reading.isEmpty())
        return false;

    // 1. 漢字を含むなら無条件で登録
    if (containsKanji(surface))
        return true;

    // 2. 前置語彙の場合は例外的に許可（かな・数字・アルファベットすべて対象）
    if (isPrevKana)
        return true;

    // 3. アルファベット表層かつ読みがカナなら登録候補
    if (isAlphabetOnly(surface)) {
        if (reading.contains(QRegularExpression("^[ァ-ヶー]+$")))
            return true;
        return false; // 読みがない場合はスキップ
    }

    // 4. 数字表層かつ読みがカナならオプション登録
    if (isNumericOnly(surface)) {
        if (reading.contains(QRegularExpression("^[ァ-ヶー]+$")))
            return true;
        return false;
    }

    // 5. かなのみは登録しない
    return false;
}


// ----------------------------------------
// 1. ひらがな→カタカナ変換（Juman++対策）
// ----------------------------------------
QString hiraganaToKatakana(const QString &src)
{
    QString result = src;
    for (int i = 0; i < result.size(); ++i) {
        QChar ch = result[i];
        if (ch.unicode() >= 0x3041 && ch.unicode() <= 0x3096) {
            result[i] = QChar(ch.unicode() + 0x60); // ひらがな→カタカナ
        }
    }
    return result;
}


// ----------------------------------------
// 2. 空白削除（全角・半角対応）
// ----------------------------------------
QString removeSpaces(const QString &src)
{
    QString result = src;
    result.replace(QRegularExpression("[ 　]+"), ""); // 半角スペース＋全角スペース
    return result;
}


// ----------------------------------------
// 3. VoiceVox寄せ（長音・母音補正）
// ----------------------------------------
QString convertKanaForVoiceVox(const QString &src)
{
    QString result = src;

    static const QVector<QPair<QString, QString>> rules = {
        // ォ段+ウ（長音オ列）
        { "ロウ", "ロオ" }, { "ロー", "ロオ" },
        { "コウ", "コオ" }, { "コー", "コオ" },
        { "ゴウ", "ゴオ" }, { "ゴー", "ゴオ" },
        { "ソウ", "ソオ" }, { "ソー", "ソオ" },
        { "ゾウ", "ゾオ" }, { "ゾー", "ゾオ" },
        { "トウ", "トオ" }, { "トー", "トオ" },
        { "ドウ", "ドオ" }, { "ドー", "ドオ" },
        { "ノウ", "ノオ" }, { "ノー", "ノオ" },
        { "ホウ", "ホオ" }, { "ホー", "ホオ" },
        { "ボウ", "ボオ" }, { "ボー", "ボオ" },
        { "ポウ", "ポオ" }, { "ポー", "ポオ" },
        { "モウ", "モオ" }, { "モー", "モオ" },
        { "ヨウ", "ヨオ" }, { "ヨー", "ヨオ" },
        { "オウ", "オオ" }, { "オー", "オオ" },
        // 拗音+ウ（ョウ系 — 複合ルールより前に個別処理）
        { "キョウ", "キョオ" }, { "キョー", "キョオ" },
        { "ギョウ", "ギョオ" }, { "ギョー", "ギョオ" },
        { "ショウ", "ショオ" }, { "ショー", "ショオ" },
        { "ジョウ", "ジョオ" }, { "ジョー", "ジョオ" },
        { "チョウ", "チョオ" }, { "チョー", "チョオ" },
        { "ニョウ", "ニョオ" }, { "ニョー", "ニョオ" },
        { "ヒョウ", "ヒョオ" }, { "ヒョー", "ヒョオ" },
        { "ビョウ", "ビョオ" }, { "ビョー", "ビョオ" },
        { "ピョウ", "ピョオ" }, { "ピョー", "ピョオ" },
        { "ミョウ", "ミョオ" }, { "ミョー", "ミョオ" },
        { "リョウ", "リョオ" }, { "リョー", "リョオ" },
        { "ョウ",   "ョオ"   }, { "ョー",   "ョオ"   }, // 残余
        // ウ段長音
        { "ユウ", "ユウ" }, { "ユー", "ユウ" },
        { "ュウ", "ュウ" }, { "ュー", "ュウ" },
        { "ウー", "ウウ" },
        // その他長音
        { "アー", "アア" }, { "イー", "イイ" },
        { "エー", "エエ" }, { "ナー", "ナア" },
        { "リィ", "リイ" }, { "ミー", "ミイ" },
        { "ニィ", "ニイ" }
    };

    for (const auto &rule : rules) {
        result.replace(rule.first, rule.second);
    }
    return result;
}


// ----------------------------------------
// 4. 記号・特殊文字除去（最後に適用）
// ----------------------------------------
QString removeSymbols(const QString &src)
{
    static const QRegularExpression reSymbols(
        "[「」『』【】《》〈〉〔〕［］"
        "＜＞≪≫"
        "☆★●○◆◇■□△▲▼▽※"
        "・…‥"
        "—―〜"          // ー（長音符）は normForCmp で除去するためここでは残す
        "！!？?：:、，．。／\\\\｜"
        "（）(){}\\[\\]"
        "＋\\-＝=←→↑↓"
        "￥$%#@~\\^]"   // ] はここで文字クラスを閉じる、^ はエスケープ
    );

    QString result = src;
    result.remove(reSymbols);
    result.replace(QRegularExpression("、、+"), "、"); // 二重読点は1つに
    return result;
}


// ----------------------------------------
// 5. VoiceVox比較用 正規化関数
// ----------------------------------------
QString normalizeForVoiceVoxComparison(const QString &src, bool isJuman = false)
{
    QString result = src;

    // 1. Juman++ならひらがな→カタカナ
    if (isJuman) {
        result = hiraganaToKatakana(result);
    }

    // 3. VoiceVox寄せ
    result = convertKanaForVoiceVox(result);

    // 4. 記号除去（最後）
    result = removeSymbols(result);

//    // 2. 空白削除
//    result = removeSpaces(result);

    return result;
}


#if 1

void registerMecabTokensToDb(
    VocabularyDb &vocabDb,
    const QVector<Token> &mecabTokens,
    const QString &example,
    const int linenumber
) {
    for (int i = 0; i < mecabTokens.size(); ++i) {
        const Token &token = mecabTokens[i];

        // 漢字を含まない語彙は対象外
        if (!containsKanji(token.surface))
            continue;

        // 前後トークンの品詞ID取得（文頭/文末は 8=記号,空白 を仮定）
        unsigned short prevPos = (i > 0)
            ? mecabTokens[i - 1].mecabPosid : 8;
        unsigned short nextPos = (i + 1 < mecabTokens.size())
            ? mecabTokens[i + 1].mecabPosid : 8;
        QString prevPosStr = QString::number(prevPos);
        QString nextPosStr = QString::number(nextPos);
        // ConfirmRequestDb は prevKana（前トークンの読み）を使う
        QString prevKana = (i > 0) ? mecabTokens[i - 1].reading : QString();

        // エントリ作成
        VocabEntry entry;
        entry.kanji   = token.surface;
        entry.reading = token.reading;
        entry.source  = "auto";
        entry.splitInfo.clear();

        // VocabularyDb に未登録なら登録（全エンジン一致確定語彙）
        if (!vocabDb.exists(entry.kanji, entry.reading, prevPosStr, nextPosStr)) {
            vocabDb.insertEntry(entry, token.mecabPosid, prevPos, nextPos);
        }
    }
}

#else

void registerMecabTokensToDb(
    VocabDb &vocabDb,
    const QVector<Token> &mecabTokens,
    const QString &example,
	const int linenumber
) {
    for (int i = 0; i < mecabTokens.size(); ++i) {
        const Token &token = mecabTokens[i];

        // 漢字交じり語彙のみ登録
        if (!containsKanji(token.surface))
            continue;

		QString prevKana;
		unsigned short prevPos;
		if (i > 0)
		{	prevKana = mecabTokens[i - 1].reading;	// 文中は直前の読みをprevKanaに
			prevPos = mecabTokens[i - 1].mecabPosid;
		}
		else
		{	prevKana = QString("");	// 文頭の場合は空文字
			prevPos = 8;			// 記号,空白,*,* 8
		}
//        // 登録済みかチェック
//        if (vocabDb.exists(token.surface, token.reading, prevKana))
//            continue;

        // 登録データ作成
        VocabEntry entry;
        entry.kanji   = token.surface;
        entry.reading = token.reading;
        entry.source  = "auto";
        entry.splitInfo.clear();

        // DB登録
#if 1
	vocabDb.registerIfNotExists(
		entry,
		token.mecabPosid,
		linenumber,
		prevPos,
		prevKana,
		example );
#else
	vocabDb.registerIfNotExists(entry, token.mecabPosid, example, prevKana);
#endif
	}
}
#endif


void handleReadingMismatch(
    VocabDb &vocabDb,
    const QVector<Token> &mecabTokens,
	const int lineNumber,
    const QString &mecabFull,
    const QString &jumanFull,
    const QString &example
) {
    qDebug() << "[WARN] 全文読み不一致!";
    qDebug() << "MeCab:" << mecabFull;
    qDebug() << "Juman:" << jumanFull;

    int offset = 0;

    for (int i = 0; i < mecabTokens.size(); ++i) {
        const auto &token = mecabTokens[i];
        int len = token.reading.size();

        QString jumanCandidate = jumanFull.mid(offset, len);
        offset += len;

        // ========== 1. 読み一致 → 確定語彙をDB登録 ==========
        if (token.reading == jumanCandidate) {
            qDebug() << "[OK]" << token.surface << token.reading;

            if (!containsKanji(token.surface)) {
                continue;  // かなのみはスキップ
            }

            // 前置語彙の取得
            QString prevKana;
            unsigned short prevPos = 8; // デフォルト空白
            if (i > 0) {
                prevKana = mecabTokens[i - 1].reading;
                prevPos  = mecabTokens[i - 1].mecabPosid;
            }

            VocabEntry entry;
            entry.kanji   = token.surface;
            entry.reading = token.reading;
            entry.source  = "AI-CONFIRMED";

            vocabDb.registerIfNotExists(
                entry,
                token.mecabPosid,
                prevPos,
				lineNumber,
                prevKana,
                example
            );
            continue;
        }

        // ========== 2. 読み不一致 → 未確定候補をFIFO登録 ==========
        qDebug() << "[NG]" << token.surface
                 << "MeCab=" << token.reading
                 << "Juman候補=" << jumanCandidate;

        if (!containsKanji(token.surface)) {
            continue;  // かな・数字のみは無視
        }

        QString prevKana;
        unsigned short prevPos = 8;
        if (i > 0) {
            prevKana = mecabTokens[i - 1].reading;
            prevPos  = mecabTokens[i - 1].mecabPosid;
        }

        UnconfirmedLine line;
        line.id = 0;
        line.filePath = "";
        line.lineNumber = 0;
        line.originalText = example;
        line.readings["mecab"] = token.reading;
        line.readings["juman"] = jumanCandidate;
        line.isCorpusOutput = false;

        vocabDb.registerFromUnconfirmed(
            line,
            token.mecabPosid,
            prevPos,
            prevKana,
            example
        );
    }
}


QVector<Token> parseMecabOutput(const QString &orgText, const QString &yomi, QVector<unsigned short> mecabPosid)
{	QVector<Token> tokens;
	int i = 0;

	const QStringList orgTexts = orgText.split(" ");
	const QStringList yomis = yomi.split(" ");
	for (const QString &surface : orgTexts) {
		Token token;
		token.surface = surface;
		token.mecabPosid = ( i < mecabPosid.size())? mecabPosid[i]: 8;	// 記号,空白,*,* 8
		token.reading = (i < yomis.size()) ? yomis[i] : QString();
		++i;
		token.isUnknown = false;
		tokens.append(token);
	}
    return tokens;
}

static QString buildReadingsJson(const QString& source,
                                 const QString& mecabReading,
                                 const QStringList& jmdictReadings,
                                 const QString& example = {},
                                 const QString& voicevoxReading = {},
                                 const QStringList& jumanppReadings = {},
                                 const QVector<Token>& allTokens = {},
                                 const QVector<QString>& vvoxPerToken = {},
                                 const QString& sentenceVvoxKana = {},
                                 int posid = 0,
                                 int prevPosid = 0,
                                 int nextPosid = 0)
{
    QJsonObject obj;
    obj["source"]   = source;
    obj["mecab"]    = mecabReading;
    obj["voicevox"] = voicevoxReading;
    obj["example"]  = example;
    obj["filePath"] = ProfileManager::instance().GetCurrentFilePath();
    if (posid > 0)     obj["posid"]     = posid;
    if (prevPosid > 0) obj["prevPosid"] = prevPosid;
    if (nextPosid > 0) obj["nextPosid"] = nextPosid;
    QJsonArray jumanArr;
    for (const QString& r : jumanppReadings)
        jumanArr.append(r);
    obj["jumanpp"] = jumanArr;
    QJsonArray arr;
    for (const QString& r : jmdictReadings)
        arr.append(r);
    obj["jmdict"] = arr;

    // トークン配列: WakatiCorrectionWidget のトークンナビ用
    if (!allTokens.isEmpty()) {
        static const QRegularExpression reKanji("[一-龯々〆ヵヶ]");
        QJsonArray tokArr;
        for (int j = 0; j < allTokens.size(); ++j) {
            const Token& t = allTokens[j];
            if (t.surface.isEmpty() || t.surface == "ンテウト" || t.surface == "ンテク") continue;
            QJsonObject tok;
            tok["surface"] = t.surface;
            tok["mecab"]   = (t.reading == "×") ? QString() : t.reading;
            tok["kanji"]   = reKanji.match(t.surface).hasMatch();
            tok["posid"]   = (int)t.mecabPosid;
            if (j < vvoxPerToken.size() && !vvoxPerToken[j].isEmpty())
                tok["vvox"] = vvoxPerToken[j];
            tokArr.append(tok);
        }
        obj["tokens"]       = tokArr;
        obj["voicevoxKana"] = sentenceVvoxKana.isEmpty() ? voicevoxReading : sentenceVvoxKana;
    }

    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

// JMdict/広辞苑で読みを確定できた未知語を、出現文脈付きで自動学習へ回す。
// 現在ロード中の辞書ではまだ未知語だが、対象ノードの読み/発音を確定読みに
// 置き換えたコーパスは、次回辞書ビルドで先にai_output_dict.csvを取り込むため有効になる。
static bool appendUnknownContextToAutoCorpus(const QString& rawText,
                                             const QString& targetSurface,
                                             const QString& confirmedReading)
{
    if (rawText.isEmpty() || targetSurface.isEmpty() || confirmedReading.isEmpty())
        return false;

    auto& wrapper = MecabDllWrapper::instance();
    if (!wrapper.load("libmecab64.dll")) return false;
    mecab_model_t* model = wrapper.getSharedModel();
    if (!model) return false;
    mecab_t* tagger = wrapper.createTagger(model);
    mecab_lattice_t* lattice = wrapper.createLattice(model);
    if (!tagger || !lattice) {
        if (lattice) wrapper.destroyLattice(lattice);
        if (tagger) wrapper.destroyTagger(tagger);
        return false;
    }

    const QByteArray utf8 = rawText.toUtf8();
    wrapper.setSentence(lattice, utf8.constData());
    wrapper.parseLattice(tagger, lattice);
    struct CorpusToken { QString surface; QString feature; };
    QVector<CorpusToken> tokens;
    for (const mecab_node_t* node = wrapper.getBosNode(lattice); node; node = node->next) {
        if (node->stat == MECAB_BOS_NODE || node->stat == MECAB_EOS_NODE) continue;
        tokens.append({ QString::fromUtf8(node->surface, node->length),
                        QString::fromUtf8(node->feature) });
    }
    wrapper.destroyLattice(lattice);
    wrapper.destroyTagger(tagger);

    bool replaced = false;
    for (int i = 0; i < tokens.size(); ++i) {
        if (tokens[i].surface != targetSurface || i < 2 || i + 2 >= tokens.size()) continue;
        QStringList fields = tokens[i].feature.split(u',');
        if (fields.size() <= 8) continue;
        fields[7] = confirmedReading;
        fields[8] = confirmedReading;
        tokens[i].feature = fields.join(u',');
        replaced = true;
    }
    if (!replaced) {
        qDebug() << "[AutoCorpus/unknown] skipped (insufficient context or token mismatch):"
                 << targetSurface;
        return false;
    }

    const QString seedDir = ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder + "/seed";
    if (seedDir == "/seed") return false;
    QDir().mkpath(seedDir);
    const QString corpusPath = seedDir + "/autocorpus.txt";
    QLockFile lock(corpusPath + ".lock");
    lock.setStaleLockTime(30000);
    if (!lock.tryLock(5000)) return false;

    QString block;
    QTextStream blockOut(&block);
    for (const CorpusToken& token : tokens)
        blockOut << token.surface << '\t' << token.feature << '\n';
    blockOut << "EOS\n";

    QFile corpus(corpusPath);
    if (corpus.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QString existing = QString::fromUtf8(corpus.readAll());
        corpus.close();
        if (existing.contains(block)) {
            lock.unlock();
            qDebug() << "[AutoCorpus/unknown] duplicate skipped:" << targetSurface;
            return true;
        }
    }
    if (!corpus.open(QIODevice::Append | QIODevice::Text)) {
        lock.unlock();
        return false;
    }
    QTextStream out(&corpus);
    out.setEncoding(QStringConverter::Utf8);
    out << block;
    out.flush();
    corpus.close();
    lock.unlock();
    qDebug() << "[AutoCorpus/unknown] appended:" << targetSurface
             << "->" << confirmedReading << "in:" << rawText;
    return true;
}

void AnalysisThread::run() {
    // force_confirm.txt のロード（MeCab/VoiceVox一致でも強制確認キューに登録する語彙）
    ForceConfirmManager& forceConfirmMgr = ForceConfirmManager::instance();
    QDir().mkpath(ProfileManager::forceConfirmDir());
    forceConfirmMgr.setAppDir(ProfileManager::forceConfirmDir());
    forceConfirmMgr.load();

    // force_confirm の今セッション内重複防止用セット（Play1回ごとにリセット）
    // キー: "surface\tlineNumber" — 同一行の同一語彙は1セッション1登録
    QSet<QString> forceConfirmSessionSet;

    // DB初期化（スレッド内で接続を開く）
    bool dbOk = confirmDb_.createTables();
    qDebug() << "AnalysisThread: confirmDb createTables=" << dbOk
             << "cwd=" << QDir::currentPath()
             << "dbError=" << QSqlDatabase::database().lastError().text();

    const QString aiOutputDictPath = ProfileManager::aiOutputDictPath();
    dictFile.setFileName(aiOutputDictPath);
	loadKnownWordsIfNecessary(aiOutputDictPath);

    // 再生キュー（容量4）が2件まで先読みできるまでは、低優先度の誤読ポスト処理を
    // 保留する。Pause/Stop中は読み上げ前解析とJuman++を競合しないため、従来どおり
    // ポスト処理を進めてキューを消化する。
    constexpr int kPlaybackPrefetchForPostProcessing = 2;
    bool postProcessingDeferredLogged = false;
    PipelineWaitTrace playbackPriorityWait("AnalysisPost", "playback-prefetch-below-2");
    PlayState lastPostProcessingState = PlayStateManager::instance().getPlayState();
    bool waitingForInitialPlaybackPrefetch = (lastPostProcessingState == PlayState::Play);
    auto shouldDeferPostProcessing = [&]() {
        const PlayState currentState = PlayStateManager::instance().getPlayState();
        if (currentState != lastPostProcessingState) {
            // 非Play→Playの開始時だけ、再生キュー2件の初期先読みを待つ。
            waitingForInitialPlaybackPrefetch =
                (currentState == PlayState::Play && lastPostProcessingState != PlayState::Play);
            lastPostProcessingState = currentState;
        }
        if (currentState != PlayState::Play) {
            waitingForInitialPlaybackPrefetch = false;
            return false;
        }
        if (waitingForInitialPlaybackPrefetch
            && playbackQueue.size() >= kPlaybackPrefetchForPostProcessing) {
            // 一度2件に達したら、このPlay期間中は減っても再保留しない。
            waitingForInitialPlaybackPrefetch = false;
        }
        return waitingForInitialPlaybackPrefetch;
    };

    while (running) {
        bool processed = false;
        AiAnalysisEntry aiEntry;
        const bool deferPostProcessing = shouldDeferPostProcessing();
        playbackPriorityWait.setWaiting(deferPostProcessing);
        if (deferPostProcessing) {
            if (!postProcessingDeferredLogged && !aiAnalysisQueue.empty()) {
                qDebug() << "[AnalysisThread] defer post-processing until playback prefetch:"
                         << playbackQueue.size() << "/"
                         << kPlaybackPrefetchForPostProcessing;
                postProcessingDeferredLogged = true;
            }
        } else {
            if (postProcessingDeferredLogged) {
                qDebug() << "[AnalysisThread] resume post-processing; playback prefetch="
                         << playbackQueue.size();
                postProcessingDeferredLogged = false;
            }
        }
        if (!deferPostProcessing && aiAnalysisQueue.tryDequeue(aiEntry)) {
			// 設定をOFFにした時点で残っていた学習用キューも、重い峻別処理をせず破棄する。
			if (!ProfileManager::instance().settings().other.misreadPostProcessingEnabled) {
				processed = true;
				continue;
			}
			logKanaMismatch(aiEntry);

			// ★ trimmed() を使わず直接 split(' ') する
			// 根拠: textResult / kanaResult はどちらも「各トークン後に ' ' を付加」して構築される。
			//   CVS が先頭トークンの kana を空文字列化すると mecabKana に leading-space が生まれるが、
			//   trimmed() するとその space が消えて rawKanas が1要素短くなってズレる。
			//   trimmed() しなければ leading-space → leading "" として残り、rawSurfaces の先頭トークンと対応。
			//   中間トークンの kana が空になった場合も space は残るため double-space → "" で対応位置が保たれる。
			//   trailing "" は containsKanji("") == false で自然にスキップされる。
			QStringList rawSurfaces = aiEntry.originalText.split(' ');
			QStringList rawKanas    = aiEntry.mecabKana.split(' ');

			// Juman++ 入力：記号除去した連続テキスト
			static const QRegularExpression reHalfSymbols(R"([.,\-!?;:()\[\]{}'"\/\\%&*+<>=@#^~`_|$])");
			QString jumanInput;
			for (const QString& s : rawSurfaces) {
				QString t = removeSymbols(s);
				t.remove(reHalfSymbols);
				t.remove('\n');
				t.remove('\r');
				jumanInput += t;
			}
			// PreVoiceVoxAnalysisThread が既に呼び出し済みであれば再利用（2重呼び出し防止）
			QMap<QString, QStringList> jumanMap = aiEntry.jumanMap;
			if (jumanMap.isEmpty() && ProfileManager::instance().settings().jyuman.isJumanEnabled()) {
                // 項目を取り出した直後にPause/Stop→Playへ変わる場合もある。
                // そのときはリアルタイム側の先読みが回復するまでJuman++を譲る。
                while (running && shouldDeferPostProcessing())
                    QThread::msleep(20);
                if (!running) break;
				jumanMap = getJumanppTokenMap(jumanInput, true);
				// 再生再開によって低優先度Jumanが中断された場合は、解析項目を
				// 捨てずに末尾へ戻し、発声先読みが回復してから再処理する。
				if (jumanMap.isEmpty() && shouldDeferPostProcessing()) {
					aiAnalysisQueue.push(aiEntry);
					processed = true;
					continue;
				}
            }

			// mecabTokens をトークン単位で構築（rawSurfaces[j] / rawKanas[j] が常に対応）
			QVector<Token> mecabTokens;
			mecabTokens.reserve(rawSurfaces.size());
			for (int j = 0; j < rawSurfaces.size(); ++j) {
				Token tok;
				tok.surface    = rawSurfaces[j];
				tok.mecabPosid = (j < (int)aiEntry.mecabPosid.size()) ? aiEntry.mecabPosid[j] : 8;
				tok.isUnknown  = false;
				QString k = (j < rawKanas.size()) ? rawKanas[j] : QString();
				k.remove("、").remove("。").remove("ンテウト").remove("ンテク");
				tok.reading = k;
				mecabTokens.append(tok);
			}

			// DB登録用テキスト（記号あり原文 wakati）
			QString displayText = aiEntry.originalText.trimmed();

			// VoiceVox per-token 読みを rawKanas の文字数でアライメント
			// ・rawKanas[j] は CVS 適用済み・removeSymbols 未適用のため ー が残っており
			//   VoiceVox kana（ー を mora 単位で保持）と文字数が一致する
			// ・ンテク / ンテウト は VoiceVox で「、」で表されるが、直前に「ッ」等が付く場合がある
			QVector<QString> vvoxPerToken(mecabTokens.size());
			{
				QString vvoxCompact = aiEntry.openjtalkKana;
				vvoxCompact.remove(' ');
				vvoxCompact.remove('_');  // アクセント境界マーカーを除去（rawKanas側には存在しない）
				// VoiceVox がそのまま出力する記号（？！等）を除去し、カナ・長音符・読点・句点のみ残す
				// ？ は rawKanas 側では CVS で "" になるが vvoxCompact には残るためズレの原因になる
				// \u はPCRE2未定義→\x{XXXX} を使う
				static const QRegularExpression reVvoxNonKana(R"([^\x{3041}-\x{30FC}\x{3001}\x{3002}])");
				vvoxCompact.remove(reVvoxNonKana);
				// predictKana失敗時、fentry.voicevoxKana は entry.mecabKana のフォールバックコピーになる
				// （PreVoiceVoxAnalysisThread.cpp参照）。この場合 mecabKana内の「ンテク」「ンテウト」
				// プレースホルダーがそのまま vvoxCompact に literal文字列として混入し、下のンテク/ンテウト
				// 判定（「、」1文字を探す処理）がヒットせず pos が進まないため誤って [AlignMISS] になる。
				// くてん・とうてん以外の部分だけを比較対象にするため、先に除去しておく。
				vvoxCompact.remove(QStringLiteral("ンテク"));
				vvoxCompact.remove(QStringLiteral("ンテウト"));
				static const QRegularExpression reNonKana(R"([A-Za-z0-9！-～])");
				int pos = 0;
				bool needResync = false;  // 非カナトークン通過後に再同期が必要
				for (int j = 0; j < rawKanas.size() && j < mecabTokens.size(); ++j) {
					const QString& rawK = rawKanas[j];
					if (rawK == "ンテク" || rawK == "ンテウト") {
						// VoiceVox は句読点を「、」で表すが、直前に「ッ」を挿入する場合がある
						// → ッ のみ読み飛ばして「、」を探す（それ以外のカナが来たら探索終了）
						for (int lookahead = 0; lookahead <= 2; ++lookahead) {
							int p = pos + lookahead;
							if (p >= vvoxCompact.length()) break;
							QChar c = vvoxCompact[p];
							if (c == QChar(u'、')) {
								pos = p + 1;
								break;
							}
							if (c != QChar(u'ッ')) break;  // ッ以外のカナが来たら探索終了
						}
						// vvoxPerToken[j] は空のまま
					} else if (rawK == "×" || rawK.isEmpty()) {
						// 未知語プレースホルダー / 空: VoiceVox 読み文字数不明のため消費しない
					} else if (reNonKana.match(rawK).hasMatch()) {
						// ASCII・数字混在トークン（PDF, USB, 123等）:
						// VoiceVox出力文字数が不明なのでスキップし、次カナトークンで再同期する
						needResync = true;
					} else {
						int len = rawK.length();
						if (len > 0) {
							if (needResync) {
								// 前方検索: vvoxCompact[pos..] の中から rawK の出現位置を探す
								int found = vvoxCompact.indexOf(rawK, pos);
								if (found >= 0)
									pos = found;  // 見つかった位置まで飛ばす
								needResync = false;
							}
							if (pos + len <= vvoxCompact.length()) {
								vvoxPerToken[j] = vvoxCompact.mid(pos, len);
								pos += len;
							}
						}
					}
				}
					// アライメントがずれている場合のみログ出力
				if (pos != vvoxCompact.length()) {
					qDebug() << "[AlignMISS] text=" << aiEntry.originalText.left(40);
					qDebug() << "[AlignMISS] rawKanas=" << rawKanas;
					qDebug() << "[AlignMISS] vvoxCompact=" << vvoxCompact;
					qDebug() << "[AlignMISS] finalPos=" << pos << "vvoxLen=" << vvoxCompact.length();
					logQueue.push(QString("[AlignMISS] %1").arg(aiEntry.originalText.left(40)));
					logQueue.push(QString("  MeCab: %1").arg(rawKanas.join(' ')));
					logQueue.push(QString("  VoiceVox: %1").arg(vvoxCompact));
				}
			}

			auto normForCmp = [](const QString& s) {
				QString r = removeSpaces(s);
				r.remove(QChar(0x30FC));  // ー
				r.remove(QChar(0x2212));  // −
				r.remove(QChar(0x2015));  // ―
				// 同音異表記を統一（比較用のみ、表示には影響しない）
				r.replace(QChar(u'ヂ'), QChar(u'ジ'));  // ヂ=ジ
				r.replace(QChar(u'ヅ'), QChar(u'ズ'));  // ヅ=ズ
				r.replace(QChar(u'ヲ'), QChar(u'オ'));  // ヲ=オ
				r.replace(QChar(u'ヘ'), QChar(u'エ'));  // へ(助詞)=エ
				r.replace(QChar(u'ハ'), QChar(u'ワ'));  // は(助詞)=ワ
				return r;
			};

			// トークン単位で MeCab vs Juman++ を照合
			// ★ DB補正済みトークンの touch 用（ループ外で一度だけ開く）
			VocabularyDb touchDb(ProfileManager::vocabDbPath());
			bool anyMismatch = false;
			for (int i = 0; i < mecabTokens.size(); ++i) {
				const Token& tok = mecabTokens[i];
				if (!containsKanji(tok.surface)) continue;

				// ★ DB補正済みトークンはミスマッチ検出対象外
				if (i < aiEntry.dbCorrected.size() && aiEntry.dbCorrected[i]) {
					// updated_at のみ更新（使用実績記録）
					Vocabulary query;
					query.surface  = tok.surface;
					query.pos      = QString::number(tok.mecabPosid);
					// i==0かつ前チャンク末尾品詞がある場合はそれをprev_posに使う
					if (i > 0)
						query.prev_pos = QString::number(mecabTokens[i-1].mecabPosid);
					else if (aiEntry.prevChunkTailPosid > 0)
						query.prev_pos = QString::number(aiEntry.prevChunkTailPosid);
					query.next_pos = (i + 1 < mecabTokens.size())
					                 ? QString::number(mecabTokens[i+1].mecabPosid) : QString();
					Vocabulary result;
					if (touchDb.lookupReading(result, query)) {
						touchDb.touchEntry(result);  // updated_at 更新のみ（新行を作らない）
						logQueue.push(QString("[DB補正] %1 → %2 (L:%3)")
							.arg(tok.surface, result.reading)
							.arg(aiEntry.lineNumber));
					}
					continue;
				}

				// tok.reading は parseMecabOutput で surface と同じインデックスで対応付けられた読み
				QString mecabReading = tok.reading;
				QString mecabNorm    = normForCmp(normalizeForVoiceVoxComparison(mecabReading));
				QStringList jumanReadings = jumanMap.value(tok.surface);
				QString jumanReading = jumanReadings.value(0);
				QString jumanNorm    = jumanReading.isEmpty()
				                      ? QString()
				                      : normForCmp(normalizeForVoiceVoxComparison(jumanReading, true));

				// voicevox per-token 読み（buildReadingsJson 用）
				QString vvoxReading = vvoxPerToken.value(i);
				QString vvoxNorm    = vvoxReading.isEmpty()
				                     ? QString()
				                     : normForCmp(normalizeForVoiceVoxComparison(vvoxReading));

				// Juman++ なし → force_confirm 対象なら登録してスキップ、それ以外はスキップ
				if (jumanNorm.isEmpty()) {
#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
					if (forceConfirmMgr.shouldRegister(tok.surface, mecabReading)) {
						QString fcKey = tok.surface + '\t' + QString::number(aiEntry.lineNumber);
						if (!forceConfirmSessionSet.contains(fcKey)) {
							forceConfirmSessionSet.insert(fcKey);
							VocabEntry fve;
							fve.kanji   = tok.surface;
							fve.reading = mecabReading;
							fve.source  = "force_confirm";
							unsigned short fPrevPos = (i > 0) ? mecabTokens[i-1].mecabPosid
							                        : (aiEntry.prevChunkTailPosid > 0 ? aiEntry.prevChunkTailPosid : 8);
							QString fPrevKana = (i > 0) ? mecabTokens[i-1].reading : QString();
							QStringList fJmdict = jmdict_.lookupReadings(tok.surface);
							int fNextPosid = (i+1 < mecabTokens.size()) ? (int)mecabTokens[i+1].mecabPosid : 0;
							QString fRJson = buildReadingsJson("force_confirm", mecabReading, fJmdict,
							                                  aiEntry.originalText.trimmed(),
							                                  vvoxReading, jumanReadings,
							                                  mecabTokens, vvoxPerToken,
							                                  aiEntry.openjtalkKana,
							                                  (int)tok.mecabPosid, (int)fPrevPos, fNextPosid);
							confirmDb_.registerForceConfirm(fve, tok.mecabPosid, aiEntry.lineNumber,
							                               fPrevPos, fPrevKana, displayText, fRJson);
							logQueue.push(QString("[要確認] %1 → %2 (L:%3) ※force_confirm")
							              .arg(tok.surface, mecabReading)
							              .arg(aiEntry.lineNumber));
						}
					}
#endif
					continue;
				}

			// Juman++ あり: 1候補でも MeCab と一致 → スキップ（全候補不一致のみ報告）
				bool anyJumanMatch = false;
				for (const QString& jr : jumanReadings) {
					QString jn = normForCmp(normalizeForVoiceVoxComparison(jr, true));
					if (jn == mecabNorm) { anyJumanMatch = true; break; }
				}
				if (anyJumanMatch) {
					// MeCab/Juman++ 一致でも force_confirm リストに載っていれば強制登録
#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
					if (forceConfirmMgr.shouldRegister(tok.surface, mecabReading)) {
						QString fcKey = tok.surface + '\t' + QString::number(aiEntry.lineNumber);
						if (!forceConfirmSessionSet.contains(fcKey)) {
							forceConfirmSessionSet.insert(fcKey);
							VocabEntry fve;
							fve.kanji   = tok.surface;
							fve.reading = mecabReading;
							fve.source  = "force_confirm";
							unsigned short fPrevPos = (i > 0) ? mecabTokens[i-1].mecabPosid
							                        : (aiEntry.prevChunkTailPosid > 0 ? aiEntry.prevChunkTailPosid : 8);
							QString fPrevKana = (i > 0) ? mecabTokens[i-1].reading : QString();
							QStringList fJmdict = jmdict_.lookupReadings(tok.surface);
							int fNextPosid = (i+1 < mecabTokens.size()) ? (int)mecabTokens[i+1].mecabPosid : 0;
							QString fRJson = buildReadingsJson("force_confirm", mecabReading, fJmdict,
							                                  aiEntry.originalText.trimmed(),
							                                  vvoxReading, jumanReadings,
							                                  mecabTokens, vvoxPerToken,
							                                  aiEntry.openjtalkKana,
							                                  (int)tok.mecabPosid, (int)fPrevPos, fNextPosid);
							confirmDb_.registerForceConfirm(fve, tok.mecabPosid, aiEntry.lineNumber,
							                               fPrevPos, fPrevKana, displayText, fRJson);
							logQueue.push(QString("[要確認] %1 → %2 (L:%3) ※force_confirm")
							              .arg(tok.surface, mecabReading)
							              .arg(aiEntry.lineNumber));
						}
					}
#endif
					continue;
				}

				anyMismatch = true;
				qDebug() << "[INFO] トークン不一致 surface=" << tok.surface
				         << "mecab=" << mecabNorm << "juman=" << jumanReadings;
				VocabEntry ve;
				ve.kanji   = tok.surface;
				ve.reading = mecabReading;
				ve.source  = "mismatch";
				QString prevKana;
				unsigned short prevPos = 8;
				if (i > 0) {
					prevKana = mecabTokens[i - 1].reading;
					prevPos  = mecabTokens[i - 1].mecabPosid;
				} else if (aiEntry.prevChunkTailPosid > 0) {
					// チャンク先頭トークン：前チャンク末尾品詞を使う
					prevPos = aiEntry.prevChunkTailPosid;
				}
				QStringList jmdictHits = jmdict_.lookupReadings(tok.surface);
				// example には removeSymbols 前の表層形 wakati を保存（ウィジェットで原文再構成に使う）
				QString rawExample = aiEntry.originalText.trimmed();
				int nextPosid = (i + 1 < mecabTokens.size()) ? (int)mecabTokens[i+1].mecabPosid : 0;
				QString rJson = buildReadingsJson("mismatch", mecabReading, jmdictHits, rawExample,
				                                 vvoxReading, jumanReadings,
				                                 mecabTokens, vvoxPerToken,
				                                 aiEntry.openjtalkKana,
				                                 (int)tok.mecabPosid, (int)prevPos, nextPosid);
				// force_confirm リストに載っている語彙はミスマッチでも毎回登録
				// mismatch単独での自動登録は廃止（Juman++側の癖による誤検出が大半でキューが肥大化するため。
				// 誤読の発見は「聞いていて気付いた→手動一時停止登録」の運用に一本化）
#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
				if (forceConfirmMgr.shouldRegister(tok.surface, mecabReading)) {
					QString fcKey = tok.surface + '\t' + QString::number(aiEntry.lineNumber);
					if (!forceConfirmSessionSet.contains(fcKey)) {
						forceConfirmSessionSet.insert(fcKey);
						confirmDb_.registerForceConfirm(ve, tok.mecabPosid, aiEntry.lineNumber,
						                               prevPos, prevKana, displayText, rJson);
						logQueue.push(QString("[要確認] %1 → %2 (L:%3) ※force_confirm(mismatch)")
						              .arg(tok.surface, mecabReading)
						              .arg(aiEntry.lineNumber));
					}
				}
#endif
			}
			// 全トークン一致でも自動登録しない（誤読補正時のみ手動確認後に登録する設計）
            processed = true;
        }

        // 次に unknownKanaQueue をチェック
        AiAnalysisEntry kanaEntry;
        if (unknownWordQueue.tryDequeue(kanaEntry)) {
            writeUnknownKanaEntry(kanaEntry);  // ← 個別関数に委譲
            processed = true;
        }
        // どちらも空なら Stop チェック
        if (!processed) {
            auto s = PlayStateManager::instance().getPlayState();
            if (s == PlayState::Stop || s == PlayState::PreStop) {
                // キューが空になってから終了（Stop後もキューを最後まで処理する）
                if (!running) break;  // stop() が呼ばれたら終了
            }
            QThread::msleep(10);
        }
    }
    dictFile.close();
    qDebug() << "[AnalysisThread] gracefully stopped.";
}




bool isOutputDone(const QString& word) {
    return wordCounters.value(word, 0) == -1;
}


void AnalysisThread::loadKnownWordsIfNecessary(const QString& filepath)
{
//    if (!wordCounters.isEmpty()) return;

    QFile file(filepath);
    if (!file.exists()) return;

    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning() << "Failed to open known words file:" << filepath;
        return;
    }

    QTextStream in(&file);
    while (!in.atEnd()) {
        const QString line = in.readLine();
        QStringList parts = line.split(',');
        if (parts.isEmpty()) continue;

        QString surface = parts[0].trimmed();
        if (!surface.isEmpty())
            wordCounters[surface] = -1;
    }
    file.close();
}


void AnalysisThread::writeDictLine(const QString& csvLine)
{
    // 他プロセス（多重起動時等）との同時書き込みによるバイト単位の混在破損を防ぐ。
    // staleLockTimeはデフォルト30秒：異常終了でロックが残っても自動解除される。
    if (!dictLock_.tryLock(5000)) {
        qWarning() << "AnalysisThread: dictLock_ tryLock timeout, skip write:" << csvLine;
        return;
    }
    // 初回起動だけでは空のai_output_dict.csvを作らない。実際に辞書行を
    // 出力するときに初めて作成し、更新判定の誤通知を防ぐ。
    if (!dictFile.isOpen()) {
        QDir().mkpath(QFileInfo(dictFile.fileName()).absolutePath());
        if (!dictFile.open(QIODevice::Append | QIODevice::Text)) {
            qWarning() << "AnalysisThread: cannot open ai_output_dict.csv:"
                       << dictFile.fileName() << dictFile.errorString();
            dictLock_.unlock();
            return;
        }
        dictOut.setDevice(&dictFile);
    }
    dictFile.seek(dictFile.size());  // 他プロセスが追記した分に追いつく
    dictOut << csvLine << Qt::endl;
    dictOut.flush();
    dictLock_.unlock();
}

void AnalysisThread::writeUnknownKanaEntry(const AiAnalysisEntry& entry)
{// 長音記号だけ（ー）の連続を除外
	static const QRegularExpression reOnlyChoons(QStringLiteral("^[ー－―]+$")); // 全角ハイフン類も
// 記号や空白のみの語彙を除外（「…」「★」「!!」など）
	static const QRegularExpression reOnlySymbols(QStringLiteral("^[\\p{P}\\p{S}\\s]+$"));

    if (entry.sourceType != AiAnalysisEntry::UnknownByMecab)
        return;

    QStringList words = entry.originalText.split(' ', Qt::SkipEmptyParts);
    QStringList kanaList = entry.mecabKana.split(' ', Qt::KeepEmptyParts);  // 空を残す

    for (int i = 0; i < kanaList.size() && i < words.size(); ++i) {
        const QString& word = words[i];
		if (reOnlyChoons.match(word).hasMatch()) {
			continue; // 無意味な語彙なのでスキップ
		}
		if (reOnlySymbols.match(word).hasMatch()) {
			continue; // 記号だけ
		}
		if (isOutputDone(word))	continue;
        const QString& kana = kanaList[i];
		// "　"（全角スペース）はMeCab未登録語の仮読みプレースホルダー → 空扱いでJMdict補完へ
		const bool hasRealKana = !kana.isEmpty() && kana.trimmed() != "\u3000";

        if (hasRealKana) {
			// 漢字交じりの語彙のみ登録（カナだけ・数字だけの語彙は辞書として不要なので除外）
			if (!containsKanji(word)) continue;

			int count = wordCounters.value(word, 0);
			if (count <= 0) {
				QString csvLine = QString("%1,1285,1285,7000,名詞,一般,*,*,*,*,%1,%2,*,*,*")
									  .arg(word, kana);
				writeDictLine(csvLine);
				wordCounters[word] = -1;
#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
				// ConfirmRequestDb に未登録語として登録
				VocabEntry ve;
				ve.kanji = word;
				ve.reading = kana;
				QStringList jmdictHits = jmdict_.lookupReadings(word);
				QString rJson = buildReadingsJson("unknown", kana, jmdictHits, entry.originalText);
				confirmDb_.registerIfNotExists(ve, 0, entry.lineNumber, 0, QString(), entry.originalText, rJson);
#endif
			}
        } else {
            // kana が空 or "　"プレースホルダー = MeCab 未登録語 → JMdict で読みを補完
            if (!containsKanji(word)) continue;
            QStringList readings = jmdict_.lookupReadings(word);
            QString kanaFromJmdict;
            QString foundBy;
            if (!readings.isEmpty()) {
                // ひらがな → カタカナ変換（JMdict はひらがなで返す）
                for (const QChar& ch : readings.first()) {
                    ushort u = ch.unicode();
                    kanaFromJmdict += (u >= 0x3041 && u <= 0x3096) ? QChar(u + 0x60) : ch;
                }
                foundBy = "jmdict";
            } else if (ProfileManager::instance().settings().koujien.isKojienEnabled()) {
                // JMdictで見つからなければ広辞苑（EBWin4）にフォールバック
                QString kojienReading;
                int match = dictionaryContains1word(word, kojienReading);
                if (match > 0) {
                    kanaFromJmdict = kojienReading.section('/', 0, 0);  // 先頭候補を採用
                    readings = kojienReading.split('/', Qt::SkipEmptyParts);
                    foundBy = "kojien";
                }
            }

            if (!kanaFromJmdict.isEmpty()) {
                if (!isOutputDone(word)) {
                    QString csvLine = QString("%1,1285,1285,7000,名詞,一般,*,*,*,*,%1,%2,*,*,*")
                                          .arg(word, kanaFromJmdict);
                    writeDictLine(csvLine);
                    wordCounters[word] = -1;
					const QString context = entry.contextText.isEmpty()
						? entry.originalText : entry.contextText;
					appendUnknownContextToAutoCorpus(context, word, kanaFromJmdict);
                    qDebug() << foundBy << "補完 dictOut:" << word << "->" << kanaFromJmdict;
                }
            } else {
                qWarning() << "JMdict/広辞苑 にも読みなし：" << word;
				// Infoログは後で消えるため、読み不明の未知語を確認DBへ永続化する。
				// 空のMeCab読みをキーにすることで、同じ未知語の未確認レコードは重複しない。
				VocabEntry ve;
				ve.kanji = word;
				ve.reading.clear();
				ve.source = "unknown";
				const QString example = entry.contextText.isEmpty()
					? entry.originalText : entry.contextText;
				const QString rJson = buildReadingsJson(
					"unknown", QString(), readings, example);
				const bool registered = confirmDb_.registerIfNotExists(
					ve, 0, entry.lineNumber, 0, QString(), example, rJson);
				qDebug() << "AnalysisThread: unknown confirmDb register"
				         << word << "ok=" << registered;
                // (L:%2) は元原稿の行番号。InfoWindow側で右クリック→「元の文を表示」の
                // ジャンプ先解決に使う（TextCanvas::selectByOriginalText）。
                logQueue.push(QString("[未知語] %1 （読み不明） (L:%2)").arg(word).arg(entry.lineNumber));
            }
        }
    }
}


QSet<QString> loadSurfaceWordsFromMecabDicFolder(const QString& folderPath) {
    QSet<QString> words;
    QDir dir(folderPath);
    QStringList filters = { "*.csv" };
    QFileInfoList files = dir.entryInfoList(filters, QDir::Files);

    for (const QFileInfo& fileInfo : files) {
        QFile file(fileInfo.filePath());
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;

        QTextStream in(&file);
        while (!in.atEnd()) {
            QString line = in.readLine();
            QString surface = line.section(',', 0, 0).trimmed();
            if (!surface.isEmpty())
                words.insert(surface);
        }
    }

    return words;
}


QHash<QString, QString> buildSupplementMapFromExternalCsv(
    const QString& externalCsvPath,
    const QSet<QString>& mecabWords)
{
    QHash<QString, QString> result;
    QFile file(externalCsvPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return result;

    QTextStream in(&file);
    while (!in.atEnd()) {
        QString line = in.readLine();
        QString surface = line.section(',', 0, 0).trimmed();
        QString reading = line.section(',', 11, 11).trimmed();

        if (!surface.isEmpty() && !reading.isEmpty() && !mecabWords.contains(surface)) {
            result.insert(surface, reading);
        }
    }
    return result;
}


void saveSupplementMapToFile(const QHash<QString, QString>& map, const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return;

    QTextStream out(&file);
    for (auto it = map.begin(); it != map.end(); ++it)
        out << it.key() << "," << it.value() << "\n";
}
