// PlaybackThread.h
#ifndef PLAYBACKTHREAD_H
#define PLAYBACKTHREAD_H

#if 1

#include <QThread>
#include <QByteArray>
#include <QMutex>
#include <QWaitCondition>
#include <atomic>
#include "SharedQueue.h"
#include "PlaybackEntry.h"
#include "portaudio/include/portaudio.h"

//#define MAX_RING_SIZE	(64000)

struct WavInfo {
    int sampleRate = 0;
    int frameCount = 0;
    int numChannels = 0;
    PaSampleFormat sampleFormat = paFloat32;
    int dataOffset = 0;

    bool parse(const QByteArray& wav);
};

class RingBuffer {
public:
    RingBuffer(int size);
    int getWritableSize() const;
    int getReadableSize() const;
    int write(const QByteArray& data);
    QByteArray read(int size);
    int readInto(void* destination, int size);
    void clear();

private:
    QByteArray buffer;
    int head = 0;
    int tail = 0;
    int capacity;
    int sizeUsed = 0;
    mutable QMutex mutex;
};

class PlaybackThread : public QThread {
    Q_OBJECT

public:
    explicit PlaybackThread(SharedQueue<PlaybackEntry>* queue, QObject* parent = nullptr);
    ~PlaybackThread() override;
    void stop();
//	QString portaudioVersion();

protected:
    void run() override;

signals:
//    void linePlaybackStarted(int lineNumber);

private:
    SharedQueue<PlaybackEntry>* queue;
    RingBuffer* ringBuffer = nullptr;
    PaStream* stream = nullptr;
    int currentSampleRate = 0;
    int currentChannelCount = 0;
    PaSampleFormat currentSampleFormat = 0;
    bool shouldStop = false;
    std::atomic_bool streamNeedsRecovery{false};
    std::atomic_uint outputUnderflowCount{0};

    static constexpr int MAX_RING_SIZE = 192000; // 2 seconds of 48kHz mono 16-bit PCM
    static constexpr unsigned long FRAMES_PER_BUFFER = 1024;

    static int paCallback(const void* input, void* output,
                          unsigned long frameCount,
                          const PaStreamCallbackTimeInfo* timeInfo,
                          PaStreamCallbackFlags statusFlags,
                          void* userData);
    int fillOutputBuffer(void* output, unsigned long frameCount);

    bool waitForStreamCompletion(int timeoutMs = 5000);
    void closeStream(bool clearBufferedAudio = true);
    bool openStream(int sampleRate, int framesPerBuffer);
    bool openStream(const WavInfo& info);
    bool isStreamCompatible(const WavInfo& info) const;
};

#else
#if 1

#include <QThread>
#include <QMutex>
#include <QWaitCondition>
#include "PlaybackEntry.h"
#include "SharedQueue.h"
#include "portaudio/include/portaudio.h"


namespace {
struct WavInfo {
    int sampleRate = 0;
    int frameCount = 0;
    int numChannels = 0;
    PaSampleFormat sampleFormat = paFloat32;
    int dataOffset = 0;

    bool parse(const QByteArray& wav) {
        if (wav.size() < 44) return false;
        const char* data = wav.constData();

        if (std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0)
            return false;

		int fmtOffset = wav.indexOf("fmt ");
		if (fmtOffset < 0) return false;

		numChannels = *reinterpret_cast<const quint16*>(wav.constData() + fmtOffset + 10);
		sampleRate = *reinterpret_cast<const quint32*>(wav.constData() + fmtOffset + 12);
		quint16 bitsPerSample = *reinterpret_cast<const quint16*>(wav.constData() + fmtOffset + 22);
		sampleFormat = (bitsPerSample == 16) ? paInt16 : paFloat32;

		int dataOffset = wav.indexOf("data");
		if (dataOffset < 0) return false;

		this->dataOffset = dataOffset + 8;
		int dataSize = *reinterpret_cast<const quint32*>(wav.constData() + dataOffset + 4);
		frameCount = dataSize / (bitsPerSample / 8) / numChannels;

		return true;
    }
};
} // namespace


class PlaybackThread : public QThread {
    Q_OBJECT
public:
    explicit PlaybackThread(SharedQueue<PlaybackEntry>* queue, QObject* parent = nullptr);
    void run() override;
    void stop();

signals:
    void linePlaybackStarted(int lineNumber);

private:
    SharedQueue<PlaybackEntry>* queue;
//    std::atomic_bool shouldStop = false;

    void playEntry(const PlaybackEntry& entry, const WavInfo& info);
    bool openStream(int sampleRate, int framesPerBuffer);
    void closeStream();
	bool openStream(const WavInfo& info);
	
	PaStream* stream = nullptr;
    int currentSampleRate = 0;
    int currentFramesPerBuffer = 0;
	int currentChannelCount = 0;
	PaSampleFormat currentSampleFormat = 0;
};

#else

#include <QObject>
#include "portaudio/include/portaudio.h"
#include "SharedQueue.h"
#include "PlaybackEntry.h"
#include "PlayState.h"
#include <atomic>

class PlaybackThread : public QObject {
    Q_OBJECT
public:
    explicit PlaybackThread(SharedQueue<PlaybackEntry>* queue, QObject* parent = nullptr);
    ~PlaybackThread();

    void start();
    void stop();       // STOP操作（PreStop＋終了）
    void pause();      // 一時停止（Pause）
    void resume();     // 再開（Play）
	void setVolume(float vol);  // 

signals:
    void linePlaybackStarted(int lineNumber);
    void playbackFinished(); // 再生完了時

private:
    SharedQueue<PlaybackEntry>* playbackQueue = nullptr;
    PaStream* stream = nullptr;
	float volume = 0.05f;  // 初期値は控えめな音量

    struct PlaybackContext {
        SharedQueue<PlaybackEntry>* queue = nullptr;
        PlaybackEntry currentEntry;
        const short* dataPtr = nullptr;
        int index = 0;
        int maxFrame = 0;
	    std::atomic<float> volume = 0.05f;  // 初期音量（小さめ）
        bool fgcallbackExit = false;

        PlaybackThread* owner = nullptr;
        PaStreamCallbackResult callbackComplete = paContinue;
    } context;

    static int soundOutputCallback(const void*, void*, unsigned long,
                                   const PaStreamCallbackTimeInfo*, PaStreamCallbackFlags, void*);
};

#endif
#endif

#endif // PLAYBACKTHREAD_H
