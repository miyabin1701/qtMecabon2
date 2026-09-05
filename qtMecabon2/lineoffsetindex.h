#ifndef LINEOFFSETINDEX_H
#define LINEOFFSETINDEX_H

// LineOffsetIndex.h
#pragma once
#include <QObject>
#include <QMutex>
#include <QVector>
#include <QString>

class LineOffsetIndex : public QObject {
    Q_OBJECT

        public:
                 explicit LineOffsetIndex(QObject* parent = nullptr);
//    void startAsyncBuild(const QString& path);
    void startAsyncBuild(const QString& path, int fileCodePage);
    bool isReady() const;
    qint64 getOffset(int line) const;
    int totalLines() const;
signals:
    void offsetsReady();

private:
    QVector<qint64> offsets;
    QString currentPath;
    qint64 currentSize = -1;
    mutable QMutex mutex;
    bool ready = false;
};

#endif // LINEOFFSETINDEX_H
