#include "MisreadContextRule.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <memory>

namespace {

QString normalizedReading(QString s)
{
    s.remove(u' '); s.remove(QChar(0x3000)); s.remove(u'\''); s.remove(u'_'); s.remove(u'/');
    for (QChar& ch : s) {
        const ushort c = ch.unicode();
        if (c >= 0x3041 && c <= 0x3096) ch = QChar(c + 0x60);
    }
    return s;
}

QString tokenLabel(const MisreadContextToken& t)
{
    if (t.posMajor == QStringLiteral("助詞")) return QStringLiteral("助詞:") + t.surface;
    if (t.posMajor == QStringLiteral("名詞")) return QStringLiteral("名詞:") + t.posSub;
    return t.posMajor;
}

double sequenceSimilarity(const QStringList& a, const QStringList& b)
{
    if (a.isEmpty() && b.isEmpty()) return 100.0;
    QVector<int> prev(b.size() + 1), cur(b.size() + 1);
    for (int j = 0; j <= b.size(); ++j) prev[j] = j;
    for (int i = 1; i <= a.size(); ++i) {
        cur[0] = i;
        for (int j = 1; j <= b.size(); ++j)
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1,
                               prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1)});
        prev = cur;
    }
    const int denom = std::max(a.size(), b.size());
    return denom ? 100.0 * (1.0 - double(prev[b.size()]) / denom) : 100.0;
}

double setSimilarity(const QStringList& a, const QStringList& b)
{
    const QSet<QString> sa(a.begin(), a.end()), sb(b.begin(), b.end());
    const int uni = (sa | sb).size();
    return uni ? 100.0 * (sa & sb).size() / uni : 100.0;
}

QString nearestParticle(const MisreadContextSample& s, int step)
{
    for (int n = 1; n <= 3; ++n) {
        const int i = s.targetIndex + step * n;
        if (i >= 0 && i < s.tokens.size() && s.tokens[i].posMajor == QStringLiteral("助詞"))
            return s.tokens[i].surface;
    }
    return QStringLiteral("なし");
}

QString followingPredicate(const MisreadContextSample& s)
{
    for (int i = s.targetIndex + 1; i < s.tokens.size() && i <= s.targetIndex + 5; ++i) {
        const QString& p = s.tokens[i].posMajor;
        if (p == QStringLiteral("動詞") || p == QStringLiteral("形容詞") || p == QStringLiteral("助動詞"))
            return p;
    }
    return QStringLiteral("なし");
}

double commonDistance(const MisreadContextSample& a, const MisreadContextSample& b)
{
    QStringList localA, localB, wideA, wideB, surfaceA, surfaceB;
    for (int off = -2; off <= 2; ++off) {
        if (off == 0) { localA << QStringLiteral("対象"); localB << QStringLiteral("対象"); continue; }
        const int ia = a.targetIndex + off, ib = b.targetIndex + off;
        localA << (ia >= 0 && ia < a.tokens.size() ? tokenLabel(a.tokens[ia]) : QStringLiteral("境界"));
        localB << (ib >= 0 && ib < b.tokens.size() ? tokenLabel(b.tokens[ib]) : QStringLiteral("境界"));
    }
    for (int off = -5; off <= 5; ++off) {
        const int ia = a.targetIndex + off, ib = b.targetIndex + off;
        if (ia >= 0 && ia < a.tokens.size()) { wideA << tokenLabel(a.tokens[ia]); surfaceA << a.tokens[ia].surface; }
        if (ib >= 0 && ib < b.tokens.size()) { wideB << tokenLabel(b.tokens[ib]); surfaceB << b.tokens[ib].surface; }
    }
    const double local = sequenceSimilarity(localA, localB);
    const double nextParticle = nearestParticle(a, 1) == nearestParticle(b, 1) ? 100.0 : 0.0;
    const double prevParticle = nearestParticle(a, -1) == nearestParticle(b, -1) ? 100.0 : 0.0;
    const double predicate = followingPredicate(a) == followingPredicate(b) ? 100.0 : 0.0;
    const double wide = sequenceSimilarity(wideA, wideB);
    const double surface = setSimilarity(surfaceA, surfaceB);
    return 100.0 - (.40 * local + .25 * nextParticle + .15 * prevParticle
                    + .10 * predicate + .07 * wide + .03 * surface);
}

class ConservativeRule : public MisreadContextRule {
public:
    explicit ConservativeRule(QString n = QStringLiteral("common")) : n_(std::move(n)) {}
    QString name() const override { return n_; }
    bool autoSkipEnabled() const override { return false; }
    double semanticPenalty(const MisreadContextSample&, const MisreadContextSample&) const override { return 0; }
private: QString n_;
};

class EnabledRule : public ConservativeRule {
public:
    explicit EnabledRule(const QString& n) : ConservativeRule(n) {}
    bool autoSkipEnabled() const override { return true; }
};

