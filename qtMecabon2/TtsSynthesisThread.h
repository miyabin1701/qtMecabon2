// TtsSynthesisThread.h
#ifndef TTSSYNTHESISTHREAD_H
#define TTSSYNTHESISTHREAD_H

#include <QThread>
#include <QMutex>
#include <QQueue>
#include <QWaitCondition>
#include "AbstractTtsEngine.h"

class TtsSynthesisThread : public QThread {
    Q_OBJECT
public:
    TtsSynthesisThread(QObject* parent = nullptr);
    ~TtsSynthesisThread();

    void setTtsEngine(AbstractTtsEngine* engine);
//    void enqueueKanaText(const QString& kanaText);
//    void stop();

//signals:
//    void wavReady(const QByteArray& wavData);
signals:
//    void linePlaybackStarted(int lineNumber);

protected:
    void run() override;

private:
//    QMutex mutex;
//    QQueue<QString> textQueue;
    QWaitCondition hasText;
    AbstractTtsEngine* engine = nullptr;
    bool exiting = false;
};

#endif // TTSSYNTHESISTHREAD_H
