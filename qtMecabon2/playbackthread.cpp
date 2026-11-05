// PlaybackThread.cpp
#include "PlaybackThread.h"
#include "Globals.h"
#include "PipelineWaitTrace.h"
#include "TtsStallTrace.h"
#include "profilemanager.h"
#include "PlayState.h"
#include <QDebug>
#include <cmath>
#include <QMutexLocker>
#include <QThread>
#include <QTimer>
#include <QElapsedTimer>
#include <cstring>

//using namespace PlayStateController;

//#pragma comment(lib, "portaudio_x86.lib")
#pragma comment(lib, "portaudio_x64.lib")

#undef min

#if 1

    bool WavInfo::parse(const QByteArray& wav) {
        if (wav.size() < 44) return false;
        const char* data = wav.constData();

        if (memcmp(data, "RIFF", 4) != 0 || memcmp(data + 8, "WAVE", 4) != 0)
            return false;

        int offset = 12;
        while (offset + 8 < wav.size()) {
            const char* chunkID = data + offset;
            int chunkSize = *reinterpret_cast<const quint32*>(data + offset + 4);
            if (memcmp(chunkID, "fmt ", 4) == 0) {
                numChannels = *reinterpret_cast<const quint16*>(data + offset + 10);
                sampleRate = *reinterpret_cast<const quint32*>(data + offset + 12);
                quint16 bitsPerSample = *reinterpret_cast<const quint16*>(data + offset + 22);
                sampleFormat = (bitsPerSample == 16) ? paInt16 : paFloat32;
            } else if (memcmp(chunkID, "data", 4) == 0) {
                dataOffset = offset + 8;
                int dataSize = *reinterpret_cast<const quint32*>(data + offset + 4);
                frameCount = dataSize / (sampleFormat == paInt16 ? 2 : 4) / numChannels;
                return true;
            }
            offset += 8 + chunkSize;
        }
        return false;
    }


RingBuffer::RingBuffer(int size) : buffer(size, 0), capacity(size) {}

int RingBuffer::getWritableSize() const {
    QMutexLocker locker(&mutex);
    return capacity - sizeUsed;
}

int RingBuffer::getReadableSize() const {
    QMutexLocker locker(&mutex);
    return sizeUsed;
}

int RingBuffer::write(const QByteArray& data) {
    QMutexLocker locker(&mutex);
    const int bytesToWrite = qMin(capacity - sizeUsed, data.size());
    const int first = qMin(bytesToWrite, capacity - tail);
    if (first > 0)
        std::memcpy(buffer.data() + tail, data.constData(), static_cast<size_t>(first));
    const int second = bytesToWrite - first;
    if (second > 0)
        std::memcpy(buffer.data(), data.constData() + first, static_cast<size_t>(second));
    tail = (tail + bytesToWrite) % capacity;
    sizeUsed += bytesToWrite;
    return bytesToWrite;
}

QByteArray RingBuffer::read(int size) {
    QByteArray result(qMax(0, size), Qt::Uninitialized);
    const int bytesToRead = readInto(result.data(), size);
    result.resize(bytesToRead);
    return result;
}

int RingBuffer::readInto(void* destination, int size) {
    if (!destination || size <= 0) return 0;
    QMutexLocker locker(&mutex);
    const int bytesToRead = qMin(sizeUsed, size);
    const int first = qMin(bytesToRead, capacity - head);
    if (first > 0)
        std::memcpy(destination, buffer.constData() + head, static_cast<size_t>(first));
    const int second = bytesToRead - first;
    if (second > 0)
        std::memcpy(static_cast<char*>(destination) + first, buffer.constData(),
                    static_cast<size_t>(second));
    head = (head + bytesToRead) % capacity;
    sizeUsed -= bytesToRead;
    return bytesToRead;
}

void RingBuffer::clear() {
    QMutexLocker locker(&mutex);
    head = 0;
    tail = 0;
    sizeUsed = 0;
}

PlaybackThread::PlaybackThread(SharedQueue<PlaybackEntry>* q, QObject* parent)
    : QThread(parent), queue(q) {
    ringBuffer = new RingBuffer(MAX_RING_SIZE);
    const PaError err = Pa_Initialize();
    if (err != paNoError)
        qWarning() << "Pa_Initialize failed:" << Pa_GetErrorText(err);
}

PlaybackThread::~PlaybackThread() {
    if (isRunning())
        stop();
    closeStream();
    delete ringBuffer;
    ringBuffer = nullptr;
    const PaError err = Pa_Terminate();
    if (err != paNoError)
        qWarning() << "Pa_Terminate failed:" << Pa_GetErrorText(err);
}

