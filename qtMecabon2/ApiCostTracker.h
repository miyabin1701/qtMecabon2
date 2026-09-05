// ApiCostTracker.h
// Anthropic API（Claude）等の課金額を累計計算・永続化するシングルトン
#pragma once

#include <QObject>
#include <QString>

class QSettings;

class ApiCostTracker : public QObject {
    Q_OBJECT
public:
    static ApiCostTracker& instance();

    // 1回のAPI応答から使用量を反映（累計に加算・iniへ即時保存）
    // model : 実際に使用されたモデルID（"claude-haiku-4-5-20251001" 等）
    void addUsage(const QString& model, qint64 inputTokens, qint64 outputTokens);

    double totalUsd() const { return total_; }

    void resetTotal();

signals:
    // 累計が更新されるたびに発火（UI表示更新用）
    void totalUpdated(double totalUsd, double lastCallUsd);

private:
    ApiCostTracker();

    // モデルIDから 100万トークンあたりの単価（入力, 出力）[USD] を返す
    // 既知の系統（opus/sonnet/haiku）を部分一致で判定。日付サフィックス違いを吸収する。
    // 単価は変動するため、実装時点(2026-08-15)の公式価格を初期値としている。
    static void pricePerMTok(const QString& model, double& inUsdPerMTok, double& outUsdPerMTok);

    double total_ = 0.0;
    QSettings* settings_ = nullptr;
};
