#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

struct LongTokenNBestResult {
    bool adopted = false;
    long bestCost = 0;
    long adoptedCost = 0;
    QStringList originalSurfaces;
    QStringList surfaces;
    QStringList readings;
    QStringList baseForms;
    QVector<unsigned short> posids;
};

// MeCab 1-best と表層連結が同じ N-best 経路のうち、近接コスト範囲内で
// より少ない（長い）既知語トークンへまとめられる経路だけを返す。
LongTokenNBestResult selectLongTokenNBest(const QString& rawText,
                                         int candidateCount = 20,
                                         long maxCostDelta = 1500);
