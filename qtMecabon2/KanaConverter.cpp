#include "KanaConverter.h"
#include <QStringList>
#include "ProfileManager.h"  // 必要に応じて include
#include <QRegularExpression>
#include <QHash>

QString KanaConverter::extractKanaFromFeature(const QString& feature) {
    QStringList parts = feature.split(',');
    if (parts.size() >= 9)
        return parts.at(8);  // 発音（実音）— 係助詞「は」→ワ など
    if (parts.size() >= 8)
        return parts.at(7);  // 読みフォールバック
    return QString();
}

QString KanaConverter::extractBaseFormFromFeature(const QString& feature) {
    const QStringList parts = feature.split(',');
    if (parts.size() >= 7)
        return parts.at(6);  // 原形は7番目（IPA/UniDic共通）
    return QString();
}

#if 1
QString KanaConverter::convertNumberToKana(const QString& number)
{
    // 5桁以上は4桁ごとの万進法で読む。従来は各桁へ「十万」「万」を付けていたため、
    // 136000 が「ジュウマンサンマンロクセン」になっていた。
    QString integerDigits = number;
    integerDigits.remove(u',');
    integerDigits.remove(u'，');
    static const QRegularExpression largeIntegerRe(QStringLiteral("^[0-9]{5,}$"));
    if (largeIntegerRe.match(integerDigits).hasMatch()) {
        static const QStringList largeUnits = {
            QString(), QStringLiteral("マン"), QStringLiteral("オク"),
            QStringLiteral("チョー"), QStringLiteral("ケイ"), QStringLiteral("ガイ")
        };
        auto readGroup = [](int value) {
            static const QString digits[] = {
                QString(), QStringLiteral("イチ"), QStringLiteral("ニ"), QStringLiteral("サン"),
                QStringLiteral("ヨン"), QStringLiteral("ゴ"), QStringLiteral("ロク"),
                QStringLiteral("ナナ"), QStringLiteral("ハチ"), QStringLiteral("キュー")
            };
            QString r;
            const int sen = value / 1000;
            const int hyaku = (value / 100) % 10;
            const int juu = (value / 10) % 10;
            const int ichi = value % 10;
            if (sen == 1) r += QStringLiteral("セン");
            else if (sen == 3) r += QStringLiteral("サンゼン");
            else if (sen == 8) r += QStringLiteral("ハッセン");
            else if (sen) r += digits[sen] + QStringLiteral("セン");
            if (hyaku == 1) r += QStringLiteral("ヒャク");
            else if (hyaku == 3) r += QStringLiteral("サンビャク");
            else if (hyaku == 6) r += QStringLiteral("ロッピャク");
            else if (hyaku == 8) r += QStringLiteral("ハッピャク");
            else if (hyaku) r += digits[hyaku] + QStringLiteral("ヒャク");
            if (juu == 1) r += QStringLiteral("ジュー");
            else if (juu) r += digits[juu] + QStringLiteral("ジュー");
            if (ichi) r += digits[ichi];
            return r;
        };

        QString result;
        int groupIndex = 0;
        for (int end = integerDigits.size(); end > 0; end -= 4, ++groupIndex) {
            const int start = qMax(0, end - 4);
            const int value = integerDigits.mid(start, end - start).toInt();
            if (!value) continue;
            QString groupReading = readGroup(value);
            QString unit = groupIndex < largeUnits.size() ? largeUnits[groupIndex] : QString();
            if (value == 1 && unit == QStringLiteral("チョー")) groupReading = QStringLiteral("イッ");
            else if (value == 1 && unit == QStringLiteral("ケイ")) groupReading = QStringLiteral("イッ");
            result.prepend(groupReading + unit);
        }
        return result;
    }

    static const QString szDigitYomi[][2] = {
        { "レー", "レー" },
        { "イチ", "イチ" },
        { "ニ",   "ニ" },
        { "サン", "サン" },
        { "ヨン", "ヨン" },
        { "ゴ",   "ゴ" },
        { "ロク", "ロク" },
        { "ナナ", "ナナ" },
        { "ハチ", "ハチ" },
        { "キュー", "キュー" }
    };

    static const QString szKetaYomi[] = {
        "ジュー", "ヒャク", "セン", "マン",
        "ジューマン", "ヒャクマン", "センマン",
        "オク", "ジューオク", "ヒャクオク", "センオク",
        "チョー", "ジュッチョー", "ヒャクチョー", "センチョー",
        "ケイ", "ジュッケイ", "ヒャッケイ", "センケイ",
        "ガイ", "ジュッガイ", "ヒャクガイ", "センガイ"
    };

    static const QSet<QString> standaloneUnits = {
        "オク", "チョー", "ケイ", "ガイ"
        // "マン" は除外：十万(100000)等で「ジューマンマン」になるバグのため
    };

    // 万・億・兆・京・垓は「十/百/千」と異なり、1のときも単位の頭に「いち」を明示する
    // （じゅう/ひゃく/せんは「いち」を言わないが、いちまん/いちおく/いっちょう/いっけい/いちがいは言う。
    // 　ジューマン/ヒャクマン/センマン等の複合単位はこの限りではない＝対象外）
    static const QHash<QString, QString> baseKetaIchiPrefix = {
        { "マン", "イチ" },
        { "オク", "イチ" },
        { "チョー", "イッ" },
        { "ケイ", "イッ" },
        { "ガイ", "イチ" }
    };

    QString result;
    int seisuLength = 0;

    // 整数部の桁数（小数点・カンマは除外）
    for (QChar ch : number) {
        if (ch == '.') break;
        if (ch.isDigit()) ++seisuLength;
    }

    bool isZeroFirst = (!number.isEmpty() && number[0] == '0');
    int remainingDigits = seisuLength;

    for (int i = 0; i < number.length(); ++i) {
        QChar ch = number[i];

        if (ch.isDigit()) {
            int val = ch.digitValue();

            if (isZeroFirst) {
                result += szDigitYomi[val][0];
                continue;
            }

            if (remainingDigits > 1) {
                QString unit;
                int unitIndex = remainingDigits - 2;
                if (unitIndex >= 0 && unitIndex < int(sizeof(szKetaYomi) / sizeof(szKetaYomi[0])))
                    unit = szKetaYomi[unitIndex];

                if (val != 0) {
                    // 音便処理
                    if (unit == "ヒャク") {
                        if (val == 1)
                            result += "ヒャク";
                        else if (val == 3)
                            result += "サンビャク";
                        else if (val == 6)
                            result += "ロッピャク";
                        else if (val == 8)
                            result += "ハッピャク";
                        else
                            result += szDigitYomi[val][0] + unit;
                    } else if (unit == "セン") {
                        if (val == 1)
                            result += "セン";
                        else if (val == 3)
                            result += "サンゼン";
                        else if (val == 8)
                            result += "ハッセン";
                        else if (val == 1 && remainingDigits == seisuLength)
                            result += "イッセン";  // 先頭の千
                        else
                            result += szDigitYomi[val][0] + unit;
                    } else {
                        // 通常の読み
                        if (val == 1 && baseKetaIchiPrefix.contains(unit))
                            result += baseKetaIchiPrefix.value(unit);  // 一万/一億/一兆/一京/一垓
                        else if (val != 1)
                            result += szDigitYomi[val][0];
                        result += unit;
                    }
                } else {
                    // 値が0でも、独立単位は明示的に出力
                    if (standaloneUnits.contains(unit)) {
                        result += unit;
                    }
                }
                --remainingDigits;

            } else {
                // 最下位桁（または1桁のみ）
                if (val != 0 || seisuLength == 1)
                    result += szDigitYomi[val][1];
            }

        } else if (ch == '.') {
            result += "テン";
        } else if (ch == '-') {
            result += "マイナス";
        } else if (ch == ':') {
            result += "コロン";
        } else if (ch == ',') {
            // カンマはスキップ
            continue;
        }
    }

    return result;
}

