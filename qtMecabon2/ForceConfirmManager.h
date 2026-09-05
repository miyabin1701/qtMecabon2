// ForceConfirmManager.h
#pragma once
#include <QString>
#include <QHash>
#include <QSet>

// force_confirm.txt のロードと確認カウント管理
// - force_confirm.txt: surface [閾値] の1行フォーマット（#コメント）
// - force_confirm_counts.json: {"surface": {"reading": count, ...}, ...}
class ForceConfirmManager {
public:
    static ForceConfirmManager& instance();
    void setAppDir(const QString& appDir) { appDir_ = appDir; }

    explicit ForceConfirmManager(const QString& appDir);

    // force_confirm.txt をロード（アプリ起動時・再ロード時）
    void load();

    // surface が強制確認対象かつ reading のカウントが閾値未満か
    bool shouldRegister(const QString& surface, const QString& reading) const;

    // 確認済みとしてカウント+1 して永続化
    void incrementCount(const QString& surface, const QString& reading);

    int entryCount() const { return thresholds_.size(); }

private:
    void loadCounts();
    void saveCounts() const;

    QString appDir_;
    // surface → 閾値
    QHash<QString, int> thresholds_;
    // surface → reading → count
    QHash<QString, QHash<QString, int>> counts_;
};