class FloorRule : public ConservativeRule {
public:
    FloorRule() : ConservativeRule(QStringLiteral("床:病床/物理面(監査のみ)")) {}
    double semanticPenalty(const MisreadContextSample& a, const MisreadContextSample& b) const override {
        auto sickbed=[](const MisreadContextSample& s) {
            static const QSet<QString> clues={QStringLiteral("病"),QStringLiteral("病床"),
                QStringLiteral("臥す"),QStringLiteral("伏せる"),QStringLiteral("床に就く")};
            for (int i=std::max(0,s.targetIndex-5);i<s.tokens.size() && i<=s.targetIndex+5;++i)
                if (clues.contains(s.tokens[i].surface) || clues.contains(s.tokens[i].base)) return true;
            return false;
        };
        return sickbed(a)==sickbed(b) ? 0.0 : 40.0;
    }
};

class BelowRule : public ConservativeRule {
public:
    BelowRule() : ConservativeRule(QStringLiteral("下:支配/物理位置")) {}
    double semanticPenalty(const MisreadContextSample& a, const MisreadContextSample& b) const override {
        auto axis=[](const MisreadContextSample& s) {
            static const QSet<QString> control={QStringLiteral("指揮"),QStringLiteral("管理"),QStringLiteral("支配"),QStringLiteral("監督"),QStringLiteral("統制"),QStringLiteral("指導")};
            for (int i=std::max(0,s.targetIndex-4);i<s.targetIndex;++i) if (control.contains(s.tokens[i].base)) return 1;
            return 0;
        };
        return axis(a)==axis(b) ? 0.0 : 35.0;
    }
};

std::unique_ptr<MisreadContextRule> makeRule(const QString& target)
{
    if (target == QStringLiteral("床")) return std::make_unique<FloorRule>();
    if (target == QStringLiteral("頭")) return std::make_unique<EnabledRule>(QStringLiteral("頭:接尾/身体"));
    if (target == QStringLiteral("下")) return std::make_unique<BelowRule>();
    if (target == QStringLiteral("方")) return std::make_unique<ConservativeRule>(QStringLiteral("方:人物/方向"));
    if (target == QStringLiteral("主")) return std::make_unique<ConservativeRule>(QStringLiteral("主:所有者/主要"));
    // 一般語彙は、同じ語彙の初出を基準として後続例を比較する。
    // 意味の取り違えが危険な個別語だけは上の ConservativeRule に残す。
    return std::make_unique<EnabledRule>(QStringLiteral("common"));
}

} // namespace

MisreadContextSample MisreadContextEvaluator::fromTokens(const QString& target, const QString& reading,
                                                          const QStringList& surfaces, const QStringList& features,
                                                          qlonglong importId)
{
    MisreadContextSample s; s.importId=importId; s.target=target; s.reading=normalizedReading(reading);
    for (int i=0;i<surfaces.size();++i) {
        const QStringList f=features.value(i).split(u',');
        MisreadContextToken t; t.surface=surfaces[i]; t.base=(f.size()>6 && f[6]!=QStringLiteral("*"))?f[6]:t.surface;
        t.posMajor=f.value(0); t.posSub=f.value(1); s.tokens.append(t);
        if (s.targetIndex<0 && t.surface==target) s.targetIndex=i;
    }
    return s;
}

MisreadContextSample MisreadContextEvaluator::fromTokensJson(const QString& target, const QString& reading,
                                                              const QString& tokensJson, qlonglong importId)
{
    QStringList surfaces,features;
    const QJsonArray a=QJsonDocument::fromJson(tokensJson.toUtf8()).array();
    for (const QJsonValue& v:a) { const QJsonObject o=v.toObject(); surfaces<<o.value(QStringLiteral("surface")).toString(); features<<o.value(QStringLiteral("feature")).toString(); }
    return fromTokens(target,reading,surfaces,features,importId);
}

MisreadContextDecision MisreadContextEvaluator::evaluate(const MisreadContextSample& candidate,
                                                          const QVector<MisreadContextSample>& references)
{
    MisreadContextDecision out;
    if (candidate.targetIndex<0 || candidate.reading.isEmpty()) { out.reason=QStringLiteral("対象トークンまたは現在読みを特定できない"); return out; }
    auto rule=makeRule(candidate.target);
    for (const auto& ref:references) {
        if (ref.targetIndex<0) continue;
        double d=std::min(100.0,commonDistance(candidate,ref)+rule->semanticPenalty(candidate,ref));
        if (ref.reading==candidate.reading) {
            if (d<out.sameReadingDistance) { out.sameReadingDistance=d; out.nearestImportId=ref.importId; }
        } else out.otherReadingDistance=std::min(out.otherReadingDistance,d);
    }
    const double margin=out.otherReadingDistance-out.sameReadingDistance;
    // 正数は確認済み imports、負数は pending_review の暫定基準ID。
    out.allowAutoSkip=rule->autoSkipEnabled() && out.nearestImportId!=0
        && out.sameReadingDistance<30.0 && margin>=15.0;
    out.reason=QStringLiteral("%1; 同読距離=%2, 別読距離=%3, 差=%4")
        .arg(rule->name()).arg(out.sameReadingDistance,0,'f',2).arg(out.otherReadingDistance,0,'f',2).arg(margin,0,'f',2);
    return out;
}

double MisreadContextEvaluator::contextDistance(const MisreadContextSample& a,
                                                 const MisreadContextSample& b)
{
    if (a.targetIndex < 0 || b.targetIndex < 0 || a.target != b.target)
        return 100.0;
    auto rule = makeRule(a.target);
    return std::min(100.0, commonDistance(a, b) + rule->semanticPenalty(a, b));
}
