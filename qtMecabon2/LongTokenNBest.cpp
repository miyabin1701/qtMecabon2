#include "LongTokenNBest.h"

#include "KanaConverter.h"
#include "MecabDllWrapper.h"

#include <QHash>
#include <QRegularExpression>

namespace {

struct Candidate {
    QStringList surfaces;
    QStringList features;
    QVector<unsigned short> posids;
    long cost = 0;
    bool hasUnknown = false;
};

// 同じ原文を構成する2経路を左から比較し、最初に境界が異なる位置で
// より長いトークンを取る方を優先する（leftmost-longest）。
// 例: 名|前書き より 名前|書き、一|足先 より 一足|先。
int compareLeftmostLongest(const QStringList& lhs, const QStringList& rhs)
{
    const int count = qMin(lhs.size(), rhs.size());
    for (int i = 0; i < count; ++i) {
        if (lhs[i] == rhs[i]) continue;
        if (lhs[i].size() != rhs[i].size())
            return lhs[i].size() > rhs[i].size() ? 1 : -1;
        const int textOrder = QString::compare(lhs[i], rhs[i], Qt::CaseSensitive);
        if (textOrder != 0) return textOrder > 0 ? 1 : -1;
    }
    if (lhs.size() == rhs.size()) return 0;
    return lhs.size() < rhs.size() ? 1 : -1;
}

Candidate readCandidate(MecabDllWrapper& wrapper, mecab_model_t* model,
                        mecab_lattice_t* lattice)
{
    Candidate candidate;
    unsigned short previousRight = 0;
    bool hasPrevious = false;
    for (const mecab_node_t* node = wrapper.getBosNode(lattice); node; node = node->next) {
        if (node->stat == MECAB_EOS_NODE) continue;
        if (node->stat == MECAB_BOS_NODE) {
            previousRight = node->rcAttr;
            hasPrevious = true;
            continue;
        }
        if (hasPrevious)
            candidate.cost += wrapper.transitionCost(model, previousRight, node->lcAttr);
        candidate.cost += node->wcost;
        previousRight = node->rcAttr;
        hasPrevious = true;
        candidate.surfaces << QString::fromUtf8(node->surface, node->length);
        candidate.features << QString::fromUtf8(node->feature);
        candidate.posids << node->posid;
        candidate.hasUnknown |= node->stat == MECAB_UNK_NODE;
    }
    return candidate;
}

// A longer-token path may also select a different dictionary entry for a
// token whose character span did not change.  That is unrelated to joining
// the boundary and can corrupt a correct reading; for example:
//   best: 下 + に + 隠れ(カクレ)
//   long: 下に     + 隠れ(ガクレ)
// Keep auditing such paths, but never adopt them as a long-token correction.
bool preservesSharedTokenReadings(const Candidate& best, const Candidate& candidate)
{
    QHash<QString, QString> bestReadings;
    int offset = 0;
    for (int i = 0; i < best.surfaces.size(); ++i) {
        const QString& surface = best.surfaces[i];
        const int end = offset + surface.size();
        const QString key = QStringLiteral("%1:%2:%3").arg(offset).arg(end).arg(surface);
        bestReadings.insert(key, KanaConverter::extractKanaFromFeature(best.features.value(i)));
        offset = end;
    }

    offset = 0;
    for (int i = 0; i < candidate.surfaces.size(); ++i) {
        const QString& surface = candidate.surfaces[i];
        const int end = offset + surface.size();
        const QString key = QStringLiteral("%1:%2:%3").arg(offset).arg(end).arg(surface);
        const auto it = bestReadings.constFind(key);
        if (it != bestReadings.cend()) {
            const QString candidateReading =
                KanaConverter::extractKanaFromFeature(candidate.features.value(i));
            if (!it.value().isEmpty() && !candidateReading.isEmpty()
                && it.value() != candidateReading) {
                return false;
            }
        }
        offset = end;
    }
    return true;
}

} // namespace

