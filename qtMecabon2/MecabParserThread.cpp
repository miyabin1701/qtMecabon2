// MecabParserThread.cpp

#include "MecabParserThread.h"
#include "Globals.h"
#include "PipelineWaitTrace.h"
#include "FastTextEntry.h"
#include "VoiceEntry.h"
#include "KanaConverter.h"
#include <QThread>
#include <QRegularExpression>
#include <QHash>
#include <QDebug>
#include "MecabDllWrapper.h"
//#include "KanaConverter.h"
#include "PlayState.h"
#include "ProfileManager.h"
#include "ContextReadingDb.h"

static QString leftoverText;  // 行末の語彙を次の行頭にマージする
QString mergeWordsToMatchVoiceVox(const QString& mecabKana, const QString& voicevoxKana);

/*
QString extractKanaFromFeature(const char* feature) {
    QStringList parts = QString::fromUtf8(feature).split(',');
    if (parts.size() >= 8) {
        return parts.at(7); // 読み仮名（カナ）
    }
    return QString();
}
*/

#if 1

// ー(長音記号)を直前カタカナの母音（ア/イ/ウ/エ/オ）に展開する。
// VoiceVox実機の挙動に合わせたもの（例: "ばんざーい"→kana "バンザ'アイ"、
// "ラーメン"→"ラ'アメン" と、ー自体は一切使われず母音展開される）。
// 直下のtableは主要な組み合わせ（コー→コオ等）を手動登録しているが網羅しきれておらず
// （例:「ザー」が未登録のため「バンザーイ」のーが変換されず素通りしていた）、
// 未変換のまま残った「ー」はAquesTalk風記法パーサーに「未知の文字」として拒否され
// kana解析失敗(result=13)の原因になる（ctypesでvoicevox_core.dllを直接叩いて実証確認済み）。
// tableでの変換後に残っている「ー」を汎用フォールバックとして機械的に展開することで、
// table未登録の組み合わせを個別に追加しなくても取りこぼしを防ぐ。
static QChar kanaRowVowel(QChar c)
{
    static const QHash<ushort, QChar> vowelMap = [] {
        QHash<ushort, QChar> m;
        auto add = [&](const QString& chars, QChar vowel) {
            for (QChar ch : chars) m.insert(ch.unicode(), vowel);
        };
        add(QStringLiteral("アカサタナハマヤラワガザダバパャァ"), QChar(u'ア'));
        add(QStringLiteral("イキシチニヒミリギジヂビピィ"),       QChar(u'イ'));
        add(QStringLiteral("ウクスツヌフムユルグズヅブプヴュゥ"), QChar(u'ウ'));
        add(QStringLiteral("エケセテネヘメレゲゼデベペェ"),       QChar(u'エ'));
        add(QStringLiteral("オコソトノホモヨロヲゴゾドボポョォ"), QChar(u'オ'));
        return m;
    }();
    return vowelMap.value(c.unicode(), QChar());
}

static void expandRemainingChoonpu(QString& s)
{
    for (int i = 1; i < s.length(); ++i) {
        if (s.at(i) != QChar(u'ー')) continue;
        const QChar vowel = kanaRowVowel(s.at(i - 1));
        if (vowel.isNull()) continue;  // 直前がカタカナ以外（記号・数字等）は変換しない
        s[i] = vowel;
    }
}

QString convertKanaToVoiceVoxStyle(const QString& src)
//QString MecabParserThread::convertKanaToVoiceVoxStyle(const QString& src)
{
/*
    QStringList words = src.split(' ', Qt::SkipEmptyParts);
    QVector<int> originalLengths;
    for (const QString& w : words)
        originalLengths << w.length();

    // 空白を除去して1文字列に
    QString compact;
    for (const QString& w : words)
        compact += w;
*/
    // VoiceVox風の補正（例：ロウ→ロオ）
//    static const std::pair<const char*, const char*> table[] = {
    static const std::pair<QString, QString> table[] = {
		{ "――",		"、" },
		{ "「",			"" },
		{ "」",			"" },
		{ "　",			"" },
		{ "【",			"" },
		{ "】",			"" },
        { "ュー",		"ュウ" },
        { "ユー",		"ユウ" },
        { "ィー",		"ィイ" },
        { "コー",		"コオ" },
        { "ョー",		"ョオ" },
        { "ロウ",		"ロオ" },
        { "ロー",		"ロオ" },
        { "ドー",		"ドオ" },
        { "ヨー",		"ヨオ" },
        { "ヲ",			"オ" },
        { "トー",		"トオ" },
        { "ボー",		"ボオ" },
        { "ニー",		"ニイ" },
        { "ナー",		"ナア" },
        { "パー",		"パア" },
        { "ソー",		"ソオ" },
        { "《",			"" },
        { "》",			"" },
        { "フー",		"フウ" },
        { "ルー",		"ルウ" },
        { "オー",		"オオ" },
        { "ホー",		"ホオ" },
        { "ノー",		"ノオ" },
        { "ャー",		"ャア" },
        { "イー",		"イイ" },
        { "ワー",		"ワア" },
        { "チー",		"チイ" },
        { "ゴー",		"ゴオ" },
        { "アー",		"アア" },
        { "リー",		"リイ" },
        { "ダー",		"ダア" },
        { "ォー",		"ォオ" },
        { "ポー",		"ポオ" },
        { "プー",		"プウ" },
        { "ツー",		"ツウ" },
        { "モー",		"モオ" },
        { "バー",		"バア" },
        { "ゲー",		"ゲエ" },
        { "スー",		"スウ" },
        { "メー",		"メエ" },
        { "エー",		"エエ" },
        { "ゾー",		"ゾオ" },
        { "テー",		"テエ" },
        { "ハー",		"ハア" },
        { "ヒー",		"ヒイ" },
        { "シー",		"シイ" },
        { "マー",		"マア" },
        { "ミー",		"ミイ" },
        { "ネー",		"ネエ" },
        { "クー",		"クウ" },
        { "ヤー",		"ヤア" },
        { "ズー",		"ズウ" },
        { "カー",		"カア" },
        { "セー",		"セエ" },
        { "ネー",		"ネエ" },
        { "グー",		"グウ" },
        { "サー",		"サア" },
        { "レー",		"レエ" },
        { "ガー",		"ガア" },
        { "キー",		"キイ" },
        { "ウー",		"ウウ" },
        { "ピー",		"ピイ" },
        { "ター",		"タア" },
        { "サァ",		"サア" },
        { "ショウ",		"ショオ" },
        { "ムコウ",		"ムコオ" },
        { "ヒラコウ",	"ヒラコオ" },
        { "ヨウ",		"ヨオ" },
        { "ョウ",		"ョオ" },
     // { "ユウ",		"イウ" },  // 誤変換（ジユウ→ジイウ等になるため削除）
        { "マワソウ",	"マワソオ" },
        { "ゥー",		"ウウ" },
        { "ヘー",		"ヘエ" },
        { "ケー",		"ケエ" },
        { "ペー",		"ペエ" },
        { "ビー",		"ビイ" },
        { "ジー",		"ジイ" },
        { "ムー",		"ムウ" },
        { "ボゥ",		"ボウ" },
        { "ボウ",		"ボオ" },
        { "ポウ",		"ポオ" },
        { "ホウ",		"ホオ" },
        { "コウ",		"コオ" },
        { "ゴウ",		"ゴオ" },
//        { "イウ",		"ユウ" },
//        { "ドウ",		"ドオ" },
//        { "トウ",		"トオ" },
        { "ノウ",		"ノオ" },
        { "ヅチ",		"ズチ" },
        { "ヅキ",		"ズキ" },
        { "ヅケ",		"ズケ" },
        { "ヅミ",		"ズミ" },
        { "ソウ",		"ソオ" },
        { "ゾウ",		"ゾオ" },
        { "ニュ",		"ニウ" },
        { "ラー",		"ラア" },
        { "ジー",		"ジイ" },
        { "ギー",		"ギイ" },
        { "ベー",		"ベエ" },
        { "ゼー",		"ゼエ" },
        { "ヘェ",		"ヘエ" },
        { "オウ",		"オオ" },
        { "キヅ",		"キズ" },
        { "ノウ",		"ノオ" },
        { "モウ",		"モオ" },
        { "ミィ",		"ミイ" },
//        { "ソオ",		"ソウ" },  // ↑147行目「ソウ→ソオ」を直後に打ち消してしまうバグのため削除
//        { "トオ",		"トウ" },  // ↑65行目「トー→トオ」を直後に打ち消してしまうバグのため削除
//        { "ジュウ",		"ジュッ" },
        { "ニュ",		"ニウ" },
        { "ファー",		"ファア" },
        { "ビウ",		"ビュウ" },
        { "ぉ",			"オ" },
        { "　",			"" },
        { "！",			"、" },	
		{ "？",			"" },
        { "○",			"、" },
        { "●",			"" },
        { "☆",			"" },
        { "□",			"" },
        { "￥",			"" },
        { "〈",			"" },
        { "〉",			"" },
        { "＝",			"、" },
        { "←",			"" },
        { "→",			"" },
        { "①",			"１" },
        { "②",			"２" },
        { "③",			"３" },
        { "④",			"４" },
        { "⑤",			"５" },
        { "⑥",			"６" },
        { "⑦",			"７" },
        { "⑧",			"８" },
        { "⑨",			"９" },
        { "⓪",			"０" },
//		{ "",			"" },
//		{ "",			"" },
//		{ "",			"" },
//		{ "",			"" },
        { "△",			"" },
        { "◆",			"" },
        { "…",			"" },
        { "。",			"" },
        { "※",			"" },
        { "★",			"" },
        { "『",			"" },
        { "』",			"" },
        { "：",			"、" },
        { ":",			"、" },
        { "｜",			"" },
        { "―",			"" },
        { "．",			"、" },
//      { "/",          "," },  // FRACTION_READING handles num/num patterns
        { "［",			"、" },
        { "］",			"、" },
        { "＞",			"、" },
        { "＜",			"、" },
        { "°",			"、" },
        { "“",			"" },
        { "＊",			"" },
        { "ョォ",		"ヨオ" },
        { "ネェ",		"ネエ" },
//        { "モウ",		"モオ" },
        { "ぁ",			"ア" },
        { "、、",		"、" },
        { "チェー",		"チェエ" },
        { "ヴァー",		"ヴァア" },
        { "ツァー",		"ツァア" },
        { "シュー",		"シュウ" }
    };
/*
    std::string str = compact.toUtf8().constData();
    for (const auto& pair : table) {
        std::string from = pair.first;
        std::string to   = pair.second;
        size_t pos = 0;
        while ((pos = str.find(from, pos)) != std::string::npos) {
            str.replace(pos, from.length(), to);
            pos += to.length();
        }
    }

    QString correctedKana = QString::fromUtf8(str.c_str());

    // 元の語彙区切りに空白を復元
    QStringList spaced;
    int pos = 0;
    for (int len : originalLengths) {
        if (pos + len <= correctedKana.length()) {
            spaced << correctedKana.mid(pos, len);
            pos += len;
        } else {
            spaced << correctedKana.mid(pos);
            break;
        }
    }

    return spaced.join(" ");
*/
    QString result = src;

    // 記号の読み上げは preprocessText() 側でユーザー設定の記号読みテーブルを参照して
    // MeCab解析前に読みへ置換済みのため、ここでは何もしない。

    // 「思う」(オモウ)は活用語尾の「ウ」であり長音化しない（VoiceVox側も「オモウ」のまま）。
    // しかし下のテーブルの「モウ→モオ」「オウ→オオ」（漢語長音「猛(モウ)」「王(オウ)」等向け）が
    // 誤って「オモウ」にもマッチし「オモオ」に化けてしまい、VoiceVoxの生読みと不一致を起こして
    // kana解析失敗(result=13)の原因になっていた（ソオ/トオ自己相殺バグと同系統の問題）。
    // 単語境界（空白または文字列端）で区切られた「オモウ」のみを一時保護してから変換する。
    static const QRegularExpression reOmou("(^|\\s)オモウ(?=\\s|$)");
    result.replace(reOmou, "\\1\x01OMOU\x01");

    // 文字列全体に対して補正を適用
    for (const auto& pair : table) {
        result.replace(pair.first, pair.second);
    }

    result.replace(QStringLiteral("\x01OMOU\x01"), QStringLiteral("オモウ"));

    // tableで変換しきれず残った「ー」を母音展開するフォールバック
    expandRemainingChoonpu(result);

    return result;
}