void PlaybackThread::stop() {
    shouldStop = true;
    wait();
}

void PlaybackThread::run() {
	runFlags.fetch_or(Thread_Playback);
    PipelineWaitTrace inputWait("Playback", "playbackQueue-empty");
	QElapsedTimer ringFullTimer;
	qint64 lastRingFullLogMs = 0;
//	queue->clear();
    while (1/*!shouldStop*/) {
        auto currentState = PlayStateManager::instance().getPlayState();
        if (currentState == PlayState::Pause) {
            msleep(50);
            continue;
        }

        PlaybackEntry entry;
        if (!queue->empty()) {
			inputWait.setWaiting(false);
            entry = queue->waitAndPop();
            if (!entry.isValid()) {
                auto s = PlayStateManager::instance().getPlayState();
                if (s == PlayState::Stop || s == PlayState::PreStop) break;
                continue;
            }
        } else {
			inputWait.setWaiting(true);
            // キューが空のときだけ Stop チェック
            if (currentState == PlayState::Stop || currentState == PlayState::PreStop) {
                queue->clear();
                break;
            }
            msleep(10);
            continue;
        }
			// ★ このエントリをringBufferへ書き込み終えるまで「処理中」を表明する。
			// TtsSynthesisThreadは playbackQueue.empty() を全文終端の判定条件に使っているが、
			// waitAndPop()でキューから取り出した直後（＝ここに来た時点）で既にplaybackQueueは
			// 空になるため、このガードが無いと「最後の文をまだringBufferへ書き込んでいる
			// 最中」にPreStopが確定してしまい、下の書き込みループ(offset<remaining.size())が
			// 音声データを書き切る前に打ち切られ、最後の文の音声が途中で切れる不具合があった。
			PipelineBusyGuard busyGuard;
			TtsStallTrace playbackEntryTrace(entry.lineNumber(), entry.originalText().size(), 1,
			                                 QStringLiteral("PlaybackEntryStall"));
			playbackEntryTrace.setStage(QStringLiteral("entry-acquired"));
			qDebug() << "PlaybackThread::run():" << entry.lineNumber();

//		if (!lineQueue.full()) {
			lineQueue.push(PlaybackLineEvent{entry.lineNumber(), entry.originalText(), entry.rawOriginalText(), entry.chunkId()});		// エディターの行反転キュー（チャンク単位）
			currentPlayingHistoryIndex.store(entry.historyIndex());  // 再生中のhistoryIndex更新
//		}
//		emit linePlaybackStarted(entry.lineNumber());  // ← 行番号を通知
        QByteArray wav = entry.data();
        WavInfo info;
		playbackEntryTrace.setStage(QStringLiteral("wav-parse"));
        if (!info.parse(wav)) {
            qWarning() << "Invalid WAV format";
            continue;
        }

//        while (ringBuffer->getWritableSize() < wav.size() - info.dataOffset) {
//            QThread::msleep(10);
//        }

        if (streamNeedsRecovery.exchange(false)) {
			playbackEntryTrace.setStage(QStringLiteral("recovery-wait-stream-completion"));
            const unsigned int underflows = outputUnderflowCount.exchange(0);
            qWarning() << "Audio output became unstable; reopening the PortAudio stream"
                       << "underflows=" << underflows;
            const bool drained = waitForStreamCompletion();
            const int bufferedBytes = ringBuffer ? ringBuffer->getReadableSize() : 0;
            if (!drained && bufferedBytes > 0) {
                qWarning() << "Preserving buffered audio while reopening stream"
                           << "remainingBytes=" << bufferedBytes
                           << "line=" << entry.lineNumber();
            }
            // USB機器の一時停止が5秒以上続いても、前の文の未再生部分を捨てない。
            // 再オープン後、保持した音声を先に再生してから次の文へ進む。
            closeStream(drained || bufferedBytes <= 0);
			playbackEntryTrace.setStage(QStringLiteral("recovery-stream-closed"));
        }

        if (!stream || !isStreamCompatible(info)) {
            // 復旧処理が未再生バッファを保持してstreamだけ閉じた場合、ここで
            // closeStream()を重ねて呼ぶと結局バッファを消してしまうため、
            // 既存streamがある場合だけ通常の完了待ち・クローズを行う。
            if (stream) {
				playbackEntryTrace.setStage(QStringLiteral("format-change-wait-stream-completion"));
                waitForStreamCompletion();
				playbackEntryTrace.setStage(QStringLiteral("format-change-close-stream"));
                closeStream();
            }
            bool opened = false;
            for (int attempt = 1; attempt <= 3 && !opened; ++attempt) {
				playbackEntryTrace.setSegment(1, attempt, QStringLiteral("openStream"));
				playbackEntryTrace.setStage(QStringLiteral("open-stream"));
                opened = openStream(info);
                if (!opened && attempt < 3) {
                    qWarning() << "Failed to open audio stream; retrying"
                               << "attempt=" << attempt
                               << "line=" << entry.lineNumber();
                    closeStream();
                    QThread::msleep(50 * attempt);
                }
            }
            if (!opened) {
                qWarning() << "Audio sentence skipped after retries"
                           << "line=" << entry.lineNumber()
                           << "text=" << entry.originalText();
                continue;
            }
        }

		QByteArray remaining = wav.mid(info.dataOffset);
		int offset = 0;
		playbackEntryTrace.setStage(QStringLiteral("ring-buffer-write"));

		while (offset < remaining.size()) {
			auto s = PlayStateManager::instance().getPlayState();
			if (s == PlayState::Stop || s == PlayState::PreStop) break;
			int writable = ringBuffer->getWritableSize();
			if (writable > 0) {
				ringFullTimer.invalidate();
				lastRingFullLogMs = 0;
				int chunkSize = std::min(writable, static_cast<int>(remaining.size() - offset));
				ringBuffer->write(remaining.mid(offset, chunkSize));
				offset += chunkSize;
			} else {
				if (s == PlayState::Play) {
					if (!ringFullTimer.isValid()) {
						ringFullTimer.start();
						lastRingFullLogMs = 0;
					}
					const qint64 waited = ringFullTimer.elapsed();
					if (waited >= 10000 && waited - lastRingFullLogMs >= 10000) {
						lastRingFullLogMs = waited;
						const int readable = ringBuffer ? ringBuffer->getReadableSize() : -1;
						const int active = stream ? Pa_IsStreamActive(stream) : -1;
						const QString event = QString(
							"[PlaybackStall] ring-buffer-full elapsed=%1ms line=%2 "
							"wavOffset=%3/%4 readable=%5 writable=%6 streamActive=%7 "
							"underflows=%8 playbackQueue=%9 state=%10")
							.arg(waited).arg(entry.lineNumber()).arg(offset).arg(remaining.size())
							.arg(readable).arg(writable).arg(active)
							.arg(outputUnderflowCount.load()).arg(playbackQueue.size())
							.arg(static_cast<int>(s));
						qWarning().noquote() << event;
						logQueue.push(event);
					}
				} else {
					ringFullTimer.invalidate();
					lastRingFullLogMs = 0;
				}
				QThread::msleep(5);  // 小刻みに待つ
			}
		}
    }
    waitForStreamCompletion();
    closeStream();
	runFlags.fetch_and(~Thread_Playback);
}

