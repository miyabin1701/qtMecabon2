// ApiCostTracker.cpp
#include "ApiCostTracker.h"

#include <QSettings>
#include <QCoreApplication>
#include <QFileInfo>
#include <QDebug>

ApiCostTracker& ApiCostTracker::instance()
{
    static ApiCostTracker inst;
    return inst;
}

ApiCostTracker::ApiCostTracker()
{
    // ProfileManager 内の設定iniと同じファイル・場所を流用（"apiCost" グループに分離）
    const QString path = QFileInfo(QCoreApplication::applicationFilePath()).absolutePath()
                        + "/" + QCoreApplication::applicationName() + ".ini";
    settings_ = new QSettings(path, QSettings::IniFormat, this);
    total_ = settings_->value("apiCost/totalUsd", 0.0).toDouble();
}

void ApiCostTracker::pricePerMTok(const QString& model, double& inUsdPerMTok, double& outUsdPerMTok)
{
    const QString m = model.toLower();
    if (m.contains("opus")) {
        inUsdPerMTok = 5.0;  outUsdPerMTok = 25.0;
    } else if (m.contains("sonnet")) {
        inUsdPerMTok = 3.0;  outUsdPerMTok = 15.0;
    } else if (m.contains("haiku")) {
        inUsdPerMTok = 1.0;  outUsdPerMTok = 5.0;
    } else {
        // 不明モデル：安全側でhaiku相当を仮定しつつ警告
        qWarning() << "[ApiCostTracker] unknown model for pricing, assuming haiku rate:" << model;
        inUsdPerMTok = 1.0;  outUsdPerMTok = 5.0;
    }
}

void ApiCostTracker::addUsage(const QString& model, qint64 inputTokens, qint64 outputTokens)
{
    double inRate = 0.0, outRate = 0.0;
    pricePerMTok(model, inRate, outRate);

    const double callCost = (double(inputTokens) / 1'000'000.0) * inRate
                           + (double(outputTokens) / 1'000'000.0) * outRate;

    total_ += callCost;
    settings_->setValue("apiCost/totalUsd", total_);
    settings_->sync();

    qDebug() << "[ApiCostTracker] model=" << model
              << "in=" << inputTokens << "out=" << outputTokens
              << "callCost=$" << callCost << "total=$" << total_;

    emit totalUpdated(total_, callCost);
}

void ApiCostTracker::resetTotal()
{
    total_ = 0.0;
    settings_->setValue("apiCost/totalUsd", total_);
    settings_->sync();
    emit totalUpdated(total_, 0.0);
}
