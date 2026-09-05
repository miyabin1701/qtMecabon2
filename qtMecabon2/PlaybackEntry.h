#ifndef PLAYBACKENTRY_H
#define PLAYBACKENTRY_H
#include <QString>
#include <QByteArray>

class PlaybackEntry {
public:
    PlaybackEntry() = default;
    PlaybackEntry(QByteArray wav, int line, int histIdx = -1,
                  QString originalText = QString(), QString rawOriginalText = QString(),
                  uint32_t chunkId = 0)
        : wavData_(std::move(wav)), lineNumber_(line), historyIndex_(histIdx),
          originalText_(std::move(originalText)), rawOriginalText_(std::move(rawOriginalText)),
          chunkId_(chunkId) {}

    bool isValid() const { return !wavData_.isEmpty(); }
    const QByteArray& data() const { return wavData_; }
    int lineNumber() const { return lineNumber_; }
    int historyIndex() const { return historyIndex_; }
    // チャンク単位（1文相当）の反転表示に使う原文情報。selectByOriginalText()にそのまま渡せる。
    const QString& originalText() const { return originalText_; }
    const QString& rawOriginalText() const { return rawOriginalText_; }
    // 同一行内チャンク識別用（historySearchOffsetForChunk()に渡して反転先誤りを防ぐ）
    uint32_t chunkId() const { return chunkId_; }

    void invalidate() {
        wavData_.clear();
        lineNumber_ = -1;
        historyIndex_ = -1;
        originalText_.clear();
        rawOriginalText_.clear();
        chunkId_ = 0;
    }

private:
    QByteArray wavData_;
    int lineNumber_   = -1;
    int historyIndex_ = -1;
    QString originalText_;
    QString rawOriginalText_;
    uint32_t chunkId_ = 0;
};

#endif // PLAYBACKENTRY_H