int PlaybackThread::paCallback(const void*, void* output,
                               unsigned long frameCount,
                               const PaStreamCallbackTimeInfo*,
                               PaStreamCallbackFlags statusFlags,
                               void* userData) {
    auto* self = static_cast<PlaybackThread*>(userData);
    // USB audio devices may briefly stall after power-state/device changes.  PortAudio
    // reports that as an output underflow; rebuild the stream at the next WAV boundary
    // instead of continuing indefinitely with a corrupted device stream.
    if (statusFlags & (paOutputUnderflow | paOutputOverflow)) {
        self->outputUnderflowCount.fetch_add(1, std::memory_order_relaxed);
        self->streamNeedsRecovery.store(true, std::memory_order_relaxed);
    }
    return self->fillOutputBuffer(output, frameCount);
}

int PlaybackThread::fillOutputBuffer(void* output, unsigned long frameCount) {
#if 1
    const SettingValues& settings = ProfileManager::instance().settings();

    float vol = settings.oper.volumeDialValue / 100.0f;
    int bytesPerSample = (currentSampleFormat == paInt16 ? 2 : 4);
    int bytesPerFrame = bytesPerSample * currentChannelCount;
    int totalBytes = frameCount * bytesPerFrame;

    memset(output, 0, totalBytes);
    const int readBytes = ringBuffer->readInto(output, totalBytes);

    if (readBytes == 0)
        return paContinue;

    if (currentSampleFormat == paFloat32) {
        float* out = static_cast<float*>(output);
        int samples = readBytes / sizeof(float);
        for (int i = 0; i < samples; ++i)
            out[i] *= vol;
    } else if (currentSampleFormat == paInt16) {
        int16_t* out = static_cast<int16_t*>(output);
        int samples = readBytes / sizeof(int16_t);
        for (int i = 0; i < samples; ++i) {
            float f = out[i] * vol;
            f = std::clamp(f, -32768.0f, 32767.0f);
            out[i] = static_cast<int16_t>(f);
        }
    } else {
        // 対応外のフォーマットなら無音
    }

    return paContinue;

#else
	int bytesPerFrame = (currentSampleFormat == paInt16 ? 2 : 4) * currentChannelCount;
    int totalBytes = frameCount * bytesPerFrame;
    QByteArray data = ringBuffer->read(totalBytes);
    int readBytes = data.size();
    memset(output, 0, totalBytes);
    memcpy(output, data.constData(), readBytes);
    return paContinue;
#endif
}
/*
	float vol = settings.oper.volumeDialValue / 100.0f;

    while (i < framesPerBuffer && ctx->index < ctx->maxFrame) {
        *pdst++ = static_cast<float>(*ctx->dataPtr++) * vol;
        *pdst++ = static_cast<float>(*ctx->dataPtr++) * vol;
*/
bool PlaybackThread::openStream(const WavInfo& info) {
    currentSampleRate = info.sampleRate;
    currentChannelCount = info.numChannels;
    currentSampleFormat = info.sampleFormat;

    PaStreamParameters outputParams;
    outputParams.device = Pa_GetDefaultOutputDevice();
    if (outputParams.device == paNoDevice) {
        qWarning() << "openStream: no default output device";
        return false;
    }
    outputParams.channelCount = currentChannelCount;
    outputParams.sampleFormat = currentSampleFormat;
    const PaDeviceInfo* devInfo = Pa_GetDeviceInfo(outputParams.device);
    if (!devInfo) {
        qWarning() << "openStream: Pa_GetDeviceInfo returned null";
        return false;
    }
    // 読み上げでは数十msの低遅延より、CPU瞬間負荷で音が欠けないことを優先する。
    outputParams.suggestedLatency = devInfo->defaultHighOutputLatency > 0.0
        ? devInfo->defaultHighOutputLatency
        : devInfo->defaultLowOutputLatency;
    outputParams.hostApiSpecificStreamInfo = nullptr;

    stream = nullptr;
    const PaError openErr = Pa_OpenStream(&stream, nullptr, &outputParams, currentSampleRate,
                                          FRAMES_PER_BUFFER, paNoFlag,
                                          paCallback, this);
    if (openErr != paNoError) {
        qWarning() << "Pa_OpenStream failed:" << Pa_GetErrorText(openErr)
                   << "rate=" << currentSampleRate
                   << "channels=" << currentChannelCount;
        stream = nullptr;
        return false;
    }
    const PaError startErr = Pa_StartStream(stream);
    if (startErr != paNoError) {
        qWarning() << "Pa_StartStream failed:" << Pa_GetErrorText(startErr);
        Pa_CloseStream(stream);
        stream = nullptr;
        return false;
    }
    return true;
}

