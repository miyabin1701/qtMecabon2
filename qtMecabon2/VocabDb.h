
// VocabDb.h
#pragma once
#include <QtSql>
#include <QString>
#include <QVector>
#include <QPair>

struct UnconfirmedLine {
    int id;
    QString filePath;
    int lineNumber;
    QString originalText;
    QJsonObject readings;  // キーがエンジン名、値が読み
    bool isCorpusOutput;
};


struct VocabEntry {
    QString kanji;
    QString reading;
    QString source;
    QStringList splitInfo;
    int refCount;           // 追加
    QDateTime lastUsedAt;   // 追加
};

class VocabDb {
public:
    VocabDb(const QString &dbPath);
    ~VocabDb();

    bool open();
    void close();
    bool initTables();

    // 未確定行登録（読み補正後に VoiceVox 読みをセット）
    bool insertUnconfirmedLine(const QString &filePath, int lineNumber,
                                        const QString &originalText,
                                        const QString &mecabReading,
                                        const QString &jyumanReading,
                                        const QString &voicevoxReading,
                                        const QString &claudeReading = QString());  // 追加

    // FIFO 取得
	QVector<UnconfirmedLine> fetchUnconfirmedLines(int maxCount, int offset = 0);

    // コーパス出力済みに更新
    bool markAsCorpusOutput(int id);

    // 任意削除
    bool deleteLine(int id);
//    QStringList searchVocabulary(const QString& keyword) const;
    // 既存呼び出し互換（kanji のみ返す）
    QStringList searchVocabulary(const QString& keyword) const;

    // 詳細を取りたいとき用
    QList<VocabEntry> searchEntries(const QString& keyword, int limit = 200) const;

    // 完全一致1件だけ欲しいとき
    bool getEntryExact(const QString& kanji, VocabEntry& out) const;


    // 既存
    bool registerReading(const QString& kanji,
                         const QString& reading,
                         const QString& source = "manual",
                         const QStringList& splitInfo = {}) const;

    // 追加: MeCab/Juman++ が一致したら登録（mixed）
    bool registerIfAgreement(const QString& kanji,
                             const QString& mecabReading,
                             const QString& jumanReading,
                             const QStringList& splitInfo = {}) const;

    // 追加: 手動で修正（常に上書き可能）
    bool updateReading(const QString& kanji,
                       const QString& newReading,
                       const QString& source = "manual",
                       const QStringList& splitInfo = {}) const;

    // 参考: 完全一致取得
//    bool getEntryExact(const QString& kanji, VocabEntry& out) const;

public:
 #if 1
bool registerIfNotExists(
	const VocabEntry &entry,
	const unsigned short &mecabPos,
	const unsigned short &prevPos,
	const int linenumber,
	const QString &prevReading = QString(),
	const QString &example = QString());
 #else
 bool registerIfNotExists(
        const VocabEntry &entry,
        const unsigned short &pos,
        const QString &example = QString(),
        const QString &prevKana = QString()
    );
#endif

#if 1
	bool registerFromUnconfirmed(
		const UnconfirmedLine &line,
		const unsigned short &mecabPos,
		const unsigned short &prevPos,
		const QString &prevReading,
		const QString &example );
#else
	bool registerFromUnconfirmed(
        const UnconfirmedLine &line,
        const QString &pos,
        const QString &example,
        const QString &prevKana
    );
#endif


private:
    QSqlDatabase db_;
    QString dbPath_;
    QStringList vocabulary_; // 登録語彙リスト（例）

	static QString toJsonArray(const QStringList& list);
    static QStringList parseSplitInfo(const QString& raw);
};

#if 0
#pragma once
#include <QString>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QVariant>
#include <QDateTime>
#include <QVector>

struct VocabEntry {
    qint64 id;
    QString originalText;
    QString kanaText;
    QString fileName;
    int lineNumber;
    int startCol;
    int charCount;
    QString source;
    qint64 timestamp;
};

class VocabDb {
public:
    VocabDb(const QString& dbPath);
    ~VocabDb();

    bool open();
    void close();

    bool initDb();

    // 登録（未登録行だけ）
    bool addEntry(const VocabEntry& entry);

    // FIFOで取得（古い順）
    QVector<VocabEntry> getOldestEntries(int maxCount);

    // 最大件数を超えたら削除
    bool trimOldest(int maxCount);

    // IDやタイムスタンプで取得
    QVector<VocabEntry> getEntriesByPosition(const QString& fileName, int lineNumber);

private:
    QSqlDatabase db_;
    QString dbPath_;
};


/*
#pragma once
#include <QtSql>
#include <QString>
#include <QVariant>
#include <QJsonDocument>
#include <QJsonArray>
#include <QDebug>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QFile>

struct VocabEntry {
    QString kanji;            // 漢字交じり語彙
    QString reading;          // 補正済み読み（VoiceVox読みなど）
    QString source;           // "mecab" / "jumanpp" / "mixed"
    QStringList splitInfo;    // 形態素区切り
};


class VocabDb {
public:
    explicit VocabDb(const QString &dbPath);

    // DB初期化
    bool initialize();

    // DBアクセス用
    QSqlDatabase& database();

    // 新規登録（既存はスキップ）
    bool addVocabIfNotExists(const QString &source,
                             const QString &reading,
                             const QString &origin);

private:
    QString m_dbPath;
    QSqlDatabase m_db;

    // テーブル作成
    bool createTables();
};
*/
#endif

