#pragma once
#pragma once

#include <QString>

class KanaConverter {
public:
    // MeCab feature 文字列からカナ／原形を抽出
    static QString extractKanaFromFeature(const QString& feature);
    static QString extractBaseFormFromFeature(const QString& feature);

    // 数字列を読み仮名に変換
    static QString convertNumberToKana(const QString& number);
	static QString convertNumberWithUnit(const QString& input);
	static QString convertTextSegment(const QString& input);

	// JIS2004追加漢字の置換を行う　下記１０文字
	// 叱叱　屏屏　并并　倶俱　剥剝　呑吞　嘘噓　妍姸　痩瘦　繋繫
	static void xchgJIS2004(QString* pline);
	// ひらがな範囲（U+3041〜U+3096）をカタカナにシフト（U+30A1〜U+30F6）
	static QString hiraganaToKatakana(const QString& input);


	static QString normalizeAlphabetAndNumber(const QString& input);
	static QString convertNumericText(const QString& originalText);
	// 漢数字の連続（例："千九百四十"）を半角数字文字列（"1940"）に変換
	static QString kanjiNumeralRunToArabic(const QString& run);
	// 半角・全角英字（大小）→ 全角英小文字に統一（MeCab eng2kana辞書用）
	static QString alphaToFullWidthLower(const QString& input);

	// 日付・年齢助数詞の特殊読み（MecabParserThread からも使用）
	static QString dayToKana(int day);
	static QString monthToKana(int month);
	static QString saiToKana(int age);
	static QString hourToKana(int hour);

};
