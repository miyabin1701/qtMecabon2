// ContextReadingDb.h
#pragma once

#include <QString>
#include <QVector>
#include <QHash>
#include <QSqlDatabase>
#include <QSqlQuery>

// context_links の1エントリ
struct ContextLink {
    // -LINK_MAX .. +LINK_MAX (0=対象トークン自身の品詞と照合)
    // ANY_FORWARD/ANY_BACKWARD を指定すると、特定の1トークン位置ではなく
    // 前後±LINK_MAX範囲内のどこかにヒットすればよい（位置非依存マッチ）。
    // 例：「金」の直後どこかに「買っ/払っ」等の支払い語が出てきたらカネ、
    //     のように具体的な出現位置が文によってブレるケースに使う。
    int     position = 0;
    QString pos;             // 品詞ID文字列 (空=任意)
    QString surface;         // surface (空=任意)

    // 一致時のスコア加点をデフォルト(surface一致+4/pos一致+2)から上書きする。
    // 負の値を指定すると「この文脈が来たらこの候補を減点する」ペナルティリンクとして使える
    // （2026-08-08追加。特定の誤爆パターンをピンポイントで抑制する用途。既存リンクは
    // hasWeight=false のままデフォルト挙動を維持するため後方互換）。
    bool    hasWeight = false;
    int     weight    = 0;
};

// context_readings の1エントリ（リンク付き）
struct ContextReading {
    qint64           id         = 0;
    QString          surface;
    QString          reading;
    int              confidence = 1;
    QVector<ContextLink> links;
};

// 検索クエリ用トークン文脈
struct ContextQuery {
    QString surface;
    QString pos;                        // 対象トークンの品詞ID
    QString originalReading;            // DB補正前のMeCab読み
    QVector<QString> prevPos;           // [0]=直前, [1]=2個前, ...
    QVector<QString> nextPos;           // [0]=直後, [1]=2個先, ...
    QVector<QString> prevSurface;       // [0]=直前surface, ...
    QVector<QString> nextSurface;       // [0]=直後surface, ...
};

class ContextReadingDb {
public:
    static constexpr int LINK_MAX = 15;  // ±15まで（元は±3。遠く離れたキーワードまで届かせるため拡張）

    // position の特殊値：前後±LINK_MAX範囲内のどこかにヒットすればよい（位置非依存マッチ）
    static constexpr int ANY_FORWARD  = 1000;
    static constexpr int ANY_BACKWARD = -1000;

    explicit ContextReadingDb(const QString& dbPath);
    ~ContextReadingDb();

    bool isOpen() const;
    bool createTables();

    // 登録（surface+reading+links でユニーク）
    // 既存エントリがあれば confidence を +1
    bool insertOrUpdate(const ContextReading& entry);

    // 段階的マッチ検索
    // 一致リンク数が最大の候補を採用。同点または全候補0点でMeCab元読みと一致する
    // 候補がある場合は空文字列を返し、DBで無理に上書きしない。元読みが候補に無い
    // 既存の意図的なデフォルト補正は従来のconfidence/登録順で選ぶ。
    // 戻り値: ヒットした reading (空文字列=ミス)
    // decided=true は、戻り値が空でも文脈条件が元のMeCab読みを支持したことを表す。
    // 呼び出し側はその場合、後段DBで読みを上書きしてはいけない。
    QString lookup(const ContextQuery& query, bool* decided = nullptr);

    QVector<ContextReading> getAll();
    bool remove(qint64 id);

private:
    bool open();
    void migrateSchema();
    // context_readings/context_links を丸ごとオンメモリ化する（surface→候補一覧）。
    // DB実体は数百行・100KB程度と小さく、lookup()は毎トークン呼ばれるホットパスなので、
    // 起動時に1回だけロードしてSQL発行自体を無くす（HDDアクセス削減目的、2026-08-17）。
    void loadCache();

    QSqlDatabase db_;
    QString dbPath_;
    QString connectionName_;
    bool opened_ = false;

    QHash<QString, QVector<ContextReading>> cache_;
    bool cacheLoaded_ = false;
};
