#ifndef SHAREDQUEUE_H
#define SHAREDQUEUE_H

#include "PlayState.h"
#include <QQueue>
#include <QMutex>
#include <QWaitCondition>
#include <QDebug>

// スレッドセーフな固定長キュー（最大4件）

template <typename T>
class SharedQueue {
public:
    explicit SharedQueue(int maxSize = 4)  // ← デフォルト最大サイズ4
        : maxSize_(maxSize)
    {}

    void push(const T& item) {
        QMutexLocker locker(&mutex);
        if (queue.size() >= maxSize_) {
            dropCount_++;
            if (dropCount_ % 10 == 1)  // 連続ドロップは10件に1件だけログ
                qWarning() << "[SharedQueue] drop! size=" << maxSize_ << "drops=" << dropCount_;
            return;
        }
        dropCount_ = 0;
        queue.enqueue(item);
        cond.wakeOne();
    }

    // 待機せずに追加する。リアルタイム処理から低優先度キューへ渡す場合に使う。
    bool tryPush(const T& item) {
        QMutexLocker locker(&mutex);
        if (queue.size() >= maxSize_)
            return false;
        dropCount_ = 0;
        queue.enqueue(item);
        cond.wakeOne();
        return true;
    }

    // 満杯なら Stop/PreStop になるまで待機してから push（ドロップしない）
    // 戻り値: true=積んだ, false=Stop検出で中断
    bool pushWait(const T& item) {
        while (true) {
            {
                QMutexLocker locker(&mutex);
                if (queue.size() < maxSize_) {
                    dropCount_ = 0;
                    queue.enqueue(item);
                    cond.wakeOne();
                    return true;
                }
            }
            auto s = PlayStateManager::instance().getPlayState();
            if (s == PlayState::Stop || s == PlayState::PreStop)
                return false;
            QThread::msleep(10);
        }
    }

    bool tryPop(T& out, int timeoutMs = 100) {
        QMutexLocker locker(&mutex);
        if (queue.isEmpty()) {
            if (!cond.wait(&mutex, timeoutMs)) {
                return false;
            }
        }
        if (queue.isEmpty()) return false;
        out = queue.dequeue();
        return true;
    }
#if 0
    T waitAndPop() {
        QMutexLocker locker(&mutex);
        while (queue.isEmpty())
            cond.wait(&mutex);
        return queue.dequeue();
    }
#else
	T waitAndPop() {
		QMutexLocker locker(&mutex);
		while (queue.isEmpty()) {
			// 最大500ms待つ（または任意の待機時間）
			cond.wait(&mutex, 500);

			auto currentState = PlayStateManager::instance().getPlayState();
			if (currentState == PlayState::Stop || currentState == PlayState::PreStop) {
				return T();  // デフォルト値で返す or 特別扱い
			}
		}
		return queue.dequeue();
	}
#endif
    bool empty() const {
        QMutexLocker locker(&mutex);
        return queue.isEmpty();
    }

    bool full() const {
        QMutexLocker locker(&mutex);
        return queue.size() >= maxSize_;
    }

	void clear() {
        QMutexLocker locker(&mutex);
		queue.clear();
	}

    int size() const {
        QMutexLocker locker(&mutex);
        return queue.size();
    }

    int capacity() const {
        return maxSize_;
    }

    // 非ブロッキングな取り出し
    bool tryDequeue(T& result) {
        QMutexLocker locker(&mutex);
        if (queue.isEmpty())
            return false;
        result = queue.dequeue();
        return true;
    }

	QStringList fetchAll() {
		QMutexLocker locker(&mutex);
		QStringList result;
		for (const auto& item : queue) {
			result.append(item);
		}
		queue.clear();  // 中身をクリア
		return result;
	}

private:
    QQueue<T> queue;
    int maxSize_;
    mutable QMutex mutex;
    QWaitCondition cond;
    int dropCount_ = 0;
};

#endif // SHAREDQUEUE_H