#else
QString MecabParserThread::convertKanaToVoiceVoxStyle(const QString& src)
{
    QByteArray utf8 = src.toUtf8();
    std::string str = utf8.constData();

    static const std::pair<const char*, const char*> table[] = {
		{ "――",		"、" },
		{ "「",			"" },
		{ "」",			"" },
		{ "　",			"" },
		{ "【",			"" },
		{ "】",			"" },
        { "ュー",		"ュウ" },
        { "ユー",		"ユウ" },
        { "ィー",		"ィイ" },
        { "コー",		"コオ" },
        { "ョー",		"ョオ" },
        { "ロウ",		"ロオ" },
        { "ロー",		"ロオ" },
        { "ドー",		"ドオ" },
        { "ヨー",		"ヨオ" },
        { "ヲ",			"オ" },
        { "トー",		"トオ" },
        { "ボー",		"ボオ" },
        { "ニー",		"ニイ" },
        { "ナー",		"ナア" },
        { "パー",		"パア" },
        { "ソー",		"ソオ" },
        { "《",			"" },
        { "》",			"" },
        { "フー",		"フウ" },
        { "ルー",		"ルウ" },
        { "オー",		"オオ" },
        { "ホー",		"ホオ" },
        { "ノー",		"ノオ" },
        { "ャー",		"ャア" },
        { "イー",		"イイ" },
        { "ワー",		"ワア" },
        { "チー",		"チイ" },
        { "ゴー",		"ゴオ" },
        { "アー",		"アア" },
        { "リー",		"リイ" },
        { "ダー",		"ダア" },
        { "ォー",		"ォオ" },
        { "ポー",		"ポオ" },
        { "プー",		"プウ" },
        { "ツー",		"ツウ" },
        { "モー",		"モオ" },
        { "バー",		"バア" },
        { "ゲー",		"ゲエ" },
        { "スー",		"スウ" },
        { "メー",		"メエ" },
        { "エー",		"エエ" },
        { "ゾー",		"ゾオ" },
        { "テー",		"テエ" },
        { "ハー",		"ハア" },
        { "ヒー",		"ヒイ" },
        { "シー",		"シイ" },
        { "マー",		"マア" },
        { "ミー",		"ミイ" },
        { "ネー",		"ネエ" },
        { "クー",		"クウ" },
        { "ヤー",		"ヤア" },
        { "ズー",		"ズウ" },
        { "カー",		"カア" },
        { "セー",		"セエ" },
        { "ネー",		"ネエ" },
        { "グー",		"グウ" },
        { "サー",		"サア" },
        { "レー",		"レエ" },
        { "キー",		"キイ" },
        { "ウー",		"ウウ" },
        { "ピー",		"ピイ" },
        { "ター",		"タア" },
        { "サァ",		"サア" },
        { "ショウ",		"ショオ" },
        { "ムコウ",		"ムコオ" },
        { "ヒラコウ",	"ヒラコオ" },
        { "ヨウ",		"ヨオ" },
        { "マワソウ",	"マワソオ" },
        { "ゥー",		"ウウ" },
        { "ヘー",		"ヘエ" },
        { "ケー",		"ケエ" },
        { "ペー",		"ペエ" },
        { "ビー",		"ビイ" },
        { "ジー",		"ジイ" },
        { "ムー",		"ムウ" },
        { "ボゥ",		"ボウ" },
        { "ラー",		"ラア" },
        { "ジー",		"ジイ" },
        { "ギー",		"ギイ" },
        { "ベー",		"ベエ" },
        { "ゼー",		"ゼエ" },
        { "ヘェ",		"ヘエ" },
        { "ぉ",			"オ" },
        { "　",			"" },
        { "！",			"、" },
        { "？",			"、" },
        { "○",			"、" },
        { "●",			"" },
        { "□",			"" },
        { "￥",			"" },
        { "〈",			"" },
        { "〉",			"" },
        { "＝",			"、" },
        { "←",			"" },
        { "→",			"" },
        { "①",			"、" },
        { "②",			"、" },
        { "③",			"、" },
        { "④",			"、" },
        { "⑤",			"、" },
//		{ "",			"" },
//		{ "",			"" },
//		{ "",			"" },
//		{ "",			"" },
        { "△",			"" },
        { "◆",			"" },
        { "…",			"" },
        { "。",			"" },
        { "※",			"" },
        { "★",			"" },
        { "『",			"" },
        { "』",			"" },
        { "：",			"、" },
        { ":",			"、" },
        { "｜",			"" },
        { "―",			"" },
        { "．",			"、" },
//      { "/",          "," },  // FRACTION_READING handles num/num patterns
        { "［",			"、" },
        { "］",			"、" },
        { "＞",			"、" },
        { "＜",			"、" },
        { "°",			"、" },
        { "“",			"" },
        { "＊",			"" },
        { "ョォ",		"ヨオ" },
        { "ネェ",		"ネエ" },
        { "ぁ",			"ア" },
        { "、、",		"、" },
        { "チェー",		"チェエ" },
        { "ヴァー",		"ヴァア" },
        { "ツァー",		"ツァア" }
    };

    for (const auto& [from, to] : table) {
        std::string::size_type pos = 0;
        while ((pos = str.find(from, pos)) != std::string::npos) {
            str.replace(pos, strlen(from), to ? to : "");
            pos += (to ? strlen(to) : 0);
        }
    }

    QString out = QString::fromUtf8(str.c_str());

    // 文頭・文末の読点「、」を削除
    out = out.trimmed();
    if (out.startsWith(u'、')) out.remove(0, 1);
    if (out.endsWith(u'、')) out.chop(1);

    return out;
}
#endif

// 括弧類・区切り線の前処理（MeCab解析前に適用）
// 括弧類は読点に置換してンテク（無音ポーズ）になるようにする
// 区切り線（―の連続）は削除する
static QString preprocessText(const QString& text)
{
	QString result = text;
	// ユーザー設定の記号読みテーブルに登録されている記号は、読みのテキストに置換する
	// （MeCab解析前に行うことで、通常の単語と同じ経路でカナ化・発音される）。
	// 括弧類等のデフォルトルールより先に処理し、登録済み記号がデフォルトの
	// 無音化ルールに巻き込まれないようにする。
	const SettingValues& symbolSettings = ProfileManager::instance().settings();
	// 同じ登録記号が3文字以上連続する場合は、場面区切り線として使われているとみなし、
	// 読み（例：ダイヤ）を連呼させず読点1つに圧縮する。2文字までは通常通り読む
	// （「！！」のような強調的な2連続は許容し、区切り線的な3連続以上のみ無音化する）。
	// 例：「♦♦♦♦♦♦♦♦♦♦」→「、」（「ダイヤダイヤダイヤ…」と読み上げるのを防止）
	for (const auto& entry : symbolSettings.other.symbolReadingTable) {
		if (entry.symbol.isEmpty() || entry.reading.isEmpty() || entry.symbol.size() != 1)
			continue;
		QRegularExpression reRepeat(QRegularExpression::escape(entry.symbol) + QStringLiteral("{3,}"));
		result.replace(reRepeat, QStringLiteral("、"));
	}
	// 読みテーブルに未登録の記号も、同じ1文字が3個以上続けば場面区切りとして扱う。
	// 例: 「□□□□□」「★★★★★」「!!!!!」→「、」。1～2個は強調表現として残す。
	for (int i = 0; i < result.size();) {
		const QChar symbol = result.at(i);
		int end = i + 1;
		while (end < result.size() && result.at(end) == symbol) ++end;
		if (end - i >= 3 && (symbol.isPunct() || symbol.isSymbol())) {
			result.replace(i, end - i, QStringLiteral("、"));
			++i;
		} else {
			i = end;
		}
	}
	for (const auto& entry : symbolSettings.other.symbolReadingTable) {
		if (entry.symbol.isEmpty() || entry.reading.isEmpty())
			continue;
		result.replace(entry.symbol, entry.reading);
	}
	// 括弧類 → 読点（ノードループでンテクに変換される。上記テーブルに未登録の場合のみ残る）
	static const QString brackets[] = {
		"「", "」", "（", "）", "『", "』", "【", "】", "《", "》", "〈", "〉"
	};
	for (const QString& br : brackets) {
		result.replace(br, QStringLiteral("、"));
	}
	// 三点リーダ（…・‥）→ 読点（ンテクポーズになる。ノードループで"…"が残るとkana/surface配列がズレる）
	static const QRegularExpression reEllipsis(QStringLiteral("[…‥]+"));
	result.replace(reEllipsis, QStringLiteral("、"));
	// 中点「・」→ 読点（外来語区切り「ピニャ・コラーダ」等がMeCabで1トークンの記号混じり未知語に
	// なり、VoiceVox側の独自かな予測でも正しく解析できず result=13 で失敗するため、解析前に
	// 読点へ正規化してノードループの通常の句読点処理に載せる）
	result.replace(QStringLiteral("・"), QStringLiteral("、"));
	// 区切り線（―等または半角ハイフンが2文字以上連続）→ 読点
	// 青空文庫TXTのヘッダーで使われる "-----" も読み上げない。
	// 削除すると前後トークンが結合してワカチミスになるため、読点を残す。
	static const QRegularExpression reSeparator(QStringLiteral("[―━─-]{2,}"));
	result.replace(reSeparator, QStringLiteral("、"));
	// 空白（全角・半角、1個以上連続）→ 読点
	static const QRegularExpression reSpaces(QStringLiteral("[\\s　]+"));
	result.replace(reSpaces, QStringLiteral("、"));
	// 連続する読点を1つに圧縮
	static const QRegularExpression reConsecutiveTen(QStringLiteral("、{2,}"));
	result.replace(reConsecutiveTen, QStringLiteral("、"));
	return result;
}