bool PlaybackThread::isStreamCompatible(const WavInfo& info) const {
    return stream && info.sampleRate == currentSampleRate &&
           info.numChannels == currentChannelCount &&
           info.sampleFormat == currentSampleFormat;
}

void PlaybackThread::closeStream(bool clearBufferedAudio) {
    if (stream) {
        const PaError stopErr = Pa_StopStream(stream);
        if (stopErr != paNoError && stopErr != paStreamIsStopped)
            qWarning() << "Pa_StopStream failed:" << Pa_GetErrorText(stopErr);
        const PaError closeErr = Pa_CloseStream(stream);
        if (closeErr != paNoError)
            qWarning() << "Pa_CloseStream failed:" << Pa_GetErrorText(closeErr);
        stream = nullptr;
    }
    if (clearBufferedAudio && ringBuffer) {
        ringBuffer->clear();
    }
}

bool PlaybackThread::waitForStreamCompletion(int timeoutMs) {
    if (!stream) return true;
    QElapsedTimer timer;
    timer.start();
    while (ringBuffer->getReadableSize() > 0) {
        const PaError active = Pa_IsStreamActive(stream);
        if (active <= 0 || timer.elapsed() >= timeoutMs) {
            if (active < 0)
                qWarning() << "Pa_IsStreamActive failed:" << Pa_GetErrorText(active);
            else if (timer.elapsed() >= timeoutMs)
                qWarning() << "Timed out waiting for audio output; reopening stream";
            streamNeedsRecovery.store(true, std::memory_order_relaxed);
            return false;
        }
        QThread::msleep(10);
    }
    return true;
}