#else
QString KanaConverter::convertNumberToKana(const QString& number)
{
    static const QString szDigitYomi[][2] = {
        { "レー", "レー" },
        { "イチ", "イチ" },
        { "ニ",   "ニ" },
        { "サン", "サン" },
        { "ヨン", "ヨン" },
        { "ゴ",   "ゴ" },
        { "ロク", "ロク" },
        { "ナナ", "ナナ" },
        { "ハチ", "ハチ" },
        { "キュー", "キュー" }
    };

    static const QString szKetaYomi[] = {
        "ジュー", "ヒャク", "セン", "マン",
        "ジューマン", "ヒャクマン", "センマン",
        "オク", "ジューオク", "ヒャクオク", "センオク",
        "チョー", "ジュッチョー", "ヒャクチョー", "センチョー",
        "ケイ", "ジュッケイ", "ヒャッケイ", "センケン",
        "ガイ", "ジュッガイ", "ヒャクガイ", "センガイ"
    };

    QString result;
    int seisuLength = 0;

    // 整数部の桁数（小数点・カンマは除外）
    for (QChar ch : number) {
        if (ch == '.') break;
        if (ch.isDigit()) ++seisuLength;
    }

    bool isZeroFirst = (!number.isEmpty() && number[0] == '0');
    int remainingDigits = seisuLength;

    for (int i = 0; i < number.length(); ++i) {
        QChar ch = number[i];

        if (ch.isDigit()) {
            int val = ch.digitValue();

            if (isZeroFirst) {
                result += szDigitYomi[val][0];
                continue;
            }

            if (remainingDigits > 1) {
                if (val != 0) {
                    // 単位の読みを決定
                    QString unit;
                    int unitIndex = remainingDigits - 2;
                    if (unitIndex >= 0 && unitIndex < sizeof(szKetaYomi) / sizeof(szKetaYomi[0]))
                        unit = szKetaYomi[unitIndex];

                    // 音便処理
                    if (unit == "ヒャク") {
                        if (val == 3)
                            result += "サンビャク";
                        else if (val == 6)
                            result += "ロッピャク";
                        else if (val == 8)
                            result += "ハッピャク";
                        else
                            result += szDigitYomi[val][0] + unit;
                    } else if (unit == "セン") {
                        if (val == 3)
                            result += "サンゼン";
                        else if (val == 8)
                            result += "ハッセン";
                        else if (val == 1 && remainingDigits == seisuLength)
                            result += "イッセン";  // 先頭の千
                        else
                            result += szDigitYomi[val][0] + unit;
                    } else {
                        // 通常の読み
                        if (val != 1)
                            result += szDigitYomi[val][0];
                        result += unit;
                    }
                }
                --remainingDigits;
            } else {
                // 最下位桁（または1桁のみ）
                if (val != 0 || seisuLength == 1)
                    result += szDigitYomi[val][1];
            }

        } else if (ch == '.') {
            result += "テン";
        } else if (ch == '-') {
            result += "マイナス";
        } else if (ch == ':') {
            result += "コロン";
        } else if (ch == ',') {
            // カンマはスキップ
            continue;
        }
    }

    return result;
}
#endif

QString KanaConverter::convertNumberWithUnit(const QString& input)
{
    // 単位読みマップ
    static const QMap<QString, QString> unitMap = {
        // 時間・長さ・重さ
        { "秒", "ビョウ" }, { "s", "ビョウ" }, { "sec", "ビョウ" }, { "S", "ビョウ" },
        { "ms", "ミリビョウ" }, { "µs", "マイクロビョウ" }, { "us", "マイクロビョウ" },
        { "分", "フン" }, { "時間", "ジカン" },
        { "kg", "キログラム" }, { "g", "グラム" }, { "mg", "ミリグラム" },

        // 電気系
        { "V", "ボルト" }, { "mV", "ミリボルト" }, { "kV", "キロボルト" },
        { "A", "アンペア" }, { "Ω", "オーム" }, { "ohm", "オーム" },
        { "W", "ワット" }, { "kW", "キロワット" },

        // 周波数
        { "Hz", "ヘルツ" }, { "kHz", "キロヘルツ" }, { "MHz", "メガヘルツ" },

        // 角度・温度・補助
        { "°", "ド" }, { "度", "ド" }, { "℃", "ドシー" },
        { "rad", "ラジアン" }, { "dig", "デジット" }, { "digit", "デジット" },

        // 複合単位
        { "rad/s", "ラジアンパービョウ" }, { "km/h", "キロメートルパーアワー" },

        // その他
        { "%", "パーセント" }, { "％", "パーセント" },
        { "ppm", "ピーピーエム" }, { "rpm", "アールピーエム" }, { "fps", "エフピーエス" }
    };

    // 促音化する単位先頭文字（パ行・カ行・タ行・サ行）
	static const QSet<QChar> SokuonTargetInitials = {
		QChar(u'カ'), QChar(u'キ'), QChar(u'ク'), QChar(u'ケ'), QChar(u'コ'),
		QChar(u'サ'), QChar(u'シ'), QChar(u'ス'), QChar(u'セ'), QChar(u'ソ'),
		QChar(u'タ'), QChar(u'チ'), QChar(u'ツ'), QChar(u'テ'), QChar(u'ト'),
		QChar(u'パ'), QChar(u'ピ'), QChar(u'プ'), QChar(u'ペ'), QChar(u'ポ'),
		QChar(u'ハ'), QChar(u'ヒ'), QChar(u'フ'), QChar(u'ヘ'), QChar(u'ホ')
	};

    // 促音化除外単位
    static const QSet<QString> SokuonExcludedUnits = { "ppm", "rpm", "fps", "rad/s", "km/h" };

    // 正規表現で 数字＋単位 に分離
    QRegularExpression re(R"(([\d\.,\-:]+)([^\d\.,\-:]*)$)");
    QRegularExpressionMatch match = re.match(input);

    if (!match.hasMatch()) {
        return convertNumberToKana(input); // 単位なし・数字全体処理
    }

    QString numberPart = match.captured(1);
    QString unitPart = match.captured(2);

    QString numberYomi = convertNumberToKana(numberPart);

    // 単位の読みを取得（なければそのまま）
    QString unitYomi = unitMap.value(unitPart, unitPart);

    // 促音化ルール：ジュウ→ジュッ変換（除外単位を除く）
    if (numberYomi.endsWith("ジュウ") &&
        !unitYomi.isEmpty() &&
        !SokuonExcludedUnits.contains(unitPart)) {
        
        QChar head = unitYomi.at(0);
        if (SokuonTargetInitials.contains(head)) {
            numberYomi.chop(2); // "ジュウ"を消して
            numberYomi += "ジュッ";
        }
    }

    return numberYomi + unitYomi;
}

QString KanaConverter::convertTextSegment(const QString& input)
{
    // 通貨記号対応（¥, $, €, £）
    QRegularExpression currencyRe(R"(^([¥$€£])([\d\.,\-:]+)(円|ドル|ユーロ|ポンド)?$)");
    QRegularExpressionMatch match = currencyRe.match(input);

    if (match.hasMatch()) {
        QString symbol = match.captured(1);
        QString numberPart = match.captured(2);
        QString trailingUnit = match.captured(3); // 後続の「円」など
        QString numberYomi = convertNumberToKana(numberPart);

        QString unitYomi;
        if (symbol == "¥") unitYomi = "エン";
        else if (symbol == "$") unitYomi = "ドル";
        else if (symbol == "€") unitYomi = "ユーロ";
        else if (symbol == "£") unitYomi = "ポンド";

        // 「記号と単位が重複」していれば1つだけにする
        if (!trailingUnit.isEmpty()) {
            // 「￥100円」→「ヒャクエン」 ← すでに unitYomi がエンなら trailingUnit は無視
            return numberYomi + unitYomi;
        }

        return numberYomi + unitYomi;
    }

    // 通常の 数字＋単位 パターン処理へ委譲
    return convertNumberWithUnit(input);
}


// 全角英字→半角英字、全角数字→半角数字。
// さらに「孤立した1文字アルファベット（前後に英字なし）」は大文字化し
// VoiceVoxが "エー"/"ビー" 等と読めるようにする。
// 英文中の冠詞 "a" も孤立扱いになるが、大文字 "A" になっても発音上の問題は小さい。
QString KanaConverter::alphaToFullWidthLower(const QString& input)
{
    QString result = input;
    for (QChar& ch : result) {
        ushort code = ch.unicode();
        // 半角大文字 A-Z → 全角小文字 ａ-ｚ
        if      ('A' <= ch && ch <= 'Z') ch = QChar(u'ａ' + (code - 'A'));
        // 半角小文字 a-z → 全角小文字 ａ-ｚ
        else if ('a' <= ch && ch <= 'z') ch = QChar(u'ａ' + (code - 'a'));
        // 全角大文字 Ａ-Ｚ → 全角小文字 ａ-ｚ
        else if (u'Ａ' <= ch && ch <= u'Ｚ') ch = QChar(u'ａ' + (code - u'Ａ'));
        // 全角小文字 ａ-ｚ → そのまま（変更不要だが明示）
    }
    return result;
}

