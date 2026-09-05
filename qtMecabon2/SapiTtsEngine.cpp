#include "SapiTtsEngine.h"
#include "profilemanager.h"  // SapiSetting を取得
//#include "SkipMuonWave.h"     // 無音カット関数（前バージョンのコード）
// 3. Windows / COM 系（順序重要）
#include <mmsystem.h>
#include <sapi.h>
//#define INITGUID
//#define _SAPI_VER 0x050a
#define DEFINE_SAPI_HELPER_FUNCTIONS
#pragma warning(push)
#pragma warning(disable: 4996)
#include <sphelper.h>
#pragma warning(pop)
#include <atlbase.h>
#include <comdef.h>

// 4. Qtヘッダー
#include <QDebug>
#include <QBuffer>

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "sapi.lib")

SapiTtsEngine::SapiTtsEngine() = default;

SapiTtsEngine::~SapiTtsEngine() = default;

bool SapiTtsEngine::initialize() {
    initialized = true;  // 今回は何も初期化処理が不要な前提
    return true;
}

#if 0
HRESULT SPBindToStream(
    IStream* pStream,
    SPFILEMODE eMode,
    ISpStream** ppStream,
    const GUID* rguidFormatId = &SPDFID_WaveFormatEx,
    const WAVEFORMATEX* pWaveFormatEx = nullptr)
{
    if (!pStream || !ppStream)
        return E_INVALIDARG;

    CComPtr<ISpStream> cpStream;
    HRESULT hr = cpStream.CoCreateInstance(CLSID_SpStream);  // ← 必ず生成
    if (SUCCEEDED(hr)) {
    hr = static_cast<SpStream*>(cpStream.p)->BindToStream(pStream, &SPDFID_WaveFormatEx, pWaveFormatEx, eMode);        if (SUCCEEDED(hr)) {
            *ppStream = cpStream.Detach();  // 呼び出し側が解放するため Detach
        }
    }
    return hr;
}
#endif