QString portaudioVersion() {
    return QString::fromUtf8(Pa_GetVersionText());
}

#else

#if 1


PlaybackThread::PlaybackThread(SharedQueue<PlaybackEntry>* q, QObject* parent)
    : QThread(parent), queue(q) {}

void PlaybackThread::run() {
    Pa_Initialize();

    while (1/*!shouldStop*/) {
        auto currentState = PlayStateManager::instance().getPlayState();
        if (currentState == PlayState::Stop || currentState == PlayState::PreStop) {
            queue->clear();
            break;
        } else if (currentState == PlayState::Pause) {
            msleep(50);
            continue;
        }

        PlaybackEntry entry = queue->waitAndPop();
        if (!entry.isValid()) continue;

        WavInfo info;
        if (!info.parse(entry.data())) {
            qWarning() << "WAV情報の解析に失敗しました";
            continue;
        }

        if (!openStream(info)) {
            qWarning() << "ストリームのオープンに失敗しました";
            continue;
        }

        playEntry(entry, info);
    }

    closeStream();
    Pa_Terminate();
}

void PlaybackThread::stop() {
//    shouldStop = true;
    queue->clear();
}

bool PlaybackThread::openStream(const WavInfo& info) {
    if (stream &&
        info.sampleRate == currentSampleRate &&
        info.frameCount == currentFramesPerBuffer &&
        info.numChannels == currentChannelCount &&
        info.sampleFormat == currentSampleFormat) {
        return true; // 再オープン不要
    }

    closeStream();

    PaStreamParameters outputParams;
    outputParams.device = Pa_GetDefaultOutputDevice();
    if (outputParams.device == paNoDevice) return false;

    outputParams.channelCount = info.numChannels;
    outputParams.sampleFormat = info.sampleFormat;
    outputParams.suggestedLatency = Pa_GetDeviceInfo(outputParams.device)->defaultLowOutputLatency;
    outputParams.hostApiSpecificStreamInfo = nullptr;

    PaError err = Pa_OpenStream(&stream, nullptr, &outputParams,
                                info.sampleRate, info.frameCount, paClipOff, nullptr, nullptr);
    if (err != paNoError) {
        qWarning() << "Failed to open stream:" << Pa_GetErrorText(err);
        stream = nullptr;
        return false;
    }

    currentSampleRate = info.sampleRate;
    currentFramesPerBuffer = info.frameCount;
    currentChannelCount = info.numChannels;
    currentSampleFormat = info.sampleFormat;

    Pa_StartStream(stream);
    return true;
}

void PlaybackThread::closeStream() {
    if (stream) {
        Pa_StopStream(stream);
        Pa_CloseStream(stream);
        stream = nullptr;
    }
    currentSampleRate = 0;
    currentFramesPerBuffer = 0;
    currentChannelCount = 0;
    currentSampleFormat = 0;
}

void PlaybackThread::playEntry(const PlaybackEntry& entry, const WavInfo& info) {
    if (!openStream(info)) return;

    emit linePlaybackStarted(entry.lineNumber());  // ← 行番号を通知
    const float* buffer = reinterpret_cast<const float*>(entry.data().constData() + info.dataOffset);
    Pa_WriteStream(stream, buffer, info.frameCount);
}

#else

PlaybackThread::PlaybackThread(SharedQueue<PlaybackEntry>* queue, QObject* parent)
    : QObject(parent), playbackQueue(queue) {
    context.queue = queue;
    context.owner = this;
}

PlaybackThread::~PlaybackThread() {
    stop();
}

void PlaybackThread::start() {
	PlayStateManager::instance().setPlayState(PlayState::Play);
//    setPlayState(PlayState::Play);
    context.fgcallbackExit = false;

	runFlags.fetch_or(Thread_Playback);
    Pa_Initialize();
    Pa_OpenDefaultStream(&stream, 0, 2, paFloat32, 44100, 256,
                         &PlaybackThread::soundOutputCallback, &context);
    Pa_StartStream(stream);
}