QString KanaConverter::normalizeAlphabetAndNumber(const QString& input)
{
    QString result = input;

    // パス1: 全角英字/数字 → 半角（ケース保持）
    for (QChar& ch : result) {
        ushort code = ch.unicode();
        if      (u'Ａ' <= ch && ch <= u'Ｚ') ch = QChar(code - u'Ａ' + u'A');
        else if (u'ａ' <= ch && ch <= u'ｚ') ch = QChar(code - u'ａ' + u'a');
        else if (u'０' <= ch && ch <= u'９') ch = QChar(code - u'０' + u'0');
    }

    // パス2: 孤立した1文字小文字アルファベット → 大文字化
    // 「前後どちらにも英字が隣接していない」＝単独のアルファベット記号（ランクA等）
    // パス1後なので全角英字は既に半角に変換済み
    auto isLetter = [](QChar c) {
        return ('A' <= c && c <= 'Z') || ('a' <= c && c <= 'z');
    };
    for (int i = 0; i < result.size(); ++i) {
        QChar ch = result[i];
        if (!('a' <= ch && ch <= 'z')) continue;
        bool prevLetter = (i > 0)                 && isLetter(result[i - 1]);
        bool nextLetter = (i + 1 < result.size()) && isLetter(result[i + 1]);
        if (!prevLetter && !nextLetter)
            result[i] = ch.toUpper();
    }

    return result;
}

QString KanaConverter::hiraganaToKatakana(const QString& input)
{
    QString result = input;
    for (QChar& ch : result) {
        ushort code = ch.unicode();
        // ひらがな範囲（U+3041〜U+3096）をカタカナにシフト（U+30A1〜U+30F6）
        if (code >= 0x3041 && code <= 0x3096) {
            ch = QChar(code + 0x60);
        }
    }
    return result;
}

void KanaConverter::xchgJIS2004(QString* pline)
{
    static const QString unsafe[][2] = {
        { "俱", "倶" }, { "剝", "剥" }, { "吞", "呑" },
        { "噓", "嘘" }, { "姸", "妍" }, { "瘦", "痩" },
        { "繫", "繋" }
    };
    for (const auto& pair : unsafe) {
        pline->replace(pair[0], pair[1]);
    }
}

// (\d+)日 の特殊読みテーブル。テーブルにない日は通常の数字読み＋ニチ
QString KanaConverter::dayToKana(int day)
{
    switch (day) {
    case  1: return "ついたち";
    case  2: return "ふつか";
    case  3: return "みっか";
    case  4: return "よっか";
    case  5: return "いつか";
    case  6: return "むいか";
    case  7: return "なのか";
    case  8: return "ようか";
    case  9: return "ここのか";
    case 10: return "とおか";
    case 14: return "じゅうよっか";
    case 20: return "はつか";
    case 24: return "にじゅうよっか";
    default: return KanaConverter::convertNumberToKana(QString::number(day)) + "ニチ";
    }
}

// N歳の読み。促音化（1歳=イッサイ、8歳=ハッサイ、10歳=ジュッサイ）と20歳=ハタチに対応
QString KanaConverter::saiToKana(int age)
{
    if (age == 20) return "ハタチ";

    QString n = convertNumberToKana(QString::number(age));
    // チ末尾（1・8・11・18・21… ）→ チ→ッ
    if (n.endsWith("イチ"))      { n.chop(2); n += "イッ"; }
    else if (n.endsWith("ハチ")) { n.chop(2); n += "ハッ"; }
    // ジュー/ジュウ末尾（10・30・40… ）→ ジュッ
    else if (n.endsWith("ジュー") || n.endsWith("ジュウ")) { n.chop(3); n += "ジュッ"; }
    return n + "サイ";
}

// N時（時刻）の読み。4時=ヨジ、7時=シチジ、9時=クジ の不規則読みに対応。
// 13時以降は一の位が4/7/9のときのみ不規則読みを適用（14時=ジュウヨジ 等）。
QString KanaConverter::hourToKana(int hour)
{
    static const QString tbl[] = {
        "", "イチジ", "ニジ", "サンジ", "ヨジ", "ゴジ",
        "ロクジ", "シチジ", "ハチジ", "クジ", "ジュウジ",
        "ジュウイチジ", "ジュウニジ"
    };
    if (hour >= 1 && hour <= 12)
        return tbl[hour];

    QString n = convertNumberToKana(QString::number(hour));
    switch (hour % 10) {
    case 4: if (n.endsWith("ヨン")) { n.chop(2); n += "ヨ"; } break;
    case 7: if (n.endsWith("ナナ")) { n.chop(2); n += "シチ"; } break;
    case 9: if (n.endsWith("キュー")) { n.chop(3); n += "ク"; } break;
    default: break;
    }
    return n + "ジ";
}

// (\d+)月 の読み（1〜12月）
QString KanaConverter::monthToKana(int month)
{
    static const QString tbl[] = {
        "", "いちがつ", "にがつ", "さんがつ", "しがつ", "ごがつ",
        "ろくがつ", "しちがつ", "はちがつ", "くがつ", "じゅうがつ",
        "じゅういちがつ", "じゅうにがつ"
    };
    if (month >= 1 && month <= 12)
        return tbl[month];
    return KanaConverter::convertNumberToKana(QString::number(month)) + "ガツ";
}

// 漢数字の連続（例："千九百四十"）を半角数字文字列（"1940"）に変換する。
// 位取り（十=10,百=100,千=1000）の直前に数字（一〜九）があればそれを掛け、
// 無ければ1を掛ける（例："十"単独→10）。末尾に位取りを伴わない数字が残れば
// 一の位として加算する（例："千九百四十四"→1944）。
QString KanaConverter::kanjiNumeralRunToArabic(const QString& run)
{
    static const QHash<QChar, int> digitMap = {
        { u'一', 1 }, { u'二', 2 }, { u'三', 3 }, { u'四', 4 }, { u'五', 5 },
        { u'六', 6 }, { u'七', 7 }, { u'八', 8 }, { u'九', 9 },
    };
    static const QHash<QChar, int> unitMap = {
        { u'十', 10 }, { u'百', 100 }, { u'千', 1000 },
    };
    qint64 total = 0;
    int pending = 0;
    bool pendingSet = false;
    for (const QChar& c : run) {
        if (digitMap.contains(c)) {
            pending = digitMap.value(c);
            pendingSet = true;
        } else if (unitMap.contains(c)) {
            total += static_cast<qint64>(pendingSet ? pending : 1) * unitMap.value(c);
            pending = 0;
            pendingSet = false;
        }
    }
    if (pendingSet) total += pending;
    return QString::number(total);
}

