#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

struct MisreadContextToken {
    QString surface;
    QString base;
    QString posMajor;
    QString posSub;
};

struct MisreadContextSample {
    qlonglong importId = 0;
    QString target;
    QString reading;
    QVector<MisreadContextToken> tokens;
    int targetIndex = -1;
};

struct MisreadContextDecision {
    bool allowAutoSkip = false;
    double sameReadingDistance = 100.0;
    double otherReadingDistance = 100.0;
    qlonglong nearestImportId = 0;
    QString reason;
};

// 語彙固有の読み分け条件を、共通距離計算へ追加するためのインターフェース。
// DBやUIには依存させず、回帰テスト可能な純粋判定器として扱う。
class MisreadContextRule
{
public:
    virtual ~MisreadContextRule() = default;
    virtual QString name() const = 0;
    virtual bool autoSkipEnabled() const = 0;
    virtual double semanticPenalty(const MisreadContextSample& candidate,
                                   const MisreadContextSample& reference) const = 0;
};

class MisreadContextEvaluator
{
public:
    static MisreadContextSample fromTokens(const QString& target, const QString& reading,
                                           const QStringList& surfaces,
                                           const QStringList& features,
                                           qlonglong importId = 0);
    static MisreadContextSample fromTokensJson(const QString& target, const QString& reading,
                                               const QString& tokensJson,
                                               qlonglong importId = 0);
    static MisreadContextDecision evaluate(const MisreadContextSample& candidate,
                                           const QVector<MisreadContextSample>& references);
    static double contextDistance(const MisreadContextSample& a,
                                  const MisreadContextSample& b);
};