void MecabParserThread::onLinePlaybackStarted(int lineNumber)
{	emit linePlaybackStarted(lineNumber);
}

void KatakanaChainHelper::processNode(
    const QString& surface,
    const QString& feature,
    int lineNumber )
{
    static const QRegularExpression reKatakana(QStringLiteral("^[ァ-ヶー]+$"));
    bool isKatakana = reKatakana.match(surface).hasMatch();

    if (isKatakana) {
        if (!active) {
            active = true;
            originalText.clear();
            mecabKana.clear();
            this->lineNumber = lineNumber;
        }

        originalText += surface;

        QStringList parts = feature.split(',');
        if (parts.size() > 8)
            mecabKana += parts[8];  // 発音（実音）
        else if (parts.size() > 7)
            mecabKana += parts[7];  // 読みフォールバック
        else
            mecabKana += surface;

    } else if (active) {
        // 非カタカナ語彙で flush
        AiAnalysisEntry entry;
        entry.originalText = originalText;
        entry.mecabKana = mecabKana;
        entry.unknownWord = entry.originalText;
        entry.lineNumber = lineNumber;
        entry.sourceType = AiAnalysisEntry::UnknownByMecab;

        // llama無効時は消費者がいないのでドロップ（ブロック禁止）
        unknownWordQueue.push(entry);  // 満杯なら自動ドロップ
        qDebug() << "KatakanaChainHelper: unknownWordQueue.push:" << entry.originalText;

        // 状態リセット
        active = false;
        originalText.clear();
        mecabKana.clear();
    }
}


bool isKanji(const QString& surface) {
    for (QChar ch : surface) {
        if (ch.unicode() >= 0x4E00 && ch.unicode() <= 0x9FFF)
            return true;
    }
    return false;
}


bool isHiraganaOnly(const QString& surface) {
    for (QChar ch : surface) {
        if (!(ch >= L'ぁ' && ch <= L'ん')) return false;
    }
    return true;
}


bool isAnalyzeContinue( QString currWord, const mecab_node_t* nextNord, bool& hiraganaChainExtended )
{
	if ( nextNord->stat == MECAB_EOS_NODE) return ( true );
	if ( isKanji( currWord ))			// 漢字なら継続延長
	{	hiraganaChainExtended = false;			// 初期化
		return ( true );
	}
	else if ( isHiraganaOnly( currWord ))
	{	if ( !hiraganaChainExtended )
		{	QString nextWord = QString::fromUtf8(nextNord->surface, nextNord->length);
			if ( isHiraganaOnly( nextWord ))	// かな1個目 → もう1語だけ延長許可
			{	hiraganaChainExtended = true;	// 1回だけ許可した
				return ( true );
			}
			// 2つ目以降 or 英数記号 → 延長打ち切り
	}	}
	// 英数字や記号など → 延長打ち切り
	return ( false );
}


