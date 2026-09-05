// ForceConfirmManager.cpp
#include "ForceConfirmManager.h"
#include <QFile>
#include <QRegularExpression>
#include <QTextStream>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDebug>

static constexpr int DEFAULT_THRESHOLD = 10;

ForceConfirmManager& ForceConfirmManager::instance()
{
    static ForceConfirmManager inst{QString{}};
    return inst;
}

ForceConfirmManager::ForceConfirmManager(const QString& appDir)
    : appDir_(appDir)
{}

void ForceConfirmManager::load()
{
    thresholds_.clear();

    QString fcPath = appDir_ + "/force_confirm.txt";
    qDebug() << "ForceConfirmManager: loading from" << fcPath;
    QFile f(fcPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning() << "ForceConfirmManager: force_confirm.txt not found at" << fcPath;
        return;
    }

    QTextStream in(&f);
    while (!in.atEnd()) {
        QString line = in.readLine().trimmed();
        if (line.isEmpty() || line.startsWith('#')) continue;
        QStringList parts = line.split(QRegularExpression("\\s+"));
        QString surface = parts[0];
        int threshold = (parts.size() >= 2) ? parts[1].toInt() : DEFAULT_THRESHOLD;
        if (threshold <= 0) threshold = DEFAULT_THRESHOLD;
        thresholds_.insert(surface, threshold);
    }

    loadCounts();
    qDebug() << "ForceConfirmManager: loaded" << thresholds_.size() << "entries";
}

void ForceConfirmManager::loadCounts()
{
    counts_.clear();
    QFile f(appDir_ + "/force_confirm_counts.json");
    if (!f.open(QIODevice::ReadOnly)) return;

    QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return;

    const QJsonObject root = doc.object();
    for (auto sit = root.begin(); sit != root.end(); ++sit) {
        const QString& surface = sit.key();
        if (!sit.value().isObject()) continue;
        QJsonObject readingObj = sit.value().toObject();
        QHash<QString, int> readingCounts;
        for (auto rit = readingObj.begin(); rit != readingObj.end(); ++rit)
            readingCounts.insert(rit.key(), rit.value().toInt());
        counts_.insert(surface, readingCounts);
    }
}

void ForceConfirmManager::saveCounts() const
{
    QJsonObject root;
    for (auto sit = counts_.begin(); sit != counts_.end(); ++sit) {
        QJsonObject readingObj;
        for (auto rit = sit.value().begin(); rit != sit.value().end(); ++rit)
            readingObj.insert(rit.key(), rit.value());
        root.insert(sit.key(), readingObj);
    }

    QFile f(appDir_ + "/force_confirm_counts.json");
    if (!f.open(QIODevice::WriteOnly)) {
        qWarning() << "ForceConfirmManager: failed to save counts";
        return;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
}

bool ForceConfirmManager::shouldRegister(const QString& surface, const QString& reading) const
{
    if (!thresholds_.contains(surface)) return false;
    int threshold = thresholds_.value(surface, DEFAULT_THRESHOLD);
    int count = counts_.value(surface).value(reading, 0);
    return count < threshold;
}

void ForceConfirmManager::incrementCount(const QString& surface, const QString& reading)
{
    if (!thresholds_.contains(surface)) return;
    counts_[surface][reading]++;
    saveCounts();
    qDebug() << "ForceConfirmManager: count" << surface << reading
             << "->" << counts_[surface][reading]
             << "/" << thresholds_.value(surface);
}
