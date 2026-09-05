#pragma once
#include <QThread>
#include <QTextStream>
#include <QFile>
#include <QLockFile>
#include <QHash>
#include <QMap>
#include <atomic>
#include "AiAnalysisEntry.h"
#include "IRubyProvider.h"
#include "JMdictDb.h"
#include "ConfirmRequestDb.h"


extern QHash<QString, short> wordCounters;
int dictionaryContains(const QString& surface, QString& yomistr,
                       QStringList* examples = nullptr,
                       QMap<QString, QStringList>* examplesPerReading = nullptr);
const int katakanaThreshold2 = 2;  // 2文字のときの閾値（慎重）
const int katakanaThreshold3 = 1;  // 3文字以上のときの閾値（即出力でよい）


// =======================================
// 解析結果の1トークン分を保持する構造体
// =======================================
struct Token {
	QString surface;			// 表層形（原文）
	QString reading;			// 読み（カタカナ）
	unsigned short mecabPosid;  // 品詞
	bool isUnknown;				// 未知語フラグ（MeCab辞書に未登録ならtrue）

    Token()
        : isUnknown(false) {}
};


// =======================================
// 1文単位のコーパス構造体
// =======================================
struct CorpusEntry {
    QString originalSentence;    // 元の文
    QVector<Token> mecabTokens;  // MeCab解析結果
    QVector<Token> jumanTokens;  // Juman++解析結果
    QString mecabReading;        // MeCabの全文読み（VoiceVox寄せ済み）
    QString jumanReading;        // Juman++の全文読み（VoiceVox寄せ済み）
    bool hasUnregisteredWord;    // 未登録語が含まれるか
    int lineNumber;              // 元テキストでの行番号（GUI表示用）

    CorpusEntry()
        : hasUnregisteredWord(false),
          lineNumber(-1) {}
};


class AnalysisThread : public QThread {
    Q_OBJECT
public:
    explicit AnalysisThread(QObject* parent = nullptr);
	~AnalysisThread();
    void stop();

protected:
    void run() override;

private:
	void writeUnknownKanaEntry(const AiAnalysisEntry& entry);
	void logKanaMismatch(const AiAnalysisEntry& entry);
	void loadKnownWordsIfNecessary(const QString& filepath);
	void writeDictLine(const QString& csvLine);  // ai_output_dict.csv へプロセス間排他制御付きで1行追記

    std::atomic_bool running;
    QFile dictFile;
    QTextStream dictOut;
    QLockFile dictLock_;  // ai_output_dict.csv への複数プロセス間書き込み排他制御

private:
    IRubyProvider* rubyProvider_ = nullptr;  // ポインタで宣言（純粋仮想基底）
    JMdictDb jmdict_;
    ConfirmRequestDb confirmDb_;

};