void MecabParserThread::run()
{	const SettingValues& settings = ProfileManager::instance().settings();
	KatakanaChainHelper katakanaHelper;
	unsigned short lastChunkTailPosid = 0;  // チャンク間で前末尾品詞を引き継ぐ
	QString lastChunkTailSurface;           // チャンク間で前末尾表層形を引き継ぐ（境界読み補正用）
	// isAnalyzeContinue用: 直近の漢字トークン以降、ひらがな延長を1回使ったかどうか。
	// 以前はisAnalyzeContinue内のstatic boolで管理していたが、それだと
	// 「32文字閾値に達した時だけ漢字判定でリセット」される欠陥があり、
	// 閾値未達の間に通過した漢字トークンではリセットされず、無関係な
	// 過去のチャンクでの延長使用済み状態が漏れて誤ったタイミングで
	// 分割されるバグがあった（例:「方がいい」の間で誤って分割）。
	// 毎トークン無条件でリセットするようループ内に移動。
	bool hiraganaChainExtended = false;
	// ContextReadingDb用：前チャンク末尾の直近最大3トークン（[0]=境界直前, [1]=2個前, ...）
	QVector<unsigned short> lastChunkTailPosids;
	QVector<QString> lastChunkTailSurfaces;

	// static変数のため、前回セッション（Stop後の新規開始）の残留を防ぐためリセット
	leftoverText.clear();

	auto& wrapper = MecabDllWrapper::instance();
    if (!wrapper.load("libmecab64.dll")) {
        qWarning() << "Failed to load MeCab DLL";
        return;
    }
	if (!preVoiceVoxThread || !preVoiceVoxThread->isRunning()) {
		if (preVoiceVoxThread) {
			delete preVoiceVoxThread;
			preVoiceVoxThread = nullptr;
		}
		preVoiceVoxThread = new PreVoiceVoxAnalysisThread();
		connect(preVoiceVoxThread, &QThread::finished, this, [=]() {
			preVoiceVoxThread->deleteLater();
			preVoiceVoxThread = nullptr;
		});
		preVoiceVoxThread->start();
		connect(preVoiceVoxThread, &PreVoiceVoxAnalysisThread::linePlaybackStarted,
				this, &MecabParserThread::onLinePlaybackStarted, Qt::QueuedConnection);
	}
	// ★ 並列DB検索スレッド起動
	if (!dbLookupThread || !dbLookupThread->isRunning()) {
		if (dbLookupThread) {
			delete dbLookupThread;
			dbLookupThread = nullptr;
		}
		dbLookupThread = new DbLookupThread(this);
		connect(dbLookupThread, &QThread::finished, this, [=]() {
			dbLookupThread->deleteLater();
			dbLookupThread = nullptr;
		});
		dbLookupThread->start();
	}
	// DbLookupThreadは初回起動時にBERTモデルをロードする。準備前に解析を
	// 進めるとFastText側の500ms待機を超え、開始直後のDB補正が欠落するため、
	// モデルとDBの準備が完了してからMeCab入力を処理する。
	while (dbLookupThread && !dbLookupThread->isReady())
		QThread::msleep(10);
	QVector<QByteArray> argStorage;
	QVector<char*> argv;
	MecabDllWrapper::instance().buildArgumentsForModelNew(argStorage, argv);

	mecab_model_t* model = wrapper.createModel(argv.size(), argv.data());
//	QString argString = wrapper.buildArgumentString();
//	mecab_model_t* model = wrapper.createModel(argString.toUtf8().constData());
    if (!model) {
        qWarning() << "Failed to create MeCab model";
        return;
    }

    mecab_t* tagger = wrapper.createTagger(model);
    mecab_lattice_t* lattice = wrapper.createLattice(model);

    if (!tagger || !lattice) {
        qWarning() << "Failed to create tagger or lattice";
        if (lattice) wrapper.destroyLattice(lattice);
        if (tagger) wrapper.destroyTagger(tagger);
        wrapper.destroyModel(model);
        return;
    }
	runFlags.fetch_or(Thread_Mecab);
	openjtalkQueue.clear();
	// mecabQueueのドレインは廃止：startFeedToMecabで正しくリセット済みのため不要
	// (ドレインすると startFeedToMecab が事前充填した行0-3が破棄されてしまう)
	emit requestFeed();  // 次を要求（startFeedToMecabが満杯なら no-op、空なら充填トリガ）
    // llama 無効でも JMdict 補完のため AnalysisThread は常に起動
    if (!aiThread || !aiThread->isRunning()) {
        if (aiThread) {
            aiThread->stop();  // キューを処理し終えてから終了を待つ
            delete aiThread;
            aiThread = nullptr;
        }
        aiThread = new AnalysisThread(parent());
        aiThread->start();
        qDebug() << "MecabParserThread: AnalysisThread started, isRunning=" << aiThread->isRunning();
    }
    PipelineWaitTrace inputWait("Mecab", "mecabQueue-empty");
    PipelineWaitTrace preVoiceVoxBackpressure("Mecab", "openjtalkQueue-full");
    PipelineWaitTrace dbLookupBackpressure("Mecab", "dbLookupQueue-full");
    while (true) {
        if (mecabQueue.empty()) {
			inputWait.setWaiting(true);
            // キューが空のときだけ Stop チェック
            auto currentState = PlayStateManager::instance().getPlayState();
            if (currentState == PlayState::Stop || currentState == PlayState::PreStop) {
                mecabQueue.clear();
                break;
            }
            QThread::msleep(10);
            continue;
        }
		inputWait.setWaiting(false);

        MecabEntry entry = mecabQueue.waitAndPop();
		if (!entry.isValid()) continue;
		PipelineBusyGuard busyGuard;  // 次段へpushし終えるまで「処理中」を表明（全文終端の自動Stop誤判定防止）
	    qDebug() << "MecabParserThread::run():" << entry.originalText;
		// 診断用: 短い見出し行等が読み上げから消える不具合の原因調査のため、
		// このスレッドが受け取った全チャンクをログにも出す（一時的な調査用ログ）
#if 0
		if (ProfileManager::instance().settings().other.showReadingLog)
			logQueue.push(QString("[MecabFeed] L:%1 '%2'").arg(entry.lineNumber).arg(entry.originalText));
#endif

        emit requestFeed();  // 1行終わった後に次を要求
		QString rawEntry = entry.originalText.trimmed();
		// 現行の先頭（preprocessText変換後）が記号なら leftover をマージしない
		// （記号接続でMeCabが誤解析するため）
		if (!leftoverText.isEmpty() && !rawEntry.isEmpty()) {
			QString firstProcessed = preprocessText(rawEntry.left(3));
			QChar firstChar = firstProcessed.isEmpty() ? rawEntry.at(0) : firstProcessed.at(0);
			if (firstChar == u'、' || firstChar == u'。' || firstChar == u'！' ||
				firstChar == u'？' || firstChar == u'・' || firstChar == u'：') {
				leftoverText.clear();  // マージしない（leftoverはドロップ）
			}
		}
		QString prevLeftover = leftoverText;  // 前行末から持ち越した語彙（ンテク判定に使用）
		// 前行末語彙と次行行頭が同一語彙の場合、MeCab が「長ドロップ→ナガドロップ」等と
		// 誤解析するのを防ぐため、接合部に読点「、」を挿入する
		QString joinedEntry = rawEntry;
		if (!leftoverText.isEmpty() && !rawEntry.isEmpty()) {
			// 行頭トークンを取得（分かち書き前なので先頭の漢字/かな連続を抽出）
			QString headToken;
			int hi = 0;
			while (hi < rawEntry.size()) {
				QChar c = rawEntry[hi];
				ushort u = c.unicode();
				bool isKanjiKana = (u >= 0x3040 && u <= 0x9FFF)  // ひら/カタ/CJK
				                || (u >= 0xF900 && u <= 0xFAFF);  // CJK互換
				if (!isKanjiKana) break;
				headToken += c;
				++hi;
			}
			if (!headToken.isEmpty() && headToken == leftoverText) {
				joinedEntry = "、" + rawEntry;  // 読点を挿入して誤結合を防止
				qDebug() << "[leftover読点挿入] leftover=" << leftoverText << "head=" << headToken;
			}
		}
		QString fullText = leftoverText + joinedEntry;
        leftoverText.clear();
        QString rawOriginalText = fullText;  // ★数字読み変換前の原文（誤読レポート用に保持）
        // ✅ 英字→全角小文字／数字→半角への正規化をここで追加
        fullText = KanaConverter::convertNumericText(fullText);
        fullText = KanaConverter::alphaToFullWidthLower(fullText);  // 英字→全角小文字（eng2kana辞書用）
//        fullText = KanaConverter::convertNumberWithUnit(fullText);
//		fullText = fullText.replace("。", "、…");	// voicevoxで'。'が無視されるので長休符記号に置換
		// 蛸烏プレースホルダー廃止：句読点はノードループで直接 VoiceVox 読み仮名に変換
		// 括弧類・区切り線の前処理（MeCab解析前）
		fullText = preprocessText(fullText);

        // EOS境界誤解析対策: U+E000(プライベート使用域)をセンチネルとして末尾付加
        // すべての実トークンを通常ループに入れることで正確なかなが得られる
        // (EOS-1 がセンチネルになり、真の最終語がEOS-2=通常ループで処理される)
        QByteArray utf8 = (fullText + QChar(0xE000)).toUtf8();
        wrapper.setSentence(lattice, utf8.constData());
        wrapper.parseLattice(tagger, lattice);
		qDebug() << "MecabParserThread: parseLattice done, line=" << entry.lineNumber;

        const mecab_node_t* node = wrapper.getBosNode(lattice);
        if (!node) continue;

        QString kanaResult, baseFormResult, textResult, pendingNumber;
		QString unknown;
		QVector<unsigned short> posResult;
#define FRACTION_READING 1
#if FRACTION_READING
		bool pendingSlash = false;   // 数字／の後を待機中
		QString pendingNumBeforeSlash; // ／前の数字列
#endif

        bool firstRealNode = true;
        bool insertPauseAfterNode = false;
        // ★entryが32文字超過で複数jeに分割されたかどうかのフラグ。分割された場合、
        // 末尾チャンク（forループ後）もentry全体のrawOriginalTextとは対応しなくなる
        // （末尾チャンクのtextResultはentryの一部分でしかないため）ので、末尾チャンクへの
        // rawOriginalText設定もこのフラグでガードする。
        bool entrySplitOccurred = false;
        for (const mecab_node_t* n = node; n; n = n->next) {
            if (n->stat == MECAB_BOS_NODE || n->stat == MECAB_EOS_NODE) continue;
			// EOS直前ノード（最後の語彙）なら、leftoverText に保存してループ抜け
			if (!n->next || (n->next->stat == MECAB_EOS_NODE)) {
				firstRealNode = false;
				if (n->length > 0) {
					QString lastSurface = QString::fromUtf8(n->surface, n->length);
					// センチネル(U+E000)の場合はドロップするだけ
					// 実トークンはすでに通常ループで処理済みなので leftover は不要
					if (!lastSurface.isEmpty() && lastSurface.at(0).unicode() == 0xE000) {
						leftoverText.clear();
						break;
					}
					// 行末が句読点の場合はleftoverに回さず、その行のkanaに含めてしまう
					// （次行の先頭に"。"が残ると VoiceVox predictKana がハングする）
					if (lastSurface == "。" || lastSurface == "．") {
						if (!pendingNumber.isEmpty()) {
							kanaResult += KanaConverter::convertNumberToKana(pendingNumber) + QChar(u' ');
							textResult += pendingNumber + QChar(u' ');
							pendingNumber.clear();
						}
						QString features = QString::fromUtf8(n->feature);
						katakanaHelper.processNode(lastSurface, features, entry.lineNumber);
						kanaResult     += QString("ンテク") + QChar(u' ');
						baseFormResult += lastSurface + QChar(u' ');
						textResult     += lastSurface + QChar(u' ');
						posResult.append(n->posid);
						leftoverText.clear();
					} else if (lastSurface == "、" || lastSurface == "，" || lastSurface == "・") {
						if (!pendingNumber.isEmpty()) {
							kanaResult     += KanaConverter::convertNumberToKana(pendingNumber) + QChar(u' ');
							baseFormResult += pendingNumber + QChar(u' ');
							textResult     += pendingNumber + QChar(u' ');
							pendingNumber.clear();
						}
						QString features = QString::fromUtf8(n->feature);
						katakanaHelper.processNode(lastSurface, features, entry.lineNumber);
						kanaResult     += QString("ンテウト") + QChar(u' ');
						// "・"はVoiceVoxのかな予測では読点として扱われずアラインメントが崩れるため「、」に正規化
						const QString normLastSurface = (lastSurface == QStringLiteral("\u30fb")) ? QStringLiteral("\u3001") : lastSurface;
						baseFormResult += normLastSurface + QChar(u' ');
						textResult     += normLastSurface + QChar(u' ');
						posResult.append(n->posid);
						leftoverText.clear();
					} else {
						// 行末語彙が記号なら次行にマージしない（記号接続でMeCabが誤解析するため）
						QString lastFeatures = QString::fromUtf8(n->feature);
						if (lastFeatures.startsWith("記号")) {
							if (!pendingNumber.isEmpty()) {
								kanaResult     += KanaConverter::convertNumberToKana(pendingNumber) + QChar(u' ');
								baseFormResult += pendingNumber + QChar(u' ');
								textResult     += pendingNumber + QChar(u' ');
								pendingNumber.clear();
							}
							QString kana = KanaConverter::extractKanaFromFeature(lastFeatures);
							if (kana.isEmpty()) kana = lastSurface;
							katakanaHelper.processNode(lastSurface, lastFeatures, entry.lineNumber);
							kanaResult     += kana + QChar(u' ');
							baseFormResult += lastSurface + QChar(u' ');
							textResult     += lastSurface + QChar(u' ');
							posResult.append(n->posid);
							leftoverText.clear();
						} else {
							leftoverText = lastSurface;
							if (ProfileManager::instance().settings().other.showReadingLog)
								logQueue.push(QString("[MecabFeed] leftover繰越: '%1' (L:%2)")
									.arg(lastSurface).arg(entry.lineNumber));
							if (!pendingNumber.isEmpty()) {
								kanaResult     += KanaConverter::convertNumberToKana(pendingNumber) + QChar(u' ');
								baseFormResult += pendingNumber + QChar(u' ');
								textResult     += pendingNumber + QChar(u' ');
								posResult.append(48);  // 名詞,数（textResultトークン数とposResultの整合を保つ）
								pendingNumber.clear();
							}
						}
					}
				}
				break;
			}

            QString features = QString::fromUtf8(n->feature);
            QString surface = QString::fromUtf8(n->surface, n->length);
            unsigned short mecabPosid = n->posid;

			// isAnalyzeContinueのひらがな延長状態は、32文字閾値を跨いだ場所とは無関係に
			// 漢字トークンが来るたび毎回リセットする（閾値ゲート内でのみリセットすると
			// 無関係な過去の判定結果が漏れてくるバグがあったため）
			if (isKanji(surface)) hiraganaChainExtended = false;

			// 前行からの持ち越し語彙が独立語だった場合、行末ンテウト（句点相当）を挿入
			if (firstRealNode && n->length > 0) {
				firstRealNode = false;
				if (!prevLeftover.isEmpty() && surface == prevLeftover) {
					// 持ち越し語彙はマージされず独立していた → 現トークン出力後に句点相当の無音を挿入
					// ※ 先に挿入すると「、台テルル…」のように1トークン前にズレるため後付けにする
					insertPauseAfterNode = true;
				}
			}

			// 句読点を VoiceVox 読み仮名に直接変換（mecabKana と voicevoxKana を揃える）
			if (surface == "。" || surface == "．") {
				if (!pendingNumber.isEmpty()) {
					kanaResult += KanaConverter::convertNumberToKana(pendingNumber) + QChar(u' ');
					textResult += pendingNumber + QChar(u' ');
					pendingNumber.clear();
				}
				katakanaHelper.processNode(surface, features, entry.lineNumber);
				kanaResult     += QString("ンテク") + QChar(u' ');
				baseFormResult += surface + QChar(u' ');
				textResult     += surface + QChar(u' ');
				posResult.append(mecabPosid);
				continue;
			}
			if (surface == "、" || surface == "，" || surface == "・") {
				if (!pendingNumber.isEmpty()) {
					kanaResult     += KanaConverter::convertNumberToKana(pendingNumber) + QChar(u' ');
					baseFormResult += pendingNumber + QChar(u' ');
					textResult     += pendingNumber + QChar(u' ');
					pendingNumber.clear();
				}
				katakanaHelper.processNode(surface, features, entry.lineNumber);
				kanaResult     += QString("ンテウト") + QChar(u' ');
				// "・"はVoiceVoxのかな予測では読点として扱われずアラインメントが崩れるため「、」に正規化
				const QString normSurface = (surface == QStringLiteral("\u30fb")) ? QStringLiteral("\u3001") : surface;
				baseFormResult += normSurface + QChar(u' ');
				textResult     += normSurface + QChar(u' ');
				posResult.append(mecabPosid);
				continue;
			}

            QString kanaSurface = surface;
			if (!surface.contains(QRegularExpression("[一-龯々〆ヵヶ]"))) {
				kanaSurface = KanaConverter::hiraganaToKatakana(kanaSurface);
			}

			katakanaHelper.processNode(
				surface,
				features,
				entry.lineNumber);  // 現在解析している元テキストの行番号
			QString kana = KanaConverter::extractKanaFromFeature(features);
			// 全角小文字アルファベット1文字（英字単独トークン）→ アルファベット読み
			if (surface.length() == 1 && surface[0] >= QChar(u'ａ') && surface[0] <= QChar(u'ｚ')) {
				static const QString alphaKana[] = {
					"エー","ビー","シー","ディー","イー","エフ","ジー","エイチ",
					"アイ","ジェイ","ケイ","エル","エム","エヌ","オー","ピー",
					"キュー","アール","エス","ティー","ユー","ブイ","ダブリュー","エックス",
					"ワイ","ゼット"
				};
				kana = alphaKana[surface[0].unicode() - QChar(u'ａ').unicode()];
			}
			// 数学・特殊記号 → 固定読み
			{
				static const QHash<QString, QString> symbolReadings = {
					{ "∞",  "ムゲンダイ"       },
					{ "≒",  "ニアリーイコール"  },
					{ "±",  "プラスマイナス"    },
					{ "÷",  "ワル"              },
					{ "√",  "ルート"            },
					{ "≠",  "ヒトシクナイ"      },
					{ "≦",  "イカ"              },
					{ "≧",  "イジョウ"          },
					{ "≤",  "イカ"              },
					{ "≥",  "イジョウ"          },
					{ "∴",  "ユエニ"            },
					{ "∵",  "ナゼナラバ"        },
				};
				auto it = symbolReadings.find(surface);
				if (it != symbolReadings.end()) kana = it.value();
			}
			QString baseForm = KanaConverter::extractBaseFormFromFeature(features);
			// MeCabは未設定フィールドを空文字ではなくリテラル"*"で表す（特にunkノードの
			// base_form）。"*"を素通りさせると文脈DBのnextSurface/prevSurfaceに"*"が
			// 混入し、surface一致・@ENDS:サフィックス一致が常に不成立になってしまう
			// （例：暦→レキ判定用の「センキューヒャクヨンジューネン」等）。
			if (baseForm.isEmpty() || baseForm == QStringLiteral("*")) baseForm = surface;
			if (kana.isEmpty()) {
				if (!surface.contains(QRegularExpression("[一-龯々〆ヵヶ]"))) {
//					kana = KanaConverter::hiraganaToKatakana(surface);
					kana = kanaSurface;
				}
				else
				{	unknown = surface;
					kana = "×";  // 未知語プレースホルダー（"　"はconvertKanaToVoiceVoxStyleで削除されてズレる）
					QString line = surface + "\t" + features;	// 未登録語彙（漢字含む surface のみ）
					emit mecabLineParsed(line);
				}
			}
            if (kana == "。") kana = "、…";

            // surface が半角または全角数字のみ → pendingNumber に積む（naist-jdic では kana が
            // "イチ" 等のカナで来るため kana[0].isDigit() では拾えない）
            // 全角数字は半角に正規化してから積む
            static const QRegularExpression numSurfaceRe(QStringLiteral("^[0-9０-９]+$"));
            {
                QString normalized; normalized.reserve(surface.size());
                for (QChar c : surface) {
                    ushort u = c.unicode();
                    normalized += (u >= 0xFF10 && u <= 0xFF19) ? QChar(u - 0xFF10 + u'0') : c;
                }
                if (normalized != surface) surface = normalized;
            }
            if (numSurfaceRe.match(surface).hasMatch()) {
#if FRACTION_READING
                if (pendingSlash) {
                    // 数字1／数字2 → 数字2ブンノ数字1
                    QString kana2 = KanaConverter::convertNumberToKana(surface);
                    QString kana1 = KanaConverter::convertNumberToKana(pendingNumBeforeSlash);
                    kanaResult     += kana2 + "ブンノ" + kana1 + QChar(u' ');
                    baseFormResult += pendingNumBeforeSlash + "／" + surface + QChar(u' ');
                    textResult     += pendingNumBeforeSlash + "／" + surface + QChar(u' ');
                    posResult.append(mecabPosid);
                    pendingSlash = false;
                    pendingNumBeforeSlash.clear();
                    pendingNumber.clear();
                    continue;
                }
#endif
                pendingNumber += surface;
                continue;
            } else if (!pendingNumber.isEmpty()) {
                // 日付助数詞の特殊読み処理
                const QStringList fparts = features.split(',');
                const bool isJosushi = (fparts.size() > 2 && fparts[2] == "助数詞");
                if (isJosushi && surface == "月") {
                    kanaResult     += KanaConverter::monthToKana(pendingNumber.toInt()) + QChar(u' ');
                    baseFormResult += pendingNumber + "月" + QChar(u' ');
                    textResult     += pendingNumber + "月" + QChar(u' ');
                    posResult.append(mecabPosid);
                    pendingNumber.clear();
                    continue;
                } else if (isJosushi && surface == "日") {
                    kanaResult     += KanaConverter::dayToKana(pendingNumber.toInt()) + QChar(u' ');
                    baseFormResult += pendingNumber + "日" + QChar(u' ');
                    textResult     += pendingNumber + "日" + QChar(u' ');
                    posResult.append(mecabPosid);
                    pendingNumber.clear();
                    continue;
                } else if (isJosushi && surface == "歳") {
                    kanaResult     += KanaConverter::saiToKana(pendingNumber.toInt()) + QChar(u' ');
                    baseFormResult += pendingNumber + "歳" + QChar(u' ');
                    textResult     += pendingNumber + "歳" + QChar(u' ');
                    posResult.append(mecabPosid);
                    pendingNumber.clear();
                    continue;
                } else if (surface == "回" || surface == "杯"
                        || surface == "ヶ月" || surface == "か月" || surface == "ヵ月"
                        || surface == "ヶ所" || surface == "か所" || surface == "ヵ所"
                        || surface == "ヶ国" || surface == "か国" || surface == "ヵ国"
                        || surface == "ヶ条" || surface == "か条" || surface == "ヵ条"
                        || surface == "ヶ年" || surface == "か年" || surface == "ヵ年") {
                    // 数字+回/ヵ行助数詞 → 促音化（1回=イッカイ、1ヶ月=イッカゲツ、1ヶ所=イッカショ 等）
                    // pendingNumberは数字部分として促音化し、助数詞はfall-throughで通常出力する
                    QString numKana = KanaConverter::convertNumberToKana(pendingNumber);
                    if      (numKana.endsWith("イチ"))  { numKana.chop(2); numKana += "イッ"; }
                    else if (numKana.endsWith("ロク"))  { numKana.chop(2); numKana += "ロッ"; }
                    else if (numKana.endsWith("ハチ"))  { numKana.chop(2); numKana += "ハッ"; }
                    else if (numKana.endsWith("ジュウ")){ numKana.chop(3); numKana += "ジュッ"; }
                    else if (numKana.endsWith("ヒャク")){ numKana.chop(3); numKana += "ヒャッ"; }
                    kanaResult     += numKana + QChar(u' ');
                    baseFormResult += pendingNumber + QChar(u' ');
                    textResult     += pendingNumber + QChar(u' ');
                    posResult.append(mecabPosid);
                    pendingNumber.clear();
                    // fall-through: 助数詞トークンを通常出力
                } else {
#if FRACTION_READING
                    if (surface == "／" && !pendingSlash) {
                        // 数字の後に／→ 次が数字かもしれないので待機
                        pendingSlash = true;
                        pendingNumBeforeSlash = pendingNumber;
                        pendingNumber.clear();
                        continue;
                    }
                    // ／待機中だったが次が数字でなかった → 通常出力
                    if (pendingSlash) {
                        kanaResult     += KanaConverter::convertNumberToKana(pendingNumBeforeSlash) + QChar(u' ');
                        baseFormResult += pendingNumBeforeSlash + QChar(u' ');
                        textResult     += pendingNumBeforeSlash + QChar(u' ');
                        posResult.append(48);  // 名詞,数（textResultトークン数とposResultの整合を保つ）
                        kanaResult     += QStringLiteral("、");  // ／を区切りとして読み上げ
                        baseFormResult += QStringLiteral("／") + QChar(u' ');
                        textResult     += QStringLiteral("／") + QChar(u' ');
                        posResult.append(0);
                        pendingSlash = false;
                        pendingNumBeforeSlash.clear();
                    }
#endif
                    // ★ pendingNumber をここでフラッシュすると textResult にトークンが1つ増えるが、
                    // posResult に対応する要素を追加しないと、以降全トークンでインデックスがズレ、
                    // DbLookupThread の prevPos 判定（例: 話→ワ の「直前が数詞」判定）が破綻する
                    // （実例: 「第40話」で 話 の直前posが数詞48ではなく話自身のposidになり誤判定）。
                    kanaResult     += KanaConverter::convertNumberToKana(pendingNumber) + QChar(u' ');
                    baseFormResult += pendingNumber + QChar(u' ');
                    textResult     += pendingNumber + QChar(u' ');
                    posResult.append(48);  // 名詞,数
                    pendingNumber.clear();
                }
            }
#if FRACTION_READING
            // pendingSlash中で数字でも助数詞でもないトークンが来た → フラッシュ
            else if (pendingSlash) {
                kanaResult     += KanaConverter::convertNumberToKana(pendingNumBeforeSlash) + QChar(u' ');
                baseFormResult += pendingNumBeforeSlash + QChar(u' ');
                textResult     += pendingNumBeforeSlash + QChar(u' ');
                kanaResult     += QStringLiteral("、");
                baseFormResult += QStringLiteral("／") + QChar(u' ');
                textResult     += QStringLiteral("／") + QChar(u' ');
                pendingSlash = false;
                pendingNumBeforeSlash.clear();
            }
#endif
			if (surface == "様" && (kana == "ヨウ" || kana == "ヨー")) {
				const mecab_node_t* prev = n->prev;
				if (prev && prev->surface && prev->length > 0) {
					QString prevFeature = QString::fromUtf8(prev->feature);
					QString prevPos = prevFeature.section(',', 0, 0);
					QString prevPos2 = prevFeature.section(',', 1, 1); // 品詞細分類1
					// 前が名詞（人名・代名詞含む）または接頭詞（ご主人様の「主人」前の「ご」のような接頭詞の場合も）
					bool prevIsNounOrPronoun =
						prevPos == "名詞" ||
						(prevPos == "接頭詞" );  // 「ご」「お」等の接頭詞の場合は前々トークンで判断できないので名詞扱い
					if (prevIsNounOrPronoun) {
						kana = "サマ";
					}
				}
			}

			// 日=ビ（接尾,一般）→ ニチ（前トークンが名詞,数の場合: 一日・三日等）
			// ただし dayToKana でアラビア数字+日は処理済みのため漢字数詞のみ対象
			if (surface == "日" && kana == "ビ") {
				const mecab_node_t* prev = n->prev;
				if (prev && prev->length > 0) {
					QString prevFeature4 = QString::fromUtf8(prev->feature);
					if (prevFeature4.section(',', 0, 0) == "名詞" && prevFeature4.section(',', 1, 1) == "数")
						kana = "ニチ";
				}
			}

			// 「お歳」は敬語接頭辞＋一般名詞でオトシ。MeCabが歳=サイを選んでもトシへ戻す。
			// 数詞＋歳（三十歳・二歳等）は従来どおりサイ。
			if (surface == "歳") {
				const mecab_node_t* prev = n->prev;
				if (prev && prev->surface && prev->length > 0) {
					const QString prevSurface3 = QString::fromUtf8(prev->surface, prev->length);
					QString prevFeature3 = QString::fromUtf8(prev->feature);
					QString prevPos3a = prevFeature3.section(',', 0, 0);
					QString prevPos3b = prevFeature3.section(',', 1, 1);
					if (prevSurface3 == QStringLiteral("お"))
						kana = QStringLiteral("トシ");
					else if (kana == QStringLiteral("トシ") && prevPos3a == "名詞" && prevPos3b == "数")
						kana = "サイ";
				}
			}

			// 「街にいる間中」「冬の間中」「その間中」は期間全体を表すアイダジュウ。
			// 辞書には姓・地名の「間中=マナカ」も正規登録されているため無効化せず、
			// 直前が動詞・助動詞、「の」、または指示連体詞の場合だけ期間用法へ補正する。
			if (surface == QStringLiteral("間中")) {
				const mecab_node_t* prev = n->prev;
				if (prev && prev->surface && prev->length > 0) {
					const QString prevSurface = QString::fromUtf8(prev->surface, prev->length);
					const QString prevFeature = prev->feature ? QString::fromUtf8(prev->feature) : QString();
					const QString prevPos = prevFeature.section(',', 0, 0);
					const bool durationContext = prevPos == QStringLiteral("動詞")
					    || prevPos == QStringLiteral("助動詞")
					    || prevSurface == QStringLiteral("の")
					    || prevSurface == QStringLiteral("その")
					    || prevSurface == QStringLiteral("この")
					    || prevSurface == QStringLiteral("あの");
					if (durationContext) kana = QStringLiteral("アイダジュウ");
				}
			}

			// 異=コト（古語・単独名詞用法）→ イ（接頭語: 異世界・異常・異動等）
			// 「異なる」は動詞として1トークンになるため影響しない
			if (surface == "異" && kana == "コト") kana = "イ";

			// 一杯=イチハイ → イッパイ（精一杯等で MeCab が 精+一杯 に分割するケース）
			// 杯=ハイ → パイ（漢字数詞 一/六/八/十/百 が直前のとき）
			if (surface == "一杯" && kana == "イチハイ") kana = "イッパイ";
			if (surface == "杯" && kana == "ハイ") {
				const mecab_node_t* prev = n->prev;
				if (prev && prev->length > 0) {
					QString prevSurfHai = QString::fromUtf8(prev->surface, prev->length);
					static const QSet<QString> sokuonNums = { "一", "六", "八", "十", "百" };
					if (sokuonNums.contains(prevSurfHai)) kana = "パイ";
				}
			}

			// 「一＋漢語」の促音化。MeCabが熟語を「一/勝」のように分割すると、
			// 一をイチと出力してしまうため、確認済みの語頭だけを限定補正する。
			// 一律にイッへ変えると「一番」等を壊すので、語彙ごとの集合に限定する。
			if (surface == QStringLiteral("一") && n->next && n->next->surface
			    && n->next->length > 0) {
				const QString nextSurface = QString::fromUtf8(n->next->surface, n->next->length);
				static const QSet<QString> sokuonOneCompounds = {
					QStringLiteral("勝"), QStringLiteral("石"), QStringLiteral("敗"),
					QStringLiteral("生"), QStringLiteral("章"), QStringLiteral("笑"),
					QStringLiteral("将")
				};
				if (kana == QStringLiteral("イチ") && sokuonOneCompounds.contains(nextSurface))
					kana = QStringLiteral("イッ");
			}

			// 家 カ/ケ 判定: 前トークンが固有名詞または爵位（侯爵等）→ ケ（侯爵家・田中家）
			// 前トークンが活動・分野名詞 → カのまま（音楽家・武道家）
			if (surface == "家" && kana == "カ") {
				const mecab_node_t* prev = n->prev;
				if (prev && prev->surface && prev->length > 0) {
					QString prevSurface2 = QString::fromUtf8(prev->surface, prev->length);
					QString prevFeature2 = QString::fromUtf8(prev->feature);
					QString prevPos2a    = prevFeature2.section(',', 0, 0);  // 品詞
					QString prevPos2b    = prevFeature2.section(',', 1, 1);  // 品詞細分類1
					bool prevIsProperNoun = (prevPos2a == "名詞" && prevPos2b == "固有名詞");
					bool prevEndsWithShaku = prevSurface2.endsWith("爵");
					if (prevIsProperNoun || prevEndsWithShaku)
						kana = "ケ";
				}
			}

			// 漢字数詞+回 → 促音化（一回=イッカイ、六回=ロッカイ、八回=ハッカイ）
			// pendingNumberを使わない漢字数字（一,六,八等）+ 助数詞 → 促音化（先読み）
			// 一(ハジメ等の誤読を含む)がヶ月/か月/ヵ月/回の前に来た場合は数詞イチとして扱う
			{
				const mecab_node_t* nextN = n->next;
				if (nextN && nextN->surface && nextN->length > 0) {
					QString nextSurface = QString::fromUtf8(nextN->surface, nextN->length);
					// ヵ行助数詞セット（促音化対象: 1ヶ月=イッカゲツ、1ヶ所=イッカショ 等）
					static const QSet<QString> kaSokuonSet = {
						"ヶ月", "か月", "ヵ月",
						"ヶ所", "か所", "ヵ所",
						"ヶ国", "か国", "ヵ国",
						"ヶ条", "か条", "ヵ条",
						"ヶ年", "か年", "ヵ年",
						"杯",
					};
					// 一+ヵ行助数詞: MeCabがハジメ等に誤読した場合もイッに強制補正
					if (kaSokuonSet.contains(nextSurface) && surface == "一") {
						kana = "イッ";
					}
					// 回/ヵ行助数詞：名詞,数トークンの促音化
					const QStringList fparts2 = features.split(',');
					if (fparts2.size() > 1 && fparts2[1] == "数") {
						bool needsSokuon = (nextSurface == "回") || kaSokuonSet.contains(nextSurface);
						if (needsSokuon) {
							if      (kana.endsWith("イチ"))  { kana.chop(2); kana += "イッ"; }
							else if (kana.endsWith("ロク"))  { kana.chop(2); kana += "ロッ"; }
							else if (kana.endsWith("ハチ"))  { kana.chop(2); kana += "ハッ"; }
							else if (kana.endsWith("ジュウ")){ kana.chop(3); kana += "ジュッ"; }
							else if (kana.endsWith("ヒャク")){ kana.chop(3); kana += "ヒャッ"; }
						}
					}
				}
			}

			// 「何＋助数詞」はナニではなくナン（何度目→ナンドメ等）。
			// ContextReadingDbにも同趣旨の条件があるが、Juman++結合処理や非同期補正を
			// 経由しない経路でも確実に適用されるよう、MeCabの品詞構造が確定した
			// この段階で補正する。表記だけではなく接尾・助数詞POSに限定する。
			if (surface == "何" && n->next && n->next->surface && n->next->length > 0) {
				QString nextFeat = n->next->feature ? QString::fromUtf8(n->next->feature) : QString();
				if (nextFeat.startsWith(QStringLiteral("名詞,接尾,助数詞,"))) {
					kana = "ナン";
				}
			}

			// 接頭的な「実＋名詞」はジツ（実年齢、実店舗、実時間、実世界等）。
			// cost-train後に果実を表す名詞読み「ミ」が選ばれる場合があるため、
			// 次ノードが名詞（数詞を除く）なら限定補正する。
			// 「魔法の実ガチャ」「椎の実型」のような「の＋実」は果実の実なのでミを維持する。
			// 単独の「実」、実＋助詞、実＋数詞にも影響させない。
			if (surface == QStringLiteral("実") && n->next
			    && n->next->surface && n->next->length > 0 && n->next->feature) {
				const QString nextSurface = QString::fromUtf8(n->next->surface, n->next->length);
				const QString nextFeature = QString::fromUtf8(n->next->feature);
				const bool nextIsNonNumericNoun = nextFeature.section(',', 0, 0) == QStringLiteral("名詞")
				    && nextFeature.section(',', 1, 1) != QStringLiteral("数");
				const mecab_node_t* prevN = n->prev;
				const bool followsNo = prevN && prevN->surface && prevN->length > 0
				    && QString::fromUtf8(prevN->surface, prevN->length) == QStringLiteral("の");
				if (nextIsNonNumericNoun && !followsNo) {
					// 「実食」は一般に促音化してジッショク。
					kana = (nextSurface == QStringLiteral("食"))
					    ? QStringLiteral("ジッ") : QStringLiteral("ジツ");
				}
			}

			// 「命を取る／取られる」の命は生命を表す「イノチ」。
			// 「領主の命を受ける」「命に背く」など命令を表す正規の「メイ」は維持するため、
			// 直後が「を」、その次の動詞の基本形が「取る」の場合だけ補正する。
			if (surface == QStringLiteral("命") && n->next && n->next->next
			    && n->next->surface && n->next->length > 0
			    && QString::fromUtf8(n->next->surface, n->next->length) == QStringLiteral("を")
			    && n->next->next->feature) {
				const QString takeFeature = QString::fromUtf8(n->next->next->feature);
				if (takeFeature.section(',', 6, 6) == QStringLiteral("取る"))
					kana = QStringLiteral("イノチ");
			}

			// 何歩 → ナンポ（半濁音化）。
			// 一/二/三…/十/百+歩 は KanaConverter::convertNumericText() が MeCab解析前に
			// テキストレベルで直接カナ化する（一歩→1歩→イッポ 等）ため、ここには漢字のまま来ない。
			// 「何」だけはその変換対象外（数値でないため）で漢字のまま残るので、ここで個別に補正する。
			if (surface == "何" && n->next && n->next->surface && n->next->length > 0) {
				QString nextSurf = QString::fromUtf8(n->next->surface, n->next->length);
				QString nextFeat = n->next->feature ? QString::fromUtf8(n->next->feature) : QString();
				if (nextSurf == "歩" && nextFeat.contains("助数詞")) {
					kana = "ナン";
				}
			}
			if (surface == "歩" && features.contains("助数詞")) {
				const mecab_node_t* prevN = n->prev;
				if (prevN && prevN->surface && prevN->length > 0) {
					QString prevSurf = QString::fromUtf8(prevN->surface, prevN->length);
					if (prevSurf == "何") {
						kana = "ポ";
					}
				}
			}

			// 「一ヶ月」「一ヶ所」「一ヶ国」「一ヶ条」「一ヶ年」等：接続コストの関係で
			// 「ヶ+助数詞」が単一の助数詞ノードとして選ばれることは実質なく、MeCabは
			// 「ヶ」を格助詞「が」等に誤読して 数詞／ヶ／助数詞 の3トークンに分割してしまう
			// （例:「一ヶ月」→イチ/ガ/ツキ、「三ヶ所」→サン/ガ/トコロ 等）。
			// 上のkaSokuonSet判定（隣接ノードが既に「ヶ月」等1トークンの場合）は
			// このため実際にはほぼ発火しないので、分割後の3トークン列を直接検出して補正する。
			{
				static const QSet<QString> kanjiDigitsForKa = { "一","二","三","四","五","六","七","八","九","十","百","千" };
				static const QSet<QString> sokuonDigitsForKa = { "一","六","八","十","百" };
				// 半角/全角アラビア数字（例:「2・3ヶ月後」の「3」）も数詞として扱う。
				// KanaConverterの事前カナ化を素通りしてMeCabに届くケース（複数数字の・連結等）に対応。
				static const QRegularExpression reArabicDigitsForKa(QStringLiteral("^[0-9０-９]+$"));
				auto isDigitTokenForKa = [&](const QString& s) {
					return kanjiDigitsForKa.contains(s) || reArabicDigitsForKa.match(s).hasMatch();
				};
				// 「ヶ」の次に来る助数詞の先頭表記 → 正しい読みのマップ
				// （「月半」のように助数詞に接尾が付くケースは startsWith で判定しつつ、
				//   月半のみゲツハンと個別読みにする）
				static const QHash<QString, QString> kaCounterReadings = {
					{ "月", "ゲツ" }, { "所", "ショ" }, { "国", "コク" },
					{ "条", "ジョウ" }, { "年", "ネン" },
				};
				// (a) 自分が数詞で、次が「ヶ」、その次がヶ行助数詞なら → 促音化
				if (sokuonDigitsForKa.contains(surface) && n->next && n->next->surface && n->next->length > 0) {
					QString nextSurf3 = QString::fromUtf8(n->next->surface, n->next->length);
					if (nextSurf3 == "ヶ" && n->next->next && n->next->next->surface && n->next->next->length > 0) {
						QString nextNextSurf = QString::fromUtf8(n->next->next->surface, n->next->next->length);
						bool isKaCounter = kaCounterReadings.contains(nextNextSurf) ||
							nextNextSurf.startsWith(QStringLiteral("月"));
						if (isKaCounter) {
							if      (surface == "一") kana = "イッ";
							else if (surface == "六") kana = "ロッ";
							else if (surface == "八") kana = "ハッ";
							else if (surface == "十") kana = "ジュッ";
							else if (surface == "百") kana = "ヒャッ";
						}
					}
				}
				// (b) 自分が「ヶ」で、前が数詞・次がヶ行助数詞の場合 → カ（ガ等の誤読を補正）
				if (surface == "ヶ") {
					const mecab_node_t* prevN = n->prev;
					const mecab_node_t* nextN2 = n->next;
					bool prevIsDigit = prevN && prevN->surface && prevN->length > 0 &&
						isDigitTokenForKa(QString::fromUtf8(prevN->surface, prevN->length));
					bool nextIsKaCounter = false;
					if (nextN2 && nextN2->surface && nextN2->length > 0) {
						QString nextSurf4 = QString::fromUtf8(nextN2->surface, nextN2->length);
						nextIsKaCounter = kaCounterReadings.contains(nextSurf4) ||
							nextSurf4.startsWith(QStringLiteral("月"));
					}
					if (prevIsDigit && nextIsKaCounter) {
						kana = "カ";
					}
				}
				// (c) 自分がヶ行助数詞（月/所/国/条/年、または月半）で、前が「ヶ」・前々が数詞の場合
				//     → オン読みに補正（ゲツ/ショ/コク/ジョウ/ネン、月半のみゲツハン）
				if (kaCounterReadings.contains(surface) || surface == "月半") {
					const mecab_node_t* prevN2 = n->prev;
					if (prevN2 && prevN2->surface && prevN2->length > 0 &&
						QString::fromUtf8(prevN2->surface, prevN2->length) == "ヶ") {
						const mecab_node_t* prevPrevN = prevN2->prev;
						bool prevPrevIsDigit = prevPrevN && prevPrevN->surface && prevPrevN->length > 0 &&
							isDigitTokenForKa(QString::fromUtf8(prevPrevN->surface, prevPrevN->length));
						if (prevPrevIsDigit) {
							kana = (surface == "月半") ? "ゲツハン" : kaCounterReadings.value(surface);
						}
					}
				}
			}

			// 「〜の方が」パターン → ホウ（比較・方向）補正
			// MeCab/Juman++/VoiceVox 全員がカタと返すため文脈ルールで対処
			if (surface == "方" && kana == "カタ") {
				const mecab_node_t* nextN = n->next;
				if (nextN && nextN->surface && nextN->length > 0) {
					QString nextSurface = QString::fromUtf8(nextN->surface, nextN->length);
					if (nextSurface == "が") {
						kana = "ホウ";
					}
				}
			}

			// 荷馬車は「ニバシャ」。辞書に一語登録していても学習後コストにより
			// 「荷馬(ニウマ) / 車(シャ)」が選ばれる場合があるため、分割結果も結合する。
			// 荷馬単独の正規読み「ニウマ」は、直後が車でない場合には維持する。
			if (surface == QStringLiteral("荷馬") && n->next
				&& n->next->surface && n->next->length > 0
				&& QString::fromUtf8(n->next->surface, n->next->length) == QStringLiteral("車")) {
				surface = QStringLiteral("荷馬車");
				baseForm = surface;
				kana = QStringLiteral("ニバシャ");
				n = n->next; // 「車」ノードを吸収し、for更新でその次へ進む
			}

			// 「何者」は「ナニモノ」。辞書には一語で登録されていても、学習後コストにより
			// 「何(ナン) / 者(シャ)」の分割経路が優先される場合があるため結合する。
			// 空白を含まない原文をMeCabが隣接2ノードへ分けた場合だけなので、助数詞的な
			// 「何＋者」の別用法を新たに巻き込むことはない。
			if (surface == QStringLiteral("何") && n->next
				&& n->next->surface && n->next->length > 0
				&& QString::fromUtf8(n->next->surface, n->next->length) == QStringLiteral("者")) {
				surface = QStringLiteral("何者");
				baseForm = surface;
				kana = QStringLiteral("ナニモノ");
				n = n->next; // 「者」ノードを吸収し、for更新でその次へ進む
			}

			// 「一方的」が「一(イチ) / 方(カタ) / 的(テキ)」へ分割された場合、
			// 辞書登録済みの「一方=イッポウ」として最初の2ノードを結合する。
			// 後続が「的」の場合だけに限定し、別用法の「一」「方」には影響させない。
			if (surface == QStringLiteral("一") && n->next && n->next->next
				&& n->next->surface && n->next->length > 0
				&& n->next->next->surface && n->next->next->length > 0
				&& QString::fromUtf8(n->next->surface, n->next->length) == QStringLiteral("方")
				&& QString::fromUtf8(n->next->next->surface, n->next->next->length) == QStringLiteral("的")) {
				surface = QStringLiteral("一方");
				baseForm = surface;
				kana = QStringLiteral("イッポウ");
				n = n->next; // 「方」ノードを吸収し、「的」は次の反復で通常処理する
			}

			// 「四方から」などの四方は「シホウ」。学習コストにより
			// 「四(ヨン) / 方(ホウ)」が選ばれても、一語として結合する。
			// 接尾語の「方(カタ／ガタ)」は対象にせず、非自立・一般の方だけを吸収する。
			if (surface == QStringLiteral("四") && n->next
				&& n->next->surface && n->next->length > 0
				&& QString::fromUtf8(n->next->surface, n->next->length) == QStringLiteral("方")
				&& n->next->feature) {
				const QString nextFeature = QString::fromUtf8(n->next->feature);
				if (nextFeature.startsWith(QStringLiteral("名詞,非自立,一般,"))) {
					surface = QStringLiteral("四方");
					baseForm = surface;
					kana = QStringLiteral("シホウ");
					n = n->next; // 「方」ノードを吸収し、for更新でその次へ進む
				}
			}

			// 人名・代名詞・一般名詞などの直後に独立して現れる「達」は複数接尾語の「タチ」。
			// 辞書コストにより人名「達=イタル」が選ばれる場合だけ補正し、
			// 「伊達」「上達」など一語として解析される語には影響させない。
			if (surface == QStringLiteral("達") && kana == QStringLiteral("イタル")) {
				const mecab_node_t* prev = n->prev;
				if (prev && prev->feature) {
					const QString prevFeature = QString::fromUtf8(prev->feature);
					if (prevFeature.startsWith(QStringLiteral("名詞,")))
						kana = QStringLiteral("タチ");
				}
			}

			kanaResult     += kana + QChar(u' ');
			baseFormResult += baseForm + QChar(u' ');
			textResult     += surface + QChar(u' ');
			posResult.append(mecabPosid);

			// 持ち越し語彙が独立していた場合の無音ポーズをトークン出力後に挿入
			if (insertPauseAfterNode) {
				kanaResult     += QString("ンテク") + QChar(u' ');
				baseFormResult += QString("。") + QChar(u' ');
				textResult     += QString("。") + QChar(u' ');
				posResult.append(0);
				insertPauseAfterNode = false;
			}

//            kanaResult += kana;
//            textResult += surface;

            while ( kanaResult.length() >= 32 ) {
				if ( isAnalyzeContinue( surface, n->next, hiraganaChainExtended ))
				{	break;
				}
				// 次チャンク先頭が文脈依存語彙（jumanCorrectSet）に含まれる場合はチャンクを延長
				// juman_correct.txt に登録された語彙は文脈がないと正しく読めないため
				// 例: 「止め」は前文脈がないとヤメ/トメ/トドメが判定できない
				if (n->next && n->next->stat != MECAB_EOS_NODE) {
					QString nextSurface = QString::fromUtf8(n->next->surface, n->next->length);
					if (jumanCorrectSet().contains(nextSurface)) {
						qDebug() << "[ChunkExtend] next=" << nextSurface << "→ extend chunk for context";
						break;
					}
				}
				// 次チャンク先頭が助数詞の場合は分割しない
				// 数字漢字のカナ化（三→サン等）により isKanji が偽になり助数詞が孤立するのを防ぐ
				if (n->next && n->next->stat != MECAB_EOS_NODE) {
					QString nextFeature = QString::fromUtf8(n->next->feature);
					qDebug() << "[ChunkSplitCheck] curr=" << surface << "next_feat=" << nextFeature.left(30);
					if (nextFeature.startsWith("名詞,接尾,助数詞")) {
						qDebug() << "[ChunkExtend] next=助数詞 → extend";
						break;
					}
				}
				// カタカナのみのsurfaceが次もカタカナのみのsurfaceに続く場合は分割しない
				// convertNumericTextで「三人」→「サンニン」のようにカナ化されたトークンが
				// MeCabで「サン」+「ニン」に分割された場合にチェーンを保持するため
				{
					bool isCurrKata = !surface.isEmpty();
					for (QChar c : surface)
						if (c.unicode() < 0x30A0 || c.unicode() > 0x30FF) { isCurrKata = false; break; }
					if (isCurrKata && n->next && n->next->stat != MECAB_EOS_NODE) {
						QString nextSurf2 = QString::fromUtf8(n->next->surface, n->next->length);
						bool isNextKata = !nextSurf2.isEmpty();
						for (QChar c : nextSurf2)
							if (c.unicode() < 0x30A0 || c.unicode() > 0x30FF) { isNextKata = false; break; }
						if (isNextKata) {
							qDebug() << "[ChunkExtend] katakana chain:" << surface << "+" << nextSurf2;
							break;
						}
					}
				}
				qDebug() << "mecabQueue.push():" << entry.lineNumber << textResult;
                entrySplitOccurred = true;  // ★このentryは複数jeに分割される→末尾チャンクもrawOriginalText対象外にする
                PreVoiceVoxEntry je;
				je.chunkId = ++g_chunkSeq;                      // ★ チャンク採番
                je.lineNumber = entry.lineNumber;
				je.mecabKana     = convertKanaToVoiceVoxStyle(kanaResult);
//                je.mecabKana = kanaResult;
				je.mecabBaseForm = baseFormResult;
                je.originalText  = textResult;
                // ★rawOriginalTextはここでは設定しない。1つのentry（fullText）がカナ長32文字超過で
                // 複数のjeに分割される場合、分割後の各jeにentry全体のrawOriginalTextを同じ値のまま
                // コピーすると、再生履歴上で複数チャンクが同一の（本来より広すぎる）原文で照合され、
                // resolveOriginalTextRange()が全チャンクを同一範囲に一致させてしまう不具合があった
                // （Pause中のキー上下/クリック時にハイライトが動かない・別の文が選ばれる原因）。
                // entry全体の原文はループ後の最終チャンク（1行=1jeで済む場合を含む）にのみ設定し、
                // ここでは空のままにしてoriginalText（textResult、分割ごとに正しく異なる）ベースの
                // 照合にフォールバックさせる。
				je.mecabPosid    = posResult;
				je.prevChunkTailPosid   = lastChunkTailPosid;    // 前チャンク末尾品詞を引き継ぐ
				je.prevChunkTailSurface = lastChunkTailSurface;  // 前チャンク末尾表層形を引き継ぐ
				// ContextReadingDb用: dbe側に渡す前チャンク末尾複数トークンは上書き前に控えておく
				QVector<QString> prevTailSurfacesForDb = lastChunkTailSurfaces;
				QVector<unsigned short> prevTailPosidsForDb = lastChunkTailPosids;
				// 次チャンクのために末尾品詞・末尾表層形を保存
				if (!posResult.isEmpty())
					lastChunkTailPosid = posResult.last();
				{
					QStringList toks = textResult.split(u' ', Qt::SkipEmptyParts);
					lastChunkTailSurface = toks.isEmpty() ? QString() : toks.last();
					// ContextReadingDb用: 末尾最大LINK_MAXトークンを保存（[0]=境界直前）
					lastChunkTailSurfaces.clear();
					lastChunkTailPosids.clear();
					int tailCnt = qMin(ContextReadingDb::LINK_MAX, qMin(toks.size(), posResult.size()));
					for (int k = 0; k < tailCnt; ++k) {
						lastChunkTailSurfaces.append(toks[toks.size() - 1 - k]);
						lastChunkTailPosids.append(posResult[posResult.size() - 1 - k]);
					}
				}
				// ContextReadingDb用: 次チャンク先頭になる予定のトークンを先読み（行内に続きがある場合のみ）
				QVector<QString> nextHeadSurfacesForDb;
				QVector<unsigned short> nextHeadPosidsForDb;
				{
					const mecab_node_t* fn = n->next;
					for (int k = 0; k < ContextReadingDb::LINK_MAX && fn && fn->stat != MECAB_EOS_NODE; ++k, fn = fn->next) {
						nextHeadSurfacesForDb.append(QString::fromUtf8(fn->surface, fn->length));
						nextHeadPosidsForDb.append(fn->posid);
					}
				}
				while (openjtalkQueue.full()) {
					preVoiceVoxBackpressure.setWaiting(true);
					if (PlayStateManager::instance().getPlayState() == PlayState::Stop ||
						PlayStateManager::instance().getPlayState() == PlayState::PreStop) {
						mecabQueue.clear();
						wrapper.destroyLattice(lattice);
						wrapper.destroyTagger(tagger);
						wrapper.destroyModel(model);
						runFlags.fetch_and(~Thread_Mecab);
						return;  // 再生停止中なら抜ける
					}
					QThread::msleep(10);
				}
				preVoiceVoxBackpressure.setWaiting(false);
                openjtalkQueue.push(je);
				// ★ DB検索キューにも同一チャンクを積む（VoiceVox 処理と並行）
				{
					DbLookupEntry dbe;
					dbe.chunkId     = je.chunkId;
					dbe.lineNumber  = je.lineNumber;
					dbe.originalText = je.originalText;
					dbe.mecabPosid   = je.mecabPosid;
					for (const QString& reading : kanaResult.split(u' ', Qt::SkipEmptyParts))
						dbe.mecabReadings.append(reading);
					{
						QVector<QString> bs;
						for (const QString& s : je.mecabBaseForm.split(u' '))
							bs.append(s);
						dbe.baseSurfaces = bs;
					}
					dbe.prevChunkTailSurfaces = prevTailSurfacesForDb;
					dbe.prevChunkTailPosids   = prevTailPosidsForDb;
					dbe.nextChunkHeadSurfaces = nextHeadSurfacesForDb;
					dbe.nextChunkHeadPosids   = nextHeadPosidsForDb;
					while (dbLookupQueue.full()) {
						dbLookupBackpressure.setWaiting(true);
						if (PlayStateManager::instance().getPlayState() == PlayState::Stop ||
							PlayStateManager::instance().getPlayState() == PlayState::PreStop) {
							mecabQueue.clear();
							wrapper.destroyLattice(lattice);
							wrapper.destroyTagger(tagger);
							wrapper.destroyModel(model);
							runFlags.fetch_and(~Thread_Mecab);
							return;
						}
						QThread::msleep(10);
					}
					dbLookupBackpressure.setWaiting(false);
					dbLookupQueue.push(dbe);
				}
				if (!unknown.isEmpty())
				{	AiAnalysisEntry unknownWord;
					// ★ チャンク全体(je.originalText/kanaResult)ではなく未知語1語のみを積む。
					//   チャンク全体を入れると writeUnknownKanaEntry が同じチャンク内の
					//   既知語まで「未知語」として一緒に登録してしまう不具合があった。
					unknownWord.originalText = unknown;
					unknownWord.mecabKana.clear();  // 実読み無し → JMdict/広辞苑フォールバックへ回す
					unknownWord.unknownWord = unknown;
					unknownWord.contextText = je.originalText;
					unknownWord.lineNumber = entry.lineNumber;
					unknownWord.sourceType = AiAnalysisEntry::UnknownByMecab;
					unknownWordQueue.push(unknownWord);  // 満杯なら drop、ブロックなし
					unknown.clear();
				}
                kanaResult.clear();
                baseFormResult.clear();
                textResult.clear();
				posResult.clear();                              // ★ チャンク境界でリセット
				break;
            }
        }

        if (!kanaResult.isEmpty()) {
            PreVoiceVoxEntry je;
			je.chunkId = ++g_chunkSeq;                          // ★ チャンク採番
            je.lineNumber = entry.lineNumber;
//            je.mecabKana = kanaResult;
			je.mecabKana     = convertKanaToVoiceVoxStyle(kanaResult);
			je.mecabBaseForm = baseFormResult;
			je.originalText  = textResult;	// ★原文を追加
			// ★entrySplitOccurredがtrue（このentryは既に前段で複数jeに分割済み）の場合、
			// ここに残ったtextResultはentry全体のごく一部でしかないため、entry全体の
			// rawOriginalTextを設定すると前段の分割チャンク（例：「前の文」）まで含む
			// 広すぎる原文で照合されてしまう（実際に「後の文」が前の文まで反転される
			// 不具合として再現した）。entrySplitOccurredがfalse＝このentryがちょうど
			// 1個のjeで収まる場合のみ、entry全体のrawOriginalTextを設定する。
			if (!entrySplitOccurred)
				je.rawOriginalText = rawOriginalText;  // ★数字読み変換前の原文
			je.mecabPosid    = posResult;
			je.prevChunkTailPosid   = lastChunkTailPosid;    // 前チャンク末尾品詞を引き継ぐ
			je.prevChunkTailSurface = lastChunkTailSurface;  // 前チャンク末尾表層形を引き継ぐ
			// ContextReadingDb用: dbe側に渡す前チャンク末尾複数トークンは上書き前に控えておく
			QVector<QString> prevTailSurfacesForDb2 = lastChunkTailSurfaces;
			QVector<unsigned short> prevTailPosidsForDb2 = lastChunkTailPosids;
			if (!posResult.isEmpty())
				lastChunkTailPosid = posResult.last();
			{
				QStringList toks = textResult.split(u' ', Qt::SkipEmptyParts);
				lastChunkTailSurface = toks.isEmpty() ? QString() : toks.last();
				// ContextReadingDb用: 末尾最大LINK_MAXトークンを保存（[0]=境界直前）
				lastChunkTailSurfaces.clear();
				lastChunkTailPosids.clear();
				int tailCnt2 = qMin(ContextReadingDb::LINK_MAX, qMin(toks.size(), posResult.size()));
				for (int k = 0; k < tailCnt2; ++k) {
					lastChunkTailSurfaces.append(toks[toks.size() - 1 - k]);
					lastChunkTailPosids.append(posResult[posResult.size() - 1 - k]);
				}
			}
			// ★ 行末チャンクのため次チャンク先頭は存在しない（nextChunkHead*は空のまま）
			while (openjtalkQueue.full()) {
				preVoiceVoxBackpressure.setWaiting(true);
				if (PlayStateManager::instance().getPlayState() == PlayState::Stop ||
					PlayStateManager::instance().getPlayState() == PlayState::PreStop) {
					mecabQueue.clear();
					wrapper.destroyLattice(lattice);
					wrapper.destroyTagger(tagger);
					wrapper.destroyModel(model);
					runFlags.fetch_and(~Thread_Mecab);
					return;  // 再生停止中なら抜ける
				}
				QThread::msleep(10);
			}
			preVoiceVoxBackpressure.setWaiting(false);
			openjtalkQueue.push(je);
			qDebug() << "MecabParserThread::run()openjtalkQueue.push:" << je.mecabKana;
			// ★ DB検索キューにも同一チャンクを積む（VoiceVox 処理と並行）
			{
				DbLookupEntry dbe;
				dbe.chunkId     = je.chunkId;
				dbe.prevChunkTailSurfaces = prevTailSurfacesForDb2;
				dbe.prevChunkTailPosids   = prevTailPosidsForDb2;
				dbe.lineNumber  = je.lineNumber;
				dbe.originalText = je.originalText;
				dbe.mecabPosid   = je.mecabPosid;
				for (const QString& reading : kanaResult.split(u' ', Qt::SkipEmptyParts))
					dbe.mecabReadings.append(reading);
				{
					QVector<QString> bs;
					for (const QString& s : je.mecabBaseForm.split(u' '))
						bs.append(s);
					dbe.baseSurfaces = bs;
				}
				while (dbLookupQueue.full()) {
					dbLookupBackpressure.setWaiting(true);
					if (PlayStateManager::instance().getPlayState() == PlayState::Stop ||
						PlayStateManager::instance().getPlayState() == PlayState::PreStop) {
						mecabQueue.clear();
						wrapper.destroyLattice(lattice);
						wrapper.destroyTagger(tagger);
						wrapper.destroyModel(model);
						runFlags.fetch_and(~Thread_Mecab);
						return;
					}
					QThread::msleep(10);
				}
				dbLookupBackpressure.setWaiting(false);
				dbLookupQueue.push(dbe);
			}
			if (!unknown.isEmpty())
			{	AiAnalysisEntry unknownWord;
				// ★ チャンク全体(textResult/kanaResult)ではなく未知語1語のみを積む（詳細は上と同様）
				unknownWord.originalText = unknown;
				unknownWord.mecabKana.clear();  // 実読み無し → JMdict/広辞苑フォールバックへ回す
				unknownWord.unknownWord = unknown;
				unknownWord.contextText = je.originalText;
				unknownWord.lineNumber = entry.lineNumber;
				unknownWord.sourceType = AiAnalysisEntry::UnknownByMecab;
				unknownWordQueue.push(unknownWord);  // 満杯なら drop、ブロックなし
				unknown.clear();
			}
        }

//        if (node && node->prev && node->prev->length > 0) {
//            leftoverText = QString::fromUtf8(node->prev->surface, node->prev->length);
//        }
    }

    wrapper.destroyLattice(lattice);
    wrapper.destroyTagger(tagger);
    wrapper.destroyModel(model);

	// AnalysisThread は PlayState を監視しないため、ここで明示的に停止する。
	if (aiThread && aiThread->isRunning()) {
		aiThread->stop();
		delete aiThread;
		aiThread = nullptr;
    }
    // キュー待ちを解除
//    dbLookupQueue.wakeAll();

    if (dbLookupThread && dbLookupThread->isRunning())
        dbLookupThread->wait();

	runFlags.fetch_and(~Thread_Mecab);
}
