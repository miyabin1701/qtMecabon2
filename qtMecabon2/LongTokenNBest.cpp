#include "LongTokenNBest.h"

#include "KanaConverter.h"
#include "MecabDllWrapper.h"

#include <QRegularExpression>

namespace {

struct Candidate {
    QStringList surfaces;
    QStringList features;
    QVector<unsigned short> posids;
    long cost = 0;
    bool hasUnknown = false;
};

long lengthScore(const QStringList& surfaces)
{
    long score = 0;
    static const QRegularExpression japanese(QStringLiteral("[一-龯々〆ヵヶぁ-んァ-ヶ]"));
    for (const QString& surface : surfaces) {
        if (!surface.contains(japanese)) continue;
        const long length = surface.size();
        score += length * length;
    }
    return score;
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
    long selectedScore = 0;
    bool sawAlternative = false;
    bool sawWithinCost = false;
    for (int rank = 0; rank < candidateCount; ++rank) {
        Candidate candidate = readCandidate(wrapper, model, lattice);
        if (candidate.surfaces.isEmpty()) break;
        if (rank == 0) {
            best = candidate;
            selected = candidate;
            selectedScore = lengthScore(candidate.surfaces);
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
            const long score = lengthScore(candidate.surfaces);
            // 長さスコアが増え、かつトークン数も増えない場合だけ採用する。
            // 同数・同長の境界移動（一+足先 / 一足+先）は判断材料がないため触らない。
            if (score > selectedScore
                && candidate.surfaces.size() <= selected.surfaces.size()) {
                selected = candidate;
                selectedScore = score;
            }
        }
        if (!wrapper.latticeNext(lattice)) break;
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
