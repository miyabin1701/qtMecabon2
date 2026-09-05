#pragma once

#include <QThread>
#include <QString>
#include "SharedQueue.h"
#include "fasttextthread.h"

/*
struct OpenJtalkEntry {
    int lineNumber;
    QString kanaText;
    QString originalText;  // あれば活用
};
*/

class PreVoiceVoxAnalysisThread : public QThread
{
    Q_OBJECT

public:
    explicit PreVoiceVoxAnalysisThread(QObject* parent = nullptr);
    void run() override;
//    void stop();
//    SharedQueue<OpenJtalkEntry> openjtalkQueue;
private slots:
    void onLinePlaybackStarted(int lineNumber);
signals:
    void linePlaybackStarted(int lineNumber);  // TtsSynthesisThread からの中継

private:
    FastTextThread* m_fastTextThread = nullptr;
    bool m_stopRequested = false;
};
