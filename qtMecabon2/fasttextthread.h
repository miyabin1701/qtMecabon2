// fasttextthread.h
#ifndef FASTTEXTTHREAD_H
#define FASTTEXTTHREAD_H

#include <QObject>
#include <QThread>
#include <QString>
#include <functional>
#include "SharedQueue.h"
#include "TtsSynthesisThread.h"

#if 0
struct FastTextEntry {
    QString inputText;
    std::function<void(QString)> callback;  // 処理後に結果を通知する
};
#endif

class FastTextThread : public QThread {
    Q_OBJECT
public:
    FastTextThread(QObject* parent = nullptr);
//    explicit FastTextThread(SharedQueue<FastTextEntry>* queue, QObject* parent = nullptr)
//        : QThread(parent), entryQueue(queue) {}

protected:
    void run() override;

private:
//    SharedQueue<FastTextEntry>* entryQueue = nullptr;
	TtsSynthesisThread* m_TtsSynthesisThread = nullptr;
//	TtsSynthesisThread* m_TtsSynthesisThread = nullptr;

private slots:
    void onLinePlaybackStarted(int lineNumber);
signals:
    void linePlaybackStarted(int lineNumber);  // TtsSynthesisThread からの中継
	
};

#endif // FASTTEXTTHREAD_H
