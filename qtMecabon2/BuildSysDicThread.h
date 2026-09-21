// buildsysdicthread.h

#pragma once

#pragma once

#include <QThread>
#include <QString>
#include <QStringList>
#include <atomic>

const QString rebuildFlagPath = "/build_failed.flag";

// 通常CSV・手動コーパスが辞書より新しいか判定（起動時チェック用）。
// 自動蓄積の ai_output_dict.csv / autocorpus*.txt は通知対象外。
// ProfileManager から作業フォルダを取得して確認する
bool isDictRebuildRequired();

// corpus_large が前回のビルド（チェックポイント記録）以降に変更されているか判定
// （起動時チェック用：変更されていれば強制フルリビルドを勧める）
bool isCorpusLargeChangedSinceCheckpoint();

class BuildSysDicThread : public QThread {
    Q_OBJECT
public:
    explicit BuildSysDicThread(QObject* parent = nullptr);

    void run() override;

    void setFullBuild(bool enabled) { fullBuild_ = enabled; }
    void setFinalIndexOnly(bool enabled) { finalIndexOnly_ = enabled; }
    // corpus_large のチェックポイントを破棄して最初から学習し直す（ユーザーが明示的に要求した場合のみ）
    void setForceCorpusLargeRebuild(bool enabled) { forceCorpusLargeRebuild_ = enabled; }
    void requestAbort() { m_abort = true; }

signals:
    void logMessage(const QString& msg);
    void buildFinished(bool success);

private:
    bool fullBuild_ = true;
    bool finalIndexOnly_ = false;
    bool forceCorpusLargeRebuild_ = false;
    std::atomic<bool> m_abort{false};

    bool runCommand(const QString& cmd, const QStringList& args);
	bool checkSeedCsvs(const QString& seedDir);

};
