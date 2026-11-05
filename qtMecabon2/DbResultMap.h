// DbResultMap.h
#pragma once
#include <QHash>
#include <QMutex>
#include <QSet>
#include <QString>
#include <cstdint>

// DbLookupThread → FastTextThread 間の読み補正結果共有マップ
// key = (uint64_t)chunkId << 16 | (uint16_t)tokenIndex
// value = カタカナ読み（DB ヒット時のみ登録）
class DbResultMap {
public:
    void insert(uint32_t chunkId, int tokenIndex, const QString& reading) {
        QMutexLocker lk(&mutex_);
        map_.insert((uint64_t(chunkId) << 16) | uint16_t(tokenIndex), reading);
    }

    // 空文字列 = ミス（登録なし）
    QString lookup(uint32_t chunkId, int tokenIndex) const {
        QMutexLocker lk(&mutex_);
        return map_.value((uint64_t(chunkId) << 16) | uint16_t(tokenIndex));
    }

    // FastTextThread がチャンク処理完了後に呼ぶ
    void removeChunk(uint32_t chunkId) {
        QMutexLocker lk(&mutex_);
        const uint64_t mask = uint64_t(0xFFFF);
        const uint64_t base = uint64_t(chunkId) << 16;
        for (auto it = map_.begin(); it != map_.end(); ) {
            if ((it.key() & ~mask) == base)
                it = map_.erase(it);
            else
                ++it;
        }
        doneChunks_.remove(chunkId);
    }

    // DbLookupThread がこのチャンクの全トークン検索を終えたら呼ぶ（FastTextThread の待ち合わせ用）。
    // openjtalkQueue/dbLookupQueue は並行パイプラインで同期を取らないため、DbLookupThread側の
    // 検索（BACKGROUND優先度・SQLite小クエリ多発で低速）がFastTextThread側の消費に間に合わず
    // 補正結果が握り潰される非同期レースがあった（例: 何日→なんにち のContextReadingDb補正欠落）。
    void markChunkDone(uint32_t chunkId) {
        QMutexLocker lk(&mutex_);
        doneChunks_.insert(chunkId);
    }

    bool isChunkDone(uint32_t chunkId) const {
        QMutexLocker lk(&mutex_);
        return doneChunks_.contains(chunkId);
    }

    // Stop後の新規再生へ前セッションのDB補正結果を持ち越さない。
    void clear() {
        QMutexLocker lk(&mutex_);
        map_.clear();
        doneChunks_.clear();
    }

private:
    mutable QMutex mutex_;
    QHash<uint64_t, QString> map_;
    QSet<uint32_t> doneChunks_;
};

// グローバルシングルトン（Globals.cpp で定義）
extern DbResultMap g_dbResultMap;
