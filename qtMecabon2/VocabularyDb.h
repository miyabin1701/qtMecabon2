#pragma once

#include <QString>
#include <QVector>
#include <QSqlDatabase>
#include <QSqlQuery>
#include "VocabDb.H"

// --- Vocabulary構造体 ---
struct Vocabulary {
    QString surface;      // 表層形
    QString reading;      // 読み（VoiceVox寄り）
    QString okurigana;    // 送り仮名
    QString pos;          // 品詞ID (mecabPosid 数値文字列)
    QString prev_pos;     // 前トークンの品詞
    QString next_pos;     // 後トークンの品詞
    bool    jumanUnknown = false;  // Juman++未知語フラグ（将来のJuman++辞書ビルド用）

    Vocabulary() = default;

    Vocabulary(const QString& surface,
               const QString& reading,
               const QString& okurigana,
               const QString& pos,
               const QString& prev_pos,
               const QString& next_pos = QString())
        : surface(surface),
          reading(reading),
          okurigana(okurigana),
          pos(pos),
          prev_pos(prev_pos),
          next_pos(next_pos) {}
};

// --- VocabularyDbクラス ---
class VocabularyDb {
public:
    explicit VocabularyDb(const QString& dbPath);
    ~VocabularyDb();

    bool isOpen() const;
    bool createTable();

    // 登録: (surface, okurigana, reading, pos, prev_pos, next_pos) でユニーク
    bool insertOrReplace(const Vocabulary& entry);

    // updated_at のみ更新（新行を作らない）。lookupReading でヒットした行の使用実績記録用
    bool touchEntry(const Vocabulary& entry);

    // 優先度スコアリング検索:
    //   pos一致(+4) + prev_pos一致(+2) + next_pos一致(+1) の高い順、同点はupdated_at降順
    bool lookupReading(Vocabulary& resultOut, const Vocabulary& query);

    QVector<Vocabulary> getAll();

    // Juman++未知語フラグが立っているエントリを返す（将来のJuman++辞書ビルド用エクスポート）
    QVector<Vocabulary> getJumanUnknownEntries();

    // AnalysisThread から呼ばれる
    bool exists(const QString& surface, const QString& reading,
                const QString& prevPos, const QString& nextPos = QString());
    bool insertEntry(const VocabEntry& entry, unsigned short mecabPos,
                     unsigned short prevPos, unsigned short nextPos = 0);

private:
    bool open();
    void migrateSchema();

    QSqlDatabase db_;
    QString dbPath_;
    QString connectionName_;
    bool opened_ = false;
};
