#pragma once

#include "Globals.h"
#include "PlayState.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QDebug>

// Play中の同一待機が長時間続き、そこから復帰した時だけ1行記録する。
// Pause/Stop中の時間は異常停止として数えない。
class PipelineWaitTrace {
public:
    PipelineWaitTrace(const char* threadName, const char* reason, qint64 thresholdMs = 10000)
        : thread_(QString::fromLatin1(threadName)), reason_(QString::fromLatin1(reason)),
          thresholdMs_(thresholdMs) {}

    void setWaiting(bool waiting) {
        const bool playing = PlayStateManager::instance().getPlayState() == PlayState::Play;
        if (!playing) {
            reset();
            return;
        }
        if (waiting) {
            if (!active_) {
                active_ = true;
                startedAt_ = QDateTime::currentDateTime();
                elapsed_.start();
            }
            return;
        }
        if (!active_) return;
        const qint64 ms = elapsed_.elapsed();
        const QDateTime endedAt = QDateTime::currentDateTime();
        if (ms >= thresholdMs_) {
            const QString event = QString(
                "[ThreadWait] thread=%1 reason=%2 start=%3 resume=%4 elapsed=%5ms")
                .arg(thread_, reason_, startedAt_.toString(Qt::ISODateWithMs),
                     endedAt.toString(Qt::ISODateWithMs)).arg(ms);
            qWarning().noquote() << event;
            logQueue.push(event);
        }
        reset();
    }

private:
    void reset() {
        active_ = false;
        elapsed_.invalidate();
        startedAt_ = QDateTime();
    }

    QString thread_;
    QString reason_;
    qint64 thresholdMs_ = 10000;
    bool active_ = false;
    QDateTime startedAt_;
    QElapsedTimer elapsed_;
};
