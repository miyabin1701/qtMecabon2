// DbLookupThread.h
#pragma once
#include <QThread>
#include <atomic>

// openjtalkQueue と並行して dbLookupQueue から読み取り、
// vocabulary.sqlite を参照して g_dbResultMap に結果を書き込む。
// FastTextThread がマージ時に参照する。
class DbLookupThread : public QThread {
    Q_OBJECT
public:
    explicit DbLookupThread(QObject* parent = nullptr);
    bool isReady() const { return ready_.load(std::memory_order_acquire); }
protected:
    void run() override;
private:
    std::atomic_bool ready_{false};
};
