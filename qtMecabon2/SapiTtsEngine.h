#pragma once

#include "AbstractTtsEngine.h"  // 純粋仮想基底クラス
#include <windows.h>
#include <QString>
#include <QByteArray>

class SapiTtsEngine : public AbstractTtsEngine {
public:
    SapiTtsEngine();
    ~SapiTtsEngine();

    bool initialize();
//    bool initialize() override;
    bool synthesize(const QString &kanaText, QString &normalizedKanaText, QByteArray &wavData);
//    bool synthesize(const QString &kanaText, QString &normalizedKanaText, QByteArray &wavData) override;

private:
    bool initialized = false;
    LPSTR skipMuonWave(int sps, int byteps, LPSTR pSrc, DWORD *cbWave, int muonZan);
};
