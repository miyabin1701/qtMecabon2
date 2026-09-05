// LineOffsetIndex.cpp
#include "LineOffsetIndex.h"
#include <QThread>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>
#include <QPointer>
#include <utility>
#include <QDebug>

LineOffsetIndex::LineOffsetIndex(QObject* parent) : QObject(parent) {}

#if 0

void LineOffsetIndex::startAsyncBuild(const QString& path) {
    QFileInfo info(path);
    qint64 fileSize = info.size();

    {
        QMutexLocker locker(&mutex);
        if (ready && path == currentPath && fileSize == currentSize) {
            return; // 変更なし
        }
        ready = false;
        currentPath = path;
        currentSize = fileSize;
        offsets.clear();
    }

    QPointer<LineOffsetIndex> that = this;
    QThread* worker = QThread::create([that, path]() {
        if (!that) return;
        QVector<qint64> temp;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return;

        QTextStream in(&file);
        temp.append(0);
        while (!in.atEnd()) {
            in.readLine();
            temp.append(file.pos());
        }

        if (!that) return;
        QMutexLocker locker(&that->mutex);
        that->offsets = std::move(temp);
        that->ready = true;

        qDebug() << "LineOffsetIndex: offset count =" << that->offsets.size();
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}
#endif

bool LineOffsetIndex::isReady() const {
    QMutexLocker locker(&mutex);
    return ready;
}

qint64 LineOffsetIndex::getOffset(int line) const {
    QMutexLocker locker(&mutex);
    if (line < 0 || line >= offsets.size()) return -1;
    return offsets[line];
}

int LineOffsetIndex::totalLines() const {
    QMutexLocker locker(&mutex);
    return offsets.size();
}

// UTF-aware partial file loading logic will go into loadLinesAroundBinary()
// in your TextCanvas class.

void LineOffsetIndex::startAsyncBuild(const QString& path, int fileCodePage)
{
    QFileInfo info(path);
    qint64 fileSize = info.size();

    {
        QMutexLocker locker(&mutex);
        if (ready && path == currentPath && fileSize == currentSize) {
            return; // 再構築不要
        }
        ready = false;
        currentPath = path;
        currentSize = fileSize;
        offsets.clear();
    }

    QPointer<LineOffsetIndex> that = this;
    QThread* worker = QThread::create([that, path, fileCodePage]() {
        if (!that) return;

        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return;

        QVector<qint64> temp;
        temp.append(0); // 1行目の開始は常に0

        const int chunkSize = 8192;
        QByteArray buffer;
        qint64 globalOffset = 0;

        while (!file.atEnd()) {
            buffer = file.read(chunkSize);
            int len = buffer.size();
            if (len == 0) break;

            for (int i = 0; i < len; ++i) {
                uchar curr = static_cast<uchar>(buffer[i]);
                if (curr != 0x0A) continue;

                bool isNewLine = false;

                switch (fileCodePage) {
                case 65001: // UTF-8
                case 932:   // Shift_JIS
                    isNewLine = true;
                    break;

                case 1200: // UTF-16 LE: look ahead for 0x00
                    if (i + 1 < len && static_cast<uchar>(buffer[i + 1]) == 0x00)
                        isNewLine = true;
                    break;

                case 1201: // UTF-16 BE: look back for 0x00
                    if (i >= 1 && static_cast<uchar>(buffer[i - 1]) == 0x00)
                        isNewLine = true;
                    break;

                default:
                    return; // 未対応コードページ
                }

                if (isNewLine) {
                    temp.append(globalOffset + i + 1); // 次の行の開始位置
                }
            }

            globalOffset += len;
        }

        if (!that) return;
        QMutexLocker locker(&that->mutex);
        that->offsets = std::move(temp);
        that->ready = true;

        qDebug() << "LineOffsetIndex: offset count =" << that->offsets.size();
        emit that->offsetsReady();
    });

    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}