QString KanaConverter::convertNumericText(const QString& originalText)
{
    QString normalized = normalizeAlphabetAndNumber(originalText);  // 半角数字に
    QString result = normalized;
    xchgJIS2004(&result);

    // 正しい3桁区切りのカンマだけを除去し、後続の既存数値処理へ渡す。
    // 例: 24,000 -> 24000、1,234,567円 -> 1234567円。
    // 「24, 000」のように空白を挟む表記や「12,34」のような不正な区切りは、
    // 別の文・列挙を誤って連結する可能性があるため対象にしない。
    {
        static const QRegularExpression groupedNumberRe(
            QStringLiteral("(?<!\\d)\\d{1,3}(?:[,，]\\d{3})+(?![\\d,，])"));
        QRegularExpressionMatchIterator it = groupedNumberRe.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            const QRegularExpressionMatch& m = matches[k];
            QString digits = m.captured();
            digits.remove(u',');
            digits.remove(u'，');
            result.replace(m.capturedStart(), m.capturedLength(), digits);
        }
    }

    // 数字直後の英字単位は、MeCabではアルファベット読み（2m→ニエム等）が
    // 単位読みより低コストになりやすい。数字と隣接する場合だけここで単位として
    // 確定し、M氏・Aランクなど通常の英字表記には影響させない。
    // normalizeAlphabetAndNumber() 後なので全角英数字にも対応する。
    {
        static const struct { const char* unit; const char* kana; } unitTable[] = {
            // 速度・面積・体積（長い単位を先に処理）
            { "km/h", "キロメートルパージカン" },
            { "m/s",  "メートルパービョウ" },
            { "km",   "キロメートル" },
            { "cm",   "センチメートル" },
            { "mm",   "ミリメートル" },
            { "um",   "マイクロメートル" },
            { "nm",   "ナノメートル" },
            { "m²",   "ヘイホウメートル" },
            { "m2",   "ヘイホウメートル" },
            { "cm²",  "ヘイホウセンチメートル" },
            { "cm2",  "ヘイホウセンチメートル" },
            { "mm²",  "ヘイホウミリメートル" },
            { "mm2",  "ヘイホウミリメートル" },
            { "m³",   "リッポウメートル" },
            { "m3",   "リッポウメートル" },
            { "cm³",  "リッポウセンチメートル" },
            { "cm3",  "リッポウセンチメートル" },
            { "mm³",  "リッポウミリメートル" },
            { "mm3",  "リッポウミリメートル" },
            { "m",    "メートル" },

            // 容量
            { "dl", "デシリットル" },
            { "ml", "ミリリットル" },
            { "cl", "センチリットル" },
            { "l",  "リットル" },

            // 質量
            { "kg", "キログラム" },
            { "mg", "ミリグラム" },
            { "ug", "マイクログラム" },
            { "g",  "グラム" },
            { "t",  "トン" },

            // 時間
            { "ms",  "ミリビョウ" },
            { "us",  "マイクロビョウ" },
            { "ns",  "ナノビョウ" },
            { "sec", "ビョウ" },
            { "s",   "ビョウ" },

            // 周波数・電気・力学
            { "ghz", "ギガヘルツ" },
            { "mhz", "メガヘルツ" },
            { "khz", "キロヘルツ" },
            { "hz",  "ヘルツ" },
            { "mv",  "ミリボルト" },
            { "kv",  "キロボルト" },
            { "v",   "ボルト" },
            { "ma",  "ミリアンペア" },
            { "a",   "アンペア" },
            { "mw",  "ミリワット" },
            { "kw",  "キロワット" },
            { "w",   "ワット" },
            { "mpa", "メガパスカル" },
            { "kpa", "キロパスカル" },
            { "pa",  "パスカル" },
            { "kj",  "キロジュール" },
            { "j",   "ジュール" },
            { "n",   "ニュートン" },
            { "ohm", "オーム" },
        };

        for (const auto& u : unitTable) {
            const QString unit = QString::fromUtf8(u.unit);
            const QString kana = QString::fromUtf8(u.kana);
            QRegularExpression re(
                QStringLiteral("(?<![\\d.])([0-9]+(?:\\.[0-9]+)?)\\s*(%1)(?![A-Za-z])")
                    .arg(QRegularExpression::escape(unit)),
                QRegularExpression::CaseInsensitiveOption);
            QRegularExpressionMatchIterator it = re.globalMatch(result);
            QList<QRegularExpressionMatch> matches;
            while (it.hasNext()) matches.append(it.next());
            for (int k = matches.size() - 1; k >= 0; --k) {
                const auto& m = matches[k];
                result.replace(m.capturedStart(), m.capturedLength(),
                               convertNumberToKana(m.captured(1)) + kana);
            }
        }

        // 記号を含むため英字テーブルとは分ける。
        static const struct { const char* unit; const char* kana; } symbolUnitTable[] = {
            { "µm", "マイクロメートル" }, { "μm", "マイクロメートル" },
            { "µg", "マイクログラム" },   { "μg", "マイクログラム" },
            { "µs", "マイクロビョウ" },   { "μs", "マイクロビョウ" },
            { "Ω",  "オーム" },             { "℃",  "ドシー" },
            { "%",  "パーセント" },         { "％",  "パーセント" },
        };
        for (const auto& u : symbolUnitTable) {
            const QString unit = QString::fromUtf8(u.unit);
            const QString kana = QString::fromUtf8(u.kana);
            QRegularExpression re(
                QStringLiteral("(?<![\\d.])([0-9]+(?:\\.[0-9]+)?)\\s*(%1)")
                    .arg(QRegularExpression::escape(unit)));
            QRegularExpressionMatchIterator it = re.globalMatch(result);
            QList<QRegularExpressionMatch> matches;
            while (it.hasNext()) matches.append(it.next());
            for (int k = matches.size() - 1; k >= 0; --k) {
                const auto& m = matches[k];
                result.replace(m.capturedStart(), m.capturedLength(),
                               convertNumberToKana(m.captured(1)) + kana);
            }
        }
    }

    // 「一人称」のPDF抽出時の文字化けで「ヒトリ称」となっているケースを補正。
    // ヒトリ（カタカナ、辞書引きに使われない純カタカナ語）+ 称 の組み合わせは
    // 他の語で使われることがないため、単純な文字列置換で「一人称」に戻す。
    // これによりNoun.csvの一人称→イチニンショウのエントリがそのまま使われる。
    result.replace(QStringLiteral("ヒトリ称"), QStringLiteral("一人称"));

    // (\d+)～(\d+) → 数字範囲のチルダ（全角～/波ダッシュ〜/半角~）を「カラ」と読む
    // 例: 2～4日 → ニカラ4日 →（後続の日付/助数詞パターンで）ニカラヨッカ
    // 左側の数字はここでカナ化するが、右側の数字は「日」「月」等の助数詞に
    // 特殊読みがある場合に備え、後続の各パターンに処理させるため半角数字のまま残す
    {
        QRegularExpression re(QStringLiteral("(\\d+)\\s*[～〜~]\\s*(\\d+)"));
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            QString rep = convertNumberToKana(m.captured(1)) + QStringLiteral("カラ") + m.captured(2);
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }

    // (漢数字)～(漢数字) → 半角数字の範囲と同様に「カラ」と読む
    // 例: 二～三日 → ニカラ3日 →（後続の日付/助数詞パターンで処理）
    // 実小説コーパス調査で「二～三日」「二～三年」「十二～三歳」等、漢数字の範囲表現が
    // 上の半角数字版だけでは捕捉できず素通りしていたことが判明したため追加。
    // 半角数字版と同じ理由で、右側は半角数字に変換した状態のまま残し、後続の
    // 助数詞パターンに処理を委ねる（漢数字のまま残すと既存の「(\d+)助数詞」系パターンに乗らない）
    {
        QRegularExpression re(QStringLiteral(u"([一二三四五六七八九十百千]+)\\s*[～〜~]\\s*([一二三四五六七八九十百千]+)"));
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            QString leftArabic = kanjiNumeralRunToArabic(m.captured(1));
            QString rightArabic = kanjiNumeralRunToArabic(m.captured(2));
            QString rep = convertNumberToKana(leftArabic) + QStringLiteral("カラ") + rightArabic;
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }

    // ひらがな/カタカナ直後の「～」を長音記号「ー」として扱う
    // （「そうだね～」「キタ～！」等、口語で伸ばし棒の代わりに使われるチルダ表記に対応）
    // ただし直後が漢字の場合は対象外とする。実小説コーパス3161件のチルダ出現を分析した結果、
    // 直後が漢字になるケースはほぼ「二～三日」等の範囲表現（上のブロックで変換済み）か
    // 「～サブタイトル～」等の装飾的な章タイトル区切りであり、長音記号として使われる
    // ケースは直後が句読点・閉じ括弧・別のかな・～連続のいずれかだった。
    // （まれに「ほっほほ～興奮する」のように直後が漢字へ続く長音の取りこぼしがあるが、
    // 頻度が低いため許容する）
    {
        static const QRegularExpression reElongation(
            QStringLiteral(u"(?<=[\u3040-\u30ff])[～〜~]+(?![\u4e00-\u9fff])"));
        QRegularExpressionMatchIterator it = reElongation.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            result.replace(m.capturedStart(), m.capturedLength(), QString(m.capturedLength(), QChar(u'ー')));
        }
    }

    // --- 日付パターンを先に変換（一般数字変換より前に処理） ---
    // トークン間にスペースが入っていても対応できるよう \s* を挿入
    // (\d+)月(\d+)日 → まとめて処理
    {
        QRegularExpression re("(\\d+)\\s*月\\s*(\\d+)\\s*日");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        // 後ろから置換してインデックスずれを防ぐ
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            QString rep = monthToKana(m.captured(1).toInt()) + dayToKana(m.captured(2).toInt());
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }
    // (\d+)月 単独
    {
        QRegularExpression re("(\\d+)\\s*月");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            result.replace(m.capturedStart(), m.capturedLength(), monthToKana(m.captured(1).toInt()));
        }
    }
    // 分数 (\d+)／(\d+) はここでカナ変換しない
    // → MeCabが 数字・／・数字 の3トークンに分割し、MecabParserThread の FRACTION_READING が
    //   正しい順序（分母ブンノ分子）で処理するため
    // (\d+)つ → 和語数詞（ひとつ〜とお）
    {
        static const QString wagoTsu[] = {
            "",         // 0: なし
            "ヒトツ",   // 1
            "フタツ",   // 2
            "ミッツ",   // 3
            "ヨッツ",   // 4
            "イツツ",   // 5
            "ムッツ",   // 6
            "ナナツ",   // 7
            "ヤッツ",   // 8
            "ココノツ", // 9
            "トオ",     // 10
        };
        QRegularExpression re("(\\d+)つ");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            int n = m.captured(1).toInt();
            QString rep = (n >= 1 && n <= 10) ? wagoTsu[n] : (convertNumberToKana(m.captured(1)) + "ツ");
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }
    // 漢数字2文字以上の連続＋助数詞 → まとめて半角数字に変換
    // （下の1文字ブロックより必ず先に実行すること。先に1文字ブロックを走らせると
    //   「千九百四十年」のような数のうち「十年」等の部分文字列だけが機械的に置換され、
    //   残りの漢数字と数字が混在した壊れた文字列になってしまう。例：
    //   「千九百四十年」→（誤）「千九百四10年」→ さらに(\d+)年処理で「千九百四ジュウネン」）
    {
        // 日は日付の特殊読み（一日/二十日等）と衝突するため対象外。1文字ブロック側の
        // 除外方針と揃える。丈が続く「分」（例：七分丈）は1文字分の連続では{2,}に
        // マッチしないため、ここでは考慮不要。
        static const QString josushiMulti = QString::fromUtf8(
            "人個匹尾杯分秒曲膳枚歩羽冊本着台頭年男女割巻回");
        QString pattern = QStringLiteral(u"[一二三四五六七八九十百千]{2,}(?=[") + josushiMulti + QStringLiteral(u"])");
        QRegularExpression reRun(pattern);
        QRegularExpressionMatchIterator runIt = reRun.globalMatch(result);
        QList<QRegularExpressionMatch> runMatches;
        while (runIt.hasNext()) runMatches.append(runIt.next());
        for (int k = runMatches.size() - 1; k >= 0; --k) {
            const auto& m = runMatches[k];
            QString arabic = kanjiNumeralRunToArabic(m.captured(0));
            result.replace(m.capturedStart(), m.capturedLength(), arabic);
        }
    }
    // 漢数字1文字＋助数詞 → 半角数字に置換（既存の(\d+)助数詞パターンに乗せるため）
    // ★ 助数詞を追加する場合はこのリストに追記する
    {
        static const struct { QChar kanji; ushort digit; } kanjiDigits[] = {
            { u'一', '1' }, { u'二', '2' }, { u'三', '3' }, { u'四', '4' }, { u'五', '5' },
            { u'六', '6' }, { u'七', '7' }, { u'八', '8' }, { u'九', '9' },
        };
        // 助数詞リスト（後から追加可能）
        static const QString josushi = QString::fromUtf8(
            "人個匹尾杯分秒曲膳枚歩羽冊本着台頭年男女割巻回日");
        for (const auto& kd : kanjiDigits) {
            for (int ji = 0; ji < josushi.size(); ++ji) {
                // 「一日」は日付(1日=ツイタチ)と期間(一日=イチニチ)で読みが文脈依存のため、
                // 機械的な数字変換対象から除外し、MeCabの通常解析に委ねる
                if (kd.kanji == u'一' && josushi[ji] == u'日')
                    continue;
                // 「一人前」「一人称」は複合語(イチニンマエ/イチニンショウ)として辞書登録済みのため、
                // 直後が「前」「称」の場合のみ変換から除外し、MeCabの通常解析に委ねる
                // （除外しないと「一人」が先にヒトリへ機械変換され、複合語判定が働かなくなる）
                // ★ さらに「一人」がテキスト末尾にある場合も変換を保留する。
                //   このresultはchunk単位のテキストのため、末尾の場合は直後の「前」「称」が
                //   次chunkに分断されて見えていないだけの可能性がある
                //  （原文の行送りが「…一人｜前の商人…」のように「一人」と「前」の間で
                //   割れるケースで実際に「ヒトリ」に誤変換される不具合が発生したため）。
                //   保留すればMeCabの通常解析に委ねられ、leftoverText経由で次chunkと
                //   結合された時点で改めてこの判定が行われる。
                if (kd.kanji == u'一' && josushi[ji] == u'人') {
                    QRegularExpression re("一人");
                    QRegularExpressionMatchIterator matchIt = re.globalMatch(result);
                    QList<QRegularExpressionMatch> ichininMatches;
                    while (matchIt.hasNext()) ichininMatches.append(matchIt.next());
                    for (int mk = ichininMatches.size() - 1; mk >= 0; --mk) {
                        const auto& mm = ichininMatches[mk];
                        int endPos = mm.capturedEnd();
                        bool atEnd = (endPos >= result.length());
                        QString nextChar = atEnd ? QString() : result.mid(endPos, 1);
                        bool followedByExcluded = (nextChar == QStringLiteral("前") || nextChar == QStringLiteral("称"));
                        if (!atEnd && !followedByExcluded) {
                            result.replace(mm.capturedStart(), mm.capturedLength(), "1人");
                        }
                    }
                    continue;
                }
                // 「二人前」は人数そのものの「二人（フタリ）」ではなく、料理などの
                // 分量を表す「二人前（ニニンマエ）」として辞書登録している。
                // 「二人」を先に「2人」へ変換するとフタリマエになってしまうため保護する。
                if (kd.kanji == u'二' && josushi[ji] == u'人') {
                    const QRegularExpression reFutariNotMae(QStringLiteral(u"二人(?!前)"));
                    result.replace(reFutariNotMae, QStringLiteral("2人"));
                    continue;
                }
                QString pattern = QString(kd.kanji) + josushi[ji];
                QString replacement = QString(QChar(kd.digit)) + josushi[ji];
                if (josushi[ji] == u'分') {
                    // 「七分丈」等は仕立て用語（分丈=ブタケ、時間の分/フンとは別語）のため、
                    // 直後が「丈」の場合は機械変換せずMeCabの通常解析（ContextReadingDb含む）に委ねる。
                    // 除外しないと「七分」がここでフンに機械変換され、丈と分離できなくなる。
                    // 「八分目」も割合を表すハチブンメであり、時間のハップンではない。
                    // 辞書には「八分目」「腹八分目」が登録済みなので、目の直前も保護する。
                    // 「五分の関係」は時間の5分ではなく、対等・半分を表すゴブ。
                    // 「五分の休憩」まで除外すると時間表現を壊すため、この慣用連語だけ
                    // 数字化せず辞書の五分=ゴブへ委ねる。
                    const QString followingExclusion = kd.kanji == u'五'
                        ? QStringLiteral(u"(?!丈|の関係)")
                        : (kd.kanji == u'八' ? QStringLiteral(u"(?![丈目])")
                                              : QStringLiteral(u"(?!丈)"));
                    const QRegularExpression reBunNotTake(
                        QRegularExpression::escape(pattern)
                        + followingExclusion);
                    result.replace(reBunNotTake, replacement);
                } else {
                    result.replace(pattern, replacement);
                }
            }
        }
        // 十・百・千＋助数詞 → 10・100・1000＋助数詞（既存の(\d+)助数詞パターンに乗せるため）
        for (int ji = 0; ji < josushi.size(); ++ji) {
            if (josushi[ji] == u'分') {
                // 「十分」は「じゅうぶん(足りている)」という独立した複合語として辞書に
                // 正しい読みが登録されているため、「十」が単独（＝ちょうど10）のときは
                // 機械変換せずMeCabの通常解析に委ねる。
                // ただし「四十分(40分)」のように十が一〜九の直後に来て二桁の数の
                // 一部を成す場合は本来の時間の助数詞なので、その場合のみ変換する。
                static const QRegularExpression reTensJuFun(
                    QStringLiteral(u"(?<=[一二三四五六七八九])十分"));
                result.replace(reTensJuFun, QStringLiteral("10分"));
            } else {
                result.replace(QString(u'十') + josushi[ji],  "10"   + QString(josushi[ji]));
            }
            result.replace(QString(u'百') + josushi[ji],  "100"  + QString(josushi[ji]));
            result.replace(QString(u'千') + josushi[ji],  "1000" + QString(josushi[ji]));
        }
    }
    // (\d+)人 → 助数詞ニン（1人=ヒトリ、2人=フタリ、特殊変化あり）
    {
        QRegularExpression re("(\\d+)人");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            int n = m.captured(1).toInt();
            QString rep;
            if      (n == 1)  rep = "ヒトリ";
            else if (n == 2)  rep = "フタリ";
            else if (n == 4)  rep = "ヨニン";
            else              rep = convertNumberToKana(m.captured(1)) + "ニン";
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }
    // (\d+)杯 → 促音便・濁音変化あり（1杯=イッパイ、3杯=サンバイ、6杯=ロッパイ、8杯=ハッパイ、10杯=ジュッパイ）
    {
        QRegularExpression re("(\\d+)杯");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            int n = m.captured(1).toInt();
            QString rep;
            int mod = n % 10;
            if (mod == 3 || mod == 0) {
                // 3の倍数・10の倍数 → バイ/パイ
                QString numKana = convertNumberToKana(m.captured(1));
                if (numKana.endsWith("ジュウ")) { numKana.chop(3); rep = numKana + "ジュッパイ"; }
                else if (numKana.endsWith("ヒャク")) { numKana.chop(3); rep = numKana + "ヒャッパイ"; }
                else if (mod == 3)                { rep = numKana + "バイ"; }
                else                               { rep = numKana + "ハイ"; }
            } else if (mod == 1 || mod == 6 || mod == 8) {
                QString numKana = convertNumberToKana(m.captured(1));
                if      (numKana.endsWith("イチ"))  { numKana.chop(2); rep = numKana + "イッパイ"; }
                else if (numKana.endsWith("ロク"))  { numKana.chop(2); rep = numKana + "ロッパイ"; }
                else if (numKana.endsWith("ハチ"))  { numKana.chop(2); rep = numKana + "ハッパイ"; }
                else                                { rep = numKana + "ハイ"; }
            } else {
                rep = convertNumberToKana(m.captured(1)) + "ハイ";
            }
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }
    // (\d+)個 → 促音便あり（1個=いっこ、6個=ろっこ、8個=はっこ、10個=じゅっこ）
    {
        QRegularExpression re("(\\d+)個");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            int n = m.captured(1).toInt();
            QString rep;
            if      (n == 1)  rep = "イッコ";
            else if (n == 6)  rep = "ロッコ";
            else if (n == 8)  rep = "ハッコ";
            else if (n == 10) rep = "ジュッコ";
            else              rep = convertNumberToKana(m.captured(1)) + "コ";
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }
    // (\d+)匹 → 促音便・濁音変化あり（1匹=イッピキ、3匹=サンビキ、6匹=ロッピキ、8匹=ハッピキ、10匹=ジュッピキ）
    {
        QRegularExpression re("(\\d+)匹");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            int n = m.captured(1).toInt();
            QString rep;
            int mod = n % 10;
            if (mod == 3) {
                // 濁音: 3の位 → ビキ (数字部分は変化なし)
                rep = convertNumberToKana(m.captured(1)) + "ビキ";
            } else if (mod == 1 || mod == 6 || mod == 8 || (mod == 0 && n != 0)) {
                // 促音便: 語尾のイチ/ロク/ハチ/ジュウ/ヒャク を縮約してピキ
                QString numKana = convertNumberToKana(m.captured(1));
                if      (numKana.endsWith("イチ"))  { numKana.chop(2); rep = numKana + "イッピキ"; }
                else if (numKana.endsWith("ロク"))  { numKana.chop(2); rep = numKana + "ロッピキ"; }
                else if (numKana.endsWith("ハチ"))  { numKana.chop(2); rep = numKana + "ハッピキ"; }
                else if (numKana.endsWith("ジュウ")){ numKana.chop(3); rep = numKana + "ジュッピキ"; }
                else if (numKana.endsWith("ヒャク")){ numKana.chop(3); rep = numKana + "ヒャッピキ"; }
                else if (numKana.endsWith("ビャク")){ numKana.chop(3); rep = numKana + "ビャッピキ"; }
                else                                { rep = numKana + "ヒキ"; }  // フォールバック
            } else {
                rep = convertNumberToKana(m.captured(1)) + "ヒキ";
            }
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }
    // (\d+)本 → 促音便・濁音変化あり（1本=イッポン、3本=サンボン、6本=ロッポン、8本=ハッポン、10本=ジュッポン）
    {
        QRegularExpression re("(\\d+)本");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            int n = m.captured(1).toInt();
            QString rep;
            int mod = n % 10;
            if (mod == 3) {
                // 濁音: 3の位 → ボン (数字部分は変化なし)
                rep = convertNumberToKana(m.captured(1)) + "ボン";
            } else if (mod == 1 || mod == 6 || mod == 8 || (mod == 0 && n != 0)) {
                // 促音便: 語尾のイチ/ロク/ハチ/ジュウ/ヒャク を縮約してポン
                QString numKana = convertNumberToKana(m.captured(1));
                if      (numKana.endsWith("イチ"))  { numKana.chop(2); rep = numKana + "イッポン"; }
                else if (numKana.endsWith("ロク"))  { numKana.chop(2); rep = numKana + "ロッポン"; }
                else if (numKana.endsWith("ハチ"))  { numKana.chop(2); rep = numKana + "ハッポン"; }
                else if (numKana.endsWith("ジュウ")){ numKana.chop(3); rep = numKana + "ジュッポン"; }
                else if (numKana.endsWith("ヒャク")){ numKana.chop(3); rep = numKana + "ヒャッポン"; }
                else if (numKana.endsWith("ビャク")){ numKana.chop(3); rep = numKana + "ビャッポン"; }
                else                                { rep = numKana + "ホン"; }  // フォールバック
            } else {
                rep = convertNumberToKana(m.captured(1)) + "ホン";
            }
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }
    // (\d+)巻 → 促音便あり（1巻=イッカン、6巻=ロッカン、8巻=ハッカン、10巻=ジュッカン）
    {
        QRegularExpression re("(\\d+)巻");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            int n = m.captured(1).toInt();
            QString rep;
            if      (n == 1)  rep = "イッカン";
            else if (n == 6)  rep = "ロッカン";
            else if (n == 8)  rep = "ハッカン";
            else if (n == 10) rep = "ジュッカン";
            else              rep = convertNumberToKana(m.captured(1)) + "カン";
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }
    // 振り（刀剣等の助数詞）→ 1振り=ヒトフリ、2振り=フタフリ、それ以外は数字読み+フリ
    // （羽と同型で濁音化・促音便なし）。「振り」は2文字のため箇所と同様に先に
    // 漢数字の連続をアラビア数字化してから読み変換する。「一振り」はaddWord.csv
    // 複合語登録済みだが、事前カナ化で同じ読みになるため問題なし。
    {
        QRegularExpression reKanji(QStringLiteral(u"[一二三四五六七八九十百千]+(?=振り)"));
        QRegularExpressionMatchIterator kIt = reKanji.globalMatch(result);
        QList<QRegularExpressionMatch> kMatches;
        while (kIt.hasNext()) kMatches.append(kIt.next());
        for (int k = kMatches.size() - 1; k >= 0; --k) {
            const auto& m = kMatches[k];
            QString arabic = kanjiNumeralRunToArabic(m.captured(0));
            result.replace(m.capturedStart(), m.capturedLength(), arabic);
        }
    }
    {
        QRegularExpression re("(\\d+)振り");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            int n = m.captured(1).toInt();
            QString rep;
            if      (n == 1) rep = "ヒトフリ";
            else if (n == 2) rep = "フタフリ";
            else             rep = convertNumberToKana(m.captured(1)) + "フリ";
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }
    // (\d+)助数詞 → 数字読み＋助数詞読み（特殊変化なし汎用）
    // ★ 助数詞を追加する場合は josushiTable に追記する
    {
        static const struct { const char* kanji; const char* kana; } josushiTable[] = {
            // 匹は下の専用ブロック（促音便・濁音変化あり）で処理するためここには含めない
            { "尾",  "ビ"   },
            // 杯は専用ブロック（促音便・濁音変化あり）で処理するためここには含めない
            // 分（時間）は下の専用ブロック（促音便・半濁音変化あり）で処理するためここには含めない
            { "秒",  "ビョウ" },
            { "曲",  "キョク" },
            { "膳",  "ゼン" },
            { "枚",  "マイ" },
            // 歩は下の専用ブロック（促音便・半濁音変化あり）で処理するためここには含めない
            { "羽",  "ワ"   },
            { "冊",  "サツ" },
            // 本 は下の専用ブロックで処理するのでここには含めない
            { "着",  "チャク" },
            { "台",  "ダイ" },
            { "頭",  "トウ" },
            // 年生（〜年生）は「年」より先に処理する必要がある。「年」を先に処理すると
            // 数字+年だけがカナ化され「生」が独立した漢字トークンとして残り、
            // MeCab側で「生」の前トークンが細切れカナ（フィラー化した「ン」等）になって
            // 誤読（セイ→ナマ）を起こすため、丸ごとカナ化してこの問題を回避する
            { "年生", "ネンセイ" },
            { "年",  "ネン" },
            { "男",  "ナン" },  // 三男→サンナン、四男→ヨンナン
            { "女",  "ジョ" },  // 三女→サンジョ、四女→ヨンジョ
            { "割",  "ワリ" },  // 二割→ニワリ、三割→サンワリ
            // 数字＋回はMeCabへ渡す前に確定する。「二回のみ」が汚染語彙
            // 「回のみ（回し飲み/マワシノミ）」へ結合されるのを防ぐ。
            { "回",  "カイ" },
            // 話は事前カナ化すると「32話」→「サンジュウニワ」の再解析時に
            // 辞書内の別語「傘寿(サンジュ)」+「ウニ」と偶然衝突し誤分割する
            // （32のときのみ発生）。数字が独立トークンのままMeCab解析される
            // ため、MecabParserThreadのpendingNumber汎用フォールバック
            // （ヶ月等と同じ経路）に任せれば正しく読める。ここには含めない。
        };
        for (const auto& j : josushiTable) {
            QString kanji = QString::fromUtf8(j.kanji);
            QString kana  = QString::fromUtf8(j.kana);
            QRegularExpression re("(\\d+)" + QRegularExpression::escape(kanji));
            QRegularExpressionMatchIterator it = re.globalMatch(result);
            QList<QRegularExpressionMatch> matches;
            while (it.hasNext()) matches.append(it.next());
            for (int k = matches.size() - 1; k >= 0; --k) {
                auto& m = matches[k];
                QString rep = convertNumberToKana(m.captured(1)) + kana;
                result.replace(m.capturedStart(), m.capturedLength(), rep);
            }
        }
    }
    // (\d+)歩 → 促音便・半濁音変化あり（1歩=イッポ、3歩=サンポ、6歩=ロッポ、8歩=ハッポ、
    // 10歩=ジュッポ、100歩=ヒャッポ。2,4,5,7,9歩はホのまま、濁音化(ボ)はしない）
    {
        QRegularExpression re("(\\d+)歩");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            int n = m.captured(1).toInt();
            QString rep;
            int mod = n % 10;
            if (mod == 1 || mod == 6 || mod == 8 || (mod == 0 && n != 0)) {
                QString numKana = convertNumberToKana(m.captured(1));
                if      (numKana.endsWith("イチ"))  { numKana.chop(2); rep = numKana + "イッポ"; }
                else if (numKana.endsWith("ロク"))  { numKana.chop(2); rep = numKana + "ロッポ"; }
                else if (numKana.endsWith("ハチ"))  { numKana.chop(2); rep = numKana + "ハッポ"; }
                else if (numKana.endsWith("ジュウ")){ numKana.chop(3); rep = numKana + "ジュッポ"; }
                else if (numKana.endsWith("ヒャク")){ numKana.chop(3); rep = numKana + "ヒャッポ"; }
                else if (numKana.endsWith("ビャク")){ numKana.chop(3); rep = numKana + "ビャッポ"; }
                else                                { rep = numKana + "ホ"; }  // フォールバック
            } else if (mod == 3) {
                // サン等ン終わりの数詞 + ポ（サンポ）
                rep = convertNumberToKana(m.captured(1)) + "ポ";
            } else {
                rep = convertNumberToKana(m.captured(1)) + "ホ";
            }
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }
    // 数字＋箇所／ヶ所／ヵ所／か所／カ所 → 促音便あり
    // （1カ所=イッカショ、6カ所=ロッカショ、8カ所=ハッカショ、10カ所=ジュッカショ）。
    // 2文字の助数詞のため、上の「1文字漢数字＋助数詞」テーブルでは変換できない。
    // まず漢数字部分をアラビア数字に変換してから、表記揺れをまとめて読みへ変換する。
    {
        QRegularExpression reKanji(
            QStringLiteral(u"([一二三四五六七八九十百千]+)(箇所|ヶ所|ヵ所|か所|カ所)"));
        QRegularExpressionMatchIterator it = reKanji.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            const auto& m = matches[k];
            QString arabic = kanjiNumeralRunToArabic(m.captured(1));
            result.replace(m.capturedStart(), m.capturedLength(), arabic + m.captured(2));
        }
    }
    {
        QRegularExpression re(QStringLiteral(u"(\\d+)(?:箇所|ヶ所|ヵ所|か所|カ所)"));
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            int n = m.captured(1).toInt();
            QString rep;
            int mod = n % 10;
            if (mod == 1 || mod == 6 || mod == 8 || (mod == 0 && n != 0)) {
                QString numKana = convertNumberToKana(m.captured(1));
                if      (numKana.endsWith("イチ"))  { numKana.chop(2); rep = numKana + "イッカショ"; }
                else if (numKana.endsWith("ロク"))  { numKana.chop(2); rep = numKana + "ロッカショ"; }
                else if (numKana.endsWith("ハチ"))  { numKana.chop(2); rep = numKana + "ハッカショ"; }
                else if (numKana.endsWith("ジュウ") || numKana.endsWith("ジュー")){ numKana.chop(3); rep = numKana + "ジュッカショ"; }
                else if (numKana.endsWith("ヒャク")){ numKana.chop(3); rep = numKana + "ヒャッカショ"; }
                else if (numKana.endsWith("ビャク")){ numKana.chop(3); rep = numKana + "ビャッカショ"; }
                else                                { rep = numKana + "カショ"; }  // フォールバック
            } else {
                rep = convertNumberToKana(m.captured(1)) + "カショ";
            }
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }
    // (\d+)角形 → 促音便あり（1角形=イッカッケイ、6角形=ロッカッケイ、8角形=ハッカッケイ、
    // 10角形=ジュッカッケイ。4角形のみ「シ」を用いる＝シカッケイ、ヨンカッケイにはしない）。
    // 「角形」は2文字の助数詞のため、箇所と同様に先に漢数字の連続を直接アラビア数字に
    // 変換してから促音便処理にかける。個別のn角形をNoun/Neologd等に複合語登録する
    // 従来方式（5,7,8角形のみ個別登録済み・6,9,10角形等は未登録で角+形に誤分割）に
    // 代わり、汎用助数詞として一括対応する。
    {
        QRegularExpression reKanji(QStringLiteral(u"[一二三四五六七八九十百千]+角形"));
        QRegularExpressionMatchIterator it = reKanji.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            const auto& m = matches[k];
            QString numPart = m.captured(0);
            numPart.chop(2);  // 末尾の「角形」を除去
            QString arabic = kanjiNumeralRunToArabic(numPart);
            result.replace(m.capturedStart(), m.capturedLength(), arabic + "角形");
        }
    }
    {
        QRegularExpression re("(\\d+)角形");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            int n = m.captured(1).toInt();
            QString rep;
            if (n == 4) {
                rep = "シカッケイ";
            } else {
                int mod = n % 10;
                if (mod == 1 || mod == 6 || mod == 8 || (mod == 0 && n != 0)) {
                    QString numKana = convertNumberToKana(m.captured(1));
                    if      (numKana.endsWith("イチ"))  { numKana.chop(2); rep = numKana + "イッカッケイ"; }
                    else if (numKana.endsWith("ロク"))  { numKana.chop(2); rep = numKana + "ロッカッケイ"; }
                    else if (numKana.endsWith("ハチ"))  { numKana.chop(2); rep = numKana + "ハッカッケイ"; }
                    else if (numKana.endsWith("ジュウ") || numKana.endsWith("ジュー")){ numKana.chop(3); rep = numKana + "ジュッカッケイ"; }
                    else if (numKana.endsWith("ヒャク")){ numKana.chop(3); rep = numKana + "ヒャッカッケイ"; }
                    else if (numKana.endsWith("ビャク")){ numKana.chop(3); rep = numKana + "ビャッカッケイ"; }
                    else                                { rep = numKana + "カッケイ"; }  // フォールバック
                } else {
                    rep = convertNumberToKana(m.captured(1)) + "カッケイ";
                }
            }
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }
    // (\d+)分 → 時間の分。促音便・半濁音変化あり
    // （1分=イップン、3分=サンプン、4分=ヨンプン、6分=ロップン、8分=ハップン、10分=ジュップン。
    //   2,5,7,9分はフンのまま、半濁音化(プ)はしない）
    // ※ 分丈（仕立て用語）は上の「1文字漢数字+助数詞」変換の時点で既に除外済みのため、
    //   ここに渡ってくる「(\d+)分」は常に時間の分として扱ってよい。
    {
        QRegularExpression re("(\\d+)分");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            int n = m.captured(1).toInt();
            QString rep;
            int mod = n % 10;
            if (mod == 1 || mod == 6 || mod == 8 || (mod == 0 && n != 0)) {
                QString numKana = convertNumberToKana(m.captured(1));
                if      (numKana.endsWith("イチ"))  { numKana.chop(2); rep = numKana + "イップン"; }
                else if (numKana.endsWith("ロク"))  { numKana.chop(2); rep = numKana + "ロップン"; }
                else if (numKana.endsWith("ハチ"))  { numKana.chop(2); rep = numKana + "ハップン"; }
                else if (numKana.endsWith("ジュウ") || numKana.endsWith("ジュー")){ numKana.chop(3); rep = numKana + "ジュップン"; }
                else if (numKana.endsWith("ヒャク")){ numKana.chop(3); rep = numKana + "ヒャップン"; }
                else if (numKana.endsWith("ビャク")){ numKana.chop(3); rep = numKana + "ビャップン"; }
                else                                { rep = numKana + "フン"; }  // フォールバック
            } else if (mod == 3 || mod == 4) {
                // サン/ヨン等ン終わりの数詞 + プン
                rep = convertNumberToKana(m.captured(1)) + "プン";
            } else {
                rep = convertNumberToKana(m.captured(1)) + "フン";
            }
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }
    // (\d+)歳
    {
        QRegularExpression re("(\\d+)\\s*歳");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            result.replace(m.capturedStart(), m.capturedLength(), saiToKana(m.captured(1).toInt()));
        }
    }
    // (\d+)日 単独
    {
        QRegularExpression re("(\\d+)\\s*日");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            int n = m.captured(1).toInt();
            // 月指定のない単独「1日」は期間(いちにち)の意味が普通のため、
            // 日付読み(ツイタチ)ではなくイチニチにする（月+日パターンは既に上で処理済み）
            QString rep = (n == 1) ? "イチニチ" : dayToKana(n);
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }

    // (\d+)時 → 時刻の不規則読み（4時=ヨジ、7時=シチジ、9時=クジ 等）
    {
        QRegularExpression re("(\\d+)\\s*時");
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            result.replace(m.capturedStart(), m.capturedLength(), hourToKana(m.captured(1).toInt()));
        }
    }

    // 原文が最初からカタカナで数字を書いているケース（例:「キュー時」）にも
    // 時刻の不規則読みを適用する。上の(\d+)時は半角数字専用で、原文がすでに
    // 「キュー」等のカナ表記の場合は数字として検出されずスルーしてしまうため、
    // ヨン/ナナ/キューが直前に単独で現れ、直後が「時」の場合だけ不規則読みに
    // 差し替える（他の数字は元のカナ表記のままで正しい読みになるため対象外）。
    // 直前が仮名（ひらがな/カタカナ）のときは「コンビニ時々」のような無関係な
    // 語の一部を誤って書き換えないよう除外する。
    {
        QRegularExpression re(QStringLiteral("(?<![\\x{3041}-\\x{30FF}\\x{31F0}-\\x{31FF}])(ヨン|ナナ|キュー)時"));
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            QString cap = m.captured(1);
            QString rep = (cap == QStringLiteral("ヨン")) ? QStringLiteral("ヨジ")
                        : (cap == QStringLiteral("ナナ")) ? QStringLiteral("シチジ")
                        : QStringLiteral("クジ");
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }

    // 原文が最初からカタカナで数字を書いているケース（例:「イチフン」「ロクフン」）にも
    // 分の促音便・半濁音化を適用する。上の(\d+)分は半角数字専用で、既にカナ表記の
    // 場合はスルーしてしまうため、促音便・半濁音化が必要な イチ/ロク/ハチ/ジュウ と、
    // 撥音便のプン化が必要な サン/ヨン のケースだけ差し替える（ニ/ゴ/ナナ/キューは
    // 元のカナ表記のままで正しい読みになるため対象外）。
    {
        QRegularExpression re(QStringLiteral("(?<![\\x{3041}-\\x{30FF}\\x{31F0}-\\x{31FF}])(イチ|ロク|ハチ|ジュウ|ジュー|サン|ヨン)フン"));
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            QString cap = m.captured(1);
            QString rep;
            if      (cap == QStringLiteral("イチ"))  rep = QStringLiteral("イップン");
            else if (cap == QStringLiteral("ロク"))  rep = QStringLiteral("ロップン");
            else if (cap == QStringLiteral("ハチ"))  rep = QStringLiteral("ハップン");
            else if (cap == QStringLiteral("ジュウ") || cap == QStringLiteral("ジュー")) rep = QStringLiteral("ジュップン");
            else /* サン/ヨン */                     rep = cap + QStringLiteral("プン");
            result.replace(m.capturedStart(), m.capturedLength(), rep);
        }
    }

    // (\d+)／(\d+) -> bunbo-bun-no-bunshi (e.g. 1/2 -> ichi-bun-no-ni)
    // Must run before the catch-all number conversion below
    {
        QRegularExpression re(QStringLiteral("(\\d+)\\s*\uff0f\\s*(\\d+)"));
        QRegularExpressionMatchIterator it = re.globalMatch(result);
        QList<QRegularExpressionMatch> matches;
        while (it.hasNext()) matches.append(it.next());
        for (int k = matches.size() - 1; k >= 0; --k) {
            auto& m = matches[k];
            QString bunshi = convertNumberToKana(m.captured(1));  // 分子（左）
            QString bunbo  = convertNumberToKana(m.captured(2));  // 分母（右）
            // 読み順: 分母 + ブンノ + 分子（例: 1／2 → ニブンノイチ）
            result.replace(m.capturedStart(), m.capturedLength(),
                           bunbo + QStringLiteral("\u30d6\u30f3\u30ce") + bunshi);
        }
    }

    // --- 残った数字列を通常変換 ---
    // ただし直後が「話」「軒」の場合は変換しない。「32話」等を事前カナ化すると
    // 「サンジュウニワ」のように再解析時に辞書内の無関係語（傘寿+ウニ等）と
    // 偶然衝突して誤分割する不具合があり、josushiTableから「話」を除外した
    // のと同じ理由でここでも除外が必要（数字が独立トークンのままMeCab解析
    // されるようにし、MecabParserThreadのpendingNumber汎用フォールバックに委ねる）。
    // 「軒」も同様の実例あり：「２軒」の「２」が先にカナ「ニ」へ変換されると、
    // naist-jdicの無関係な単独「ニ」（フィラー,posid=1）と衝突し、直前トークンPOSが
    // 数詞(48)ではなくフィラー(1)になってContextReadingDbの文脈判定（軒→ケン、
    // 直前POS=48判定）が破綻する不具合があったため除外した。
    QRegularExpression numberRegex("\\d++(?!話|軒)");  // 所有格量指定子（backtrackで部分マッチしないように）
    // result が既にカナ置換済みなので result 上でマッチ
    QRegularExpressionMatchIterator i = numberRegex.globalMatch(result);
    QList<QRegularExpressionMatch> numMatches;
    while (i.hasNext()) numMatches.append(i.next());
    for (int k = numMatches.size() - 1; k >= 0; --k) {
        auto& m = numMatches[k];
        result.replace(m.capturedStart(), m.capturedLength(), convertNumberToKana(m.captured()));
    }

    return result;
}
