#pragma once

#include "Globals.h"
#include "PlayState.h"

#include <QDateTime>
#include <QDebug>
#include <QString>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

// VOICEVOX CoreのAPIは同期呼び出しであり、呼び出し自体が戻らない間はTTSスレッドから
// ログを出せない。エントリ処理中だけ監視スレッドを1本立て、10秒ごとに現在の処理段階を
// 記録する。正常時（10秒未満）はログを出さない。
class TtsStallTrace {
public:
    TtsStallTrace(int lineNumber, int textLength, int segmentCount,
                  const QString& eventName = QStringLiteral("TtsStall"))
        : state_(std::make_shared<State>())
    {
        state_->lineNumber = lineNumber;
        state_->textLength = textLength;
        state_->segmentCount = segmentCount;
        state_->eventName = eventName;
        state_->startedAt = QDateTime::currentDateTime();
        state_->stage = QStringLiteral("entry-start");

        const auto state = state_;
        watchdog_ = std::thread([state]() {
            std::unique_lock<std::mutex> lock(state->mutex);
            while (!state->finished) {
                if (state->cv.wait_for(lock, std::chrono::seconds(10),
                                       [&state]() { return state->finished; }))
                    break;

                // 長時間Pause中にplaybackQueueが満杯になるのは正常。Pause時間を
                // 停滞時間へ加算せず、再開後に同じ段階で10秒以上止まった場合だけ記録する。
                if (PlayStateManager::instance().getPlayState() != PlayState::Play) {
                    state->elapsedMs = 0;
                    state->startedAt = QDateTime::currentDateTime();
                    continue;
                }

                state->elapsedMs += 10000;
                const QString stage = state->stage;
                const QString detail = state->detail;
                const int segmentIndex = state->segmentIndex;
                const int attempt = state->attempt;
                const int lineNumber = state->lineNumber;
                const int textLength = state->textLength;
                const int segmentCount = state->segmentCount;
                const QString eventName = state->eventName;
                const QDateTime startedAt = state->startedAt;
                const qint64 elapsedMs = state->elapsedMs;
                lock.unlock();

                const QString event = QString(
                    "[%1] still-running start=%2 elapsed=%3ms stage=%4 "
                    "line=%5 textLen=%6 segment=%7/%8 attempt=%9 detail=%10 "
                    "queues preVV=%11 fast=%12 tts=%13 playback=%14 state=%15 flags=0x%16")
                    .arg(eventName).arg(startedAt.toString(Qt::ISODateWithMs))
                    .arg(elapsedMs).arg(stage).arg(lineNumber).arg(textLength)
                    .arg(segmentIndex).arg(segmentCount).arg(attempt).arg(detail.left(80))
                    .arg(openjtalkQueue.size()).arg(fastTextQueue.size())
                    .arg(ttsQueue.size()).arg(playbackQueue.size())
                    .arg(static_cast<int>(PlayStateManager::instance().getPlayState()))
                    .arg(runFlags.load(), 0, 16);
                qWarning().noquote() << event;
                logQueue.push(event);

                lock.lock();
            }
        });
        current_ = this;
    }

    ~TtsStallTrace()
    {
        current_ = nullptr;
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            state_->finished = true;
        }
        state_->cv.notify_all();
        if (watchdog_.joinable())
            watchdog_.join();
    }

    TtsStallTrace(const TtsStallTrace&) = delete;
    TtsStallTrace& operator=(const TtsStallTrace&) = delete;

    void setSegment(int index, int attempt, const QString& detail)
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->segmentIndex = index;
        state_->attempt = attempt;
        state_->detail = detail;
    }

    void setSegmentCount(int count)
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->segmentCount = count;
    }

    void setStage(const QString& stage, const QString& detail = QString())
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->stage = stage;
        if (!detail.isNull())
            state_->detail = detail;
    }

    static void updateCurrentStage(const QString& stage, const QString& detail = QString())
    {
        if (current_)
            current_->setStage(stage, detail);
    }

private:
    struct State {
        std::mutex mutex;
        std::condition_variable cv;
        bool finished = false;
        qint64 elapsedMs = 0;
        int lineNumber = -1;
        int textLength = 0;
        int segmentIndex = 0;
        int segmentCount = 0;
        int attempt = 0;
        QDateTime startedAt;
        QString stage;
        QString detail;
        QString eventName;
    };

    std::shared_ptr<State> state_;
    std::thread watchdog_;
    inline static thread_local TtsStallTrace* current_ = nullptr;
};