LongTokenNBestResult selectLongTokenNBest(const QString& rawText,
                                         int candidateCount,
                                         long maxCostDelta)
{
    LongTokenNBestResult result;
    if (rawText.isEmpty() || candidateCount < 2) return result;

    auto& wrapper = MecabDllWrapper::instance();
    if (!wrapper.isLoaded()) return result;
    mecab_model_t* model = wrapper.getSharedModel();
    if (!model) return result;
    mecab_t* tagger = wrapper.createTagger(model);
    mecab_lattice_t* lattice = wrapper.createLattice(model);
    if (!tagger || !lattice) {
        if (lattice) wrapper.destroyLattice(lattice);
        if (tagger) wrapper.destroyTagger(tagger);
        return result;
    }

    const QByteArray utf8 = rawText.toUtf8();
    wrapper.setSentence(lattice, utf8.constData());
    wrapper.latticeSetRequestType(lattice, MECAB_NBEST);
    wrapper.parseLattice(tagger, lattice);

    Candidate best;
    Candidate selected;
    Candidate longest;
    Candidate splitCompetitor;
    bool hasSplitCompetitor = false;
    bool sawAlternative = false;
    bool sawWithinCost = false;
    QVector<Candidate> allCandidates;
    for (int rank = 0; rank < candidateCount; ++rank) {
        Candidate candidate = readCandidate(wrapper, model, lattice);
        if (candidate.surfaces.isEmpty()) break;
        allCandidates.append(candidate);
        if (rank == 0) {
            best = candidate;
            selected = candidate;
            longest = candidate;
            result.bestCost = candidate.cost;
            result.originalSurfaces = candidate.surfaces;
        } else if (!candidate.hasUnknown
                   && candidate.surfaces.join(QString()) == best.surfaces.join(QString())) {
            sawAlternative = true;
            if (candidate.cost - best.cost > maxCostDelta) {
                if (!wrapper.latticeNext(lattice)) break;
                continue;
            }
            sawWithinCost = true;
            if (compareLeftmostLongest(candidate.surfaces, longest.surfaces) > 0) {
                longest = candidate;
            }
            if (preservesSharedTokenReadings(best, candidate)
                && compareLeftmostLongest(candidate.surfaces, selected.surfaces) > 0) {
                selected = candidate;
            }
        }
        if (!wrapper.latticeNext(lattice)) break;
    }

    // コスト範囲外も含む全N-bestから最も長語化した経路を選び、その経路より
    // 細かい分割の最安候補と比較する。これが辞書コスト調整の監査材料になる。
    longest = best;
    const QString joinedSurface = best.surfaces.join(QString());
    for (const Candidate& candidate : allCandidates) {
        if (candidate.hasUnknown || candidate.surfaces.join(QString()) != joinedSurface) continue;
        if (compareLeftmostLongest(candidate.surfaces, longest.surfaces) > 0) {
            longest = candidate;
        }
    }
    for (const Candidate& candidate : allCandidates) {
        if (candidate.hasUnknown || candidate.surfaces.join(QString()) != joinedSurface) continue;
        if (compareLeftmostLongest(candidate.surfaces, longest.surfaces) >= 0) continue;
        if (!hasSplitCompetitor || candidate.cost < splitCompetitor.cost) {
            splitCompetitor = candidate;
            hasSplitCompetitor = true;
        }
    }
    if (hasSplitCompetitor) {
        result.auditAvailable = true;
        result.bestIsLongest = (best.surfaces == longest.surfaces);
        result.longestCost = longest.cost;
        result.splitCost = splitCompetitor.cost;
        result.longestSurfaces = longest.surfaces;
        result.splitSurfaces = splitCompetitor.surfaces;
    }

    wrapper.destroyLattice(lattice);
    wrapper.destroyTagger(tagger);

    if (selected.surfaces == best.surfaces) {
        result.outcome = !sawAlternative
            ? LongTokenNBestResult::Outcome::NoAlternative
            : (!sawWithinCost ? LongTokenNBestResult::Outcome::CostRange
                              : LongTokenNBestResult::Outcome::NoLengthGain);
        return result;
    }
    result.adopted = true;
    result.outcome = LongTokenNBestResult::Outcome::Adopted;
    result.adoptedCost = selected.cost;
    result.surfaces = selected.surfaces;
    result.posids = selected.posids;
    for (int i = 0; i < selected.features.size(); ++i) {
        const QString& feature = selected.features[i];
        QString reading = KanaConverter::extractKanaFromFeature(feature);
        if (reading.isEmpty()) reading = selected.surfaces.value(i);
        QString base = KanaConverter::extractBaseFormFromFeature(feature);
        if (base.isEmpty() || base == QStringLiteral("*")) base = selected.surfaces.value(i);
        result.readings << reading;
        result.baseForms << base;
    }
    return result;
}