#if 0
bool SapiTtsEngine::synthesize(const QString &kanaText, QString &normalizedKanaText, QByteArray &wavData) {
    if (!initialized) return false;

//    const SettingValues& settings = ProfileManager::instance().settings();
    auto &sapi = ProfileManager::instance().settings().sapi;

    CComPtr<ISpVoice> cpVoice;
    if (FAILED(cpVoice.CoCreateInstance(CLSID_SpVoice))) return false;

    CComPtr<ISpStream> cpStream;
    CComPtr<IStream> cpBaseStream;

    // メモリWAVストリーム作成
    if (FAILED(CreateStreamOnHGlobal(NULL, TRUE, &cpBaseStream))) return false;

    WAVEFORMATEX format = { WAVE_FORMAT_PCM, 1, 24000, 24000 * 2, 2, 16, 0 };
//    if (FAILED(SpBindToFile(cpBaseStream, SPFM_CREATE_ALWAYS, &cpStream, &format))) return false;
//	CComPtr<ISpStream> cpStream;  // ← こっちが正しい型
//	CComPtr<IStream> cpWavStream;
//	IStream* pRawStream = nullptr;
	HRESULT hr = SPBindToFile(
//		L"out.wav", SPFM_CREATE_ALWAYS, &cpWavStream.p,
		L"out.wav", SPFM_CREATE_ALWAYS, &cpStream.p,
		&SPDFID_WaveFormatEx, nullptr
	);
//	if (SUCCEEDED(hr)) {
//		cpWavStream.Attach(pRawStream);
//	}
	cpVoice->SetRate(sapi.rate);
    cpVoice->SetVolume(sapi.volume);

    if (!sapi.voiceName.isEmpty()) {
        CComPtr<ISpObjectToken> cpToken;
        SpFindBestToken(SPCAT_VOICES, QString("Name=%1").arg(sapi.voiceName).toStdWString().c_str(), NULL, &cpToken);
        if (cpToken) cpVoice->SetVoice(cpToken);
    }

    cpVoice->SetOutput(cpStream, TRUE);
    cpVoice->Speak(kanaText.toStdWString().c_str(), SPF_IS_XML, nullptr);
    cpVoice->WaitUntilDone(INFINITE);

    // WAVデータ取得
    HGLOBAL hGlobal = nullptr;
    GetHGlobalFromStream(cpBaseStream, &hGlobal);
    if (!hGlobal) return false;

    DWORD cbSize = GlobalSize(hGlobal);
    LPSTR pData = static_cast<LPSTR>(GlobalLock(hGlobal));
    if (!pData) return false;

    DWORD trimmedSize = cbSize;
    LPSTR trimmedData = skipMuonWave(24000, 2, pData, &trimmedSize, sapi.muonZan);

    wavData = QByteArray(trimmedData, trimmedSize);

    GlobalUnlock(hGlobal);
    return true;
}
#else
bool SapiTtsEngine::synthesize(const QString &kanaText, QString &normalizedKanaText, QByteArray &wavData) {
    if (!initialized) return false;

    const auto &sapi = ProfileManager::instance().settings().sapi;

    CComPtr<ISpVoice> cpVoice;
    if (FAILED(cpVoice.CoCreateInstance(CLSID_SpVoice)))
        return false;

    // メモリストリーム作成
    CComPtr<IStream> cpBaseStream;
    if (FAILED(CreateStreamOnHGlobal(NULL, TRUE, &cpBaseStream)))
        return false;

    // WAVEFORMATEX 設定
    WAVEFORMATEX format = { WAVE_FORMAT_PCM, 1, 24000, 24000 * 2, 2, 16, 0 };

    // ISpStream のインスタンス作成
    CComPtr<ISpStream> cpStream;
    if (FAILED(cpStream.CoCreateInstance(CLSID_SpStream)))
        return false;

    // メモリストリームとフォーマットをバインド
    if (FAILED(cpStream->SetBaseStream(cpBaseStream, SPDFID_WaveFormatEx, &format)))
        return false;

    // 音声出力先をストリームに設定
    if (FAILED(cpVoice->SetOutput(cpStream, TRUE)))
        return false;

    // 音声設定
    cpVoice->SetRate(sapi.rate);
    cpVoice->SetVolume(sapi.volume);

    // 話者選択
    if (!sapi.voiceName.isEmpty()) {
        CComPtr<ISpObjectToken> cpToken;
        SpFindBestToken(SPCAT_VOICES,
                        QString("Name=%1").arg(sapi.voiceName).toStdWString().c_str(),
                        NULL, &cpToken);
        if (cpToken) cpVoice->SetVoice(cpToken);
    }

    // 音声合成を実行
    const auto kanaWStr = kanaText.toStdWString();
    if (FAILED(cpVoice->Speak(kanaWStr.c_str(), SPF_DEFAULT, nullptr)))
        return false;

    // メモリ内容を取得
    HGLOBAL hGlobal = NULL;
    if (FAILED(GetHGlobalFromStream(cpBaseStream, &hGlobal)))
        return false;

    DWORD dwSize = GlobalSize(hGlobal);
    LPSTR pData = static_cast<LPSTR>(GlobalLock(hGlobal));
    if (!pData) return false;

    // 無音カット処理（muonZan ms残す）
    DWORD trimmedSize = dwSize;
    LPSTR trimmedData = skipMuonWave(24000, 2, pData, &trimmedSize, sapi.muonZan);

    // QByteArray にコピー
    wavData = QByteArray(trimmedData, trimmedSize);

    GlobalUnlock(hGlobal);
    return true;
}

#endif

LPSTR SapiTtsEngine::skipMuonWave(int sps, int byteps, LPSTR pSrc, DWORD *cbWave, int muonZan) {
    if (muonZan >= 1000 || muonZan <= 0) return pSrc;

    DWORD AftMuon = sps / (1000 / muonZan);
    DWORD cw, cu;

    if (byteps == 2) {
        WORD* pw = ((WORD*)(pSrc + *cbWave)) - 1;
        for (cu = cw = *cbWave / 2; *pw == 0 && cw > 0; pw--) cw--;
        if ((cu - cw) > AftMuon) {
            cw += AftMuon;
            *cbWave = cw * 2;
        }
    }
    else if (byteps == 4) {
        DWORD* pd = ((DWORD*)(pSrc + *cbWave)) - 1;
        for (cu = cw = *cbWave / 4; *pd == 0 && cw > 0; pd--) cw--;
        if ((cu - cw) > AftMuon) {
            cw += AftMuon;
            *cbWave = cw * 4;
        }
    }
    else if (byteps == 1) {
        BYTE* pb = ((BYTE*)(pSrc + *cbWave)) - 1;
        for (cu = cw = *cbWave; *pb == 0 && cw > 0; pb--) cw--;
        if ((cu - cw) > AftMuon) {
            cw += AftMuon;
            *cbWave = cw;
        }
    }

    return pSrc;
}