void PlaybackThread::stop() {
	PlayStateManager::instance().setPlayState(PlayState::PreStop);
//    setPlayState(PlayState::PreStop);
    context.fgcallbackExit = true;

    if (stream) {
        Pa_StopStream(stream);
        Pa_CloseStream(stream);
        Pa_Terminate();
        stream = nullptr;
    }
}

void PlaybackThread::pause() {
	PlayStateManager::instance().setPlayState(PlayState::Pause);
//    setPlayState(PlayState::Pause);
}

void PlaybackThread::resume() {
	PlayStateManager::instance().setPlayState(PlayState::Play);
//    setPlayState(PlayState::Play);
}

int PlaybackThread::soundOutputCallback(const void*, void* outputBuffer,
                                        unsigned long framesPerBuffer,
                                        const PaStreamCallbackTimeInfo*, PaStreamCallbackFlags,
                                        void* userData)
{
    const SettingValues& settings = ProfileManager::instance().settings();
    auto* ctx = static_cast<PlaybackContext*>(userData);
    float* pdst = static_cast<float*>(outputBuffer);
    unsigned long i = 0;

    auto state = PlayStateManager::instance().getPlayState();

    // --- Stop or PreStop → 無音出力して即終了 ---
    if (state == PlayState::Stop || state == PlayState::PreStop) {
        for (; i < framesPerBuffer; ++i) {
            *pdst++ = 0.0f;
            *pdst++ = 0.0f;
        }

        ctx->callbackComplete = paComplete;

        QMetaObject::invokeMethod(ctx->owner, [ctx]() {
            emit ctx->owner->playbackFinished();
        });

		ctx->queue->clear();  // 不要なテキストは破棄
//        if (ctx->onStopCallback)  // openjtalkQueue.clear() など
//            ctx->onStopCallback();

		runFlags.fetch_and(~Thread_Playback);
        return paComplete;
    }
// Pause中 または（再生データ無効 かつ キュー空）→ 無音出力して継続
	if (state == PlayState::Pause || 
		(!ctx->currentEntry.isValid() && ctx->queue->empty())) {
        for (; i < framesPerBuffer; ++i) {
            *pdst++ = 0.0f;
            *pdst++ = 0.0f;
        }
        return paContinue;
    }

    // --- 通常再生処理 ---
    if (!ctx->currentEntry.isValid() && !ctx->queue->empty()) {
        ctx->currentEntry = ctx->queue->waitAndPop();
        ctx->index = 0;
        ctx->dataPtr = reinterpret_cast<const short*>(ctx->currentEntry.data().constData() + 44);
        ctx->maxFrame = ctx->currentEntry.data().size() / 2 / 2; // 16bit stereo

		const uchar* ptr = reinterpret_cast<const uchar*>(ctx->currentEntry.data().constData());
		int sampleRate = ptr[24] | (ptr[25] << 8) | (ptr[26] << 16) | (ptr[27] << 24);
		qDebug() << "sampleRate:" << sampleRate;

        QMetaObject::invokeMethod(ctx->owner, [ctx]() {
            emit ctx->owner->linePlaybackStarted(ctx->currentEntry.lineNumber());
        });
    }

// PlaybackThread::run() の先頭あたり
	float vol = settings.oper.volumeDialValue / 100.0f;
//	ctx->volume.store(initialVol);
//    float vol = ctx->volume.load();

    while (i < framesPerBuffer && ctx->index < ctx->maxFrame) {
        *pdst++ = static_cast<float>(*ctx->dataPtr++) * vol;
        *pdst++ = static_cast<float>(*ctx->dataPtr++) * vol;
        ctx->index++;
        i++;
    }

    // --- 残りは無音で埋める ---
    for (; i < framesPerBuffer; ++i) {
        *pdst++ = 0.0f;
        *pdst++ = 0.0f;
    }

    // --- 終了チェック ---
    if (ctx->index >= ctx->maxFrame) {
        ctx->currentEntry.invalidate();
    }

    // --- Play中の最終終了判定（キュー空＋現在データ無し） ---
    state = PlayStateManager::instance().getPlayState();
    if ((state == PlayState::PreStop || ctx->fgcallbackExit) &&
        ctx->queue->empty() && !ctx->currentEntry.isValid()) {
        ctx->callbackComplete = paComplete;

        QMetaObject::invokeMethod(ctx->owner, [ctx]() {
            emit ctx->owner->playbackFinished();
        });

        return paComplete;
    }

    return paContinue;
}

void PlaybackThread::setVolume(float vol) {
    context.volume.store(vol);
}

#endif
#endif
