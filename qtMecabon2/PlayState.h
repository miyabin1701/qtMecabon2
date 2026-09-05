#ifndef PLAYSTATEMANAGER_H
#define PLAYSTATEMANAGER_H


#if 1

#pragma once
#include <QObject>
#include <atomic>
#include <QDebug>
#include <QThread>

enum class PlayState {
    Stop = 0,
    PreStop,
    Pause,
    Play
};

class PlayStateManager : public QObject {
    Q_OBJECT
private:
    std::atomic<PlayState> state_ = PlayState::Stop;
    PlayStateManager() = default;

signals:
    void playStateChanged(PlayState newState);

public:
    static PlayStateManager& instance() {
        static PlayStateManager instance_;
        return instance_;
    }

    inline PlayState getPlayState() const {
        return state_.load();
    }

    inline void setPlayState(PlayState s) {
		PlayState oldState = state_.load();
		if (oldState == s)
			return;

        state_.store(s);
		static auto name = [](PlayState p) -> const char* {
			switch(p) {
			case PlayState::Stop:    return "Stop";
			case PlayState::PreStop: return "PreStop";
			case PlayState::Pause:   return "Pause";
			case PlayState::Play:    return "Play";
			default:                 return "?";
			}
		};
		qDebug() << "[PlayState]" << name(oldState) << "->" << name(s)
		         << "thread=" << QThread::currentThreadId();
		emit playStateChanged(s);
    }
};

#else

#include <QObject>
#include <QMutex>

enum class PlayState {
    Stop = 0,
    PreStop,
    Pause,
    Play
};

class PlayStateManager : public QObject {
    Q_OBJECT

public:
    static PlayStateManager& instance() {
        static PlayStateManager inst;
        return inst;
    }

    PlayState getPlayState() const {
        QMutexLocker locker(&mutex);
        return state;
    }

    void setPlayState(PlayState newState) {
        {
            QMutexLocker locker(&mutex);
            if (state == newState)
                return;
            state = newState;
        }
        emit playStateChanged(newState);
    }

signals:
    void playStateChanged(PlayState newState);

private:
    PlayStateManager() = default;
    Q_DISABLE_COPY(PlayStateManager)

    mutable QMutex mutex;
    PlayState state = PlayState::Stop;
};
#endif

#endif // PLAYSTATEMANAGER_H
