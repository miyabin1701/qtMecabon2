#include "VoiceVoxApiSwitch.h"

#if OLDVOICEVOXversionNo

#ifndef VOICEVOXTTSENGINE_H
#define VOICEVOXTTSENGINE_H

#include "AbstractTtsEngine.h"
#include "voicevox_core.h"
#include <cstdint>
#include <QLibrary>
#include <QString>
#include <QByteArray>

class VoiceVoxTtsEngine : public AbstractTtsEngine {
public:
//    VoiceVoxTtsEngine(const QString& dllPath, int speakerId);
	explicit VoiceVoxTtsEngine();
    ~VoiceVoxTtsEngine();

//	bool synthesize(const QString& text, QString& vvoxKana, QByteArray& outWav);
	bool synthesize(const QString& text, QString& vvoxKana, QByteArray& outWav) override;
//    bool synthesize(const QString& kanaText, QByteArray& wavData) override;

private:
    bool loadVoiceVoxCore();
    void unloadVoiceVoxCore();
    bool ensureModelLoaded(uint32_t speakerId);

    bool initialized = false;
private:
    QString dllPath;

    QLibrary dll;
    int speakerId;
	uint32_t loadedSpeakerId;

    // 関数ポインタ定義
#if 0
    typedef VoicevoxResultCode (*InitializeFn)(VoicevoxInitializeOptions);
    using VoicevoxResultCode (*LoadModelFn)(uint32_t);
    typedef bool (*IsModelLoadedFn)(uint32_t);
    typedef VoicevoxAudioQueryOptions (*MakeAudioQueryOptionsFn)();
    typedef VoicevoxSynthesisOptions (*MakeSynthesisOptionsFn)();
    typedef VoicevoxResultCode (*AudioQueryFn)(const char*, uint32_t, VoicevoxAudioQueryOptions, char**);
    typedef void (*FreeAudioQueryFn)(char*);
    typedef VoicevoxResultCode (*SynthesisFn)(const char*, uint32_t, VoicevoxSynthesisOptions, uintptr_t*, uint8_t**);
    typedef void (*FreeWavFn)(uint8_t*);
    typedef void (*FinalizeFn)();
#else
	using InitializeFn		= VoicevoxResultCode (*)(VoicevoxInitializeOptions);
//	using InitializeFn     = VoicevoxResultCode (*)(bool);
	using FinalizeFn       = void (*)(void);
	using LoadModelFn      = VoicevoxResultCode (*)(uint32_t);
	using IsModelLoadedFn  = bool (*)(uint32_t);
//	using AudioQueryFn     = VoicevoxResultCode (*)(const char*, uint32_t, int, bool, char**, char**);
	using AudioQueryFn		= VoicevoxResultCode (*)(const char*, uint32_t, VoicevoxAudioQueryOptions, char**);
	using SynthesisFn		= VoicevoxResultCode (*)(const char*, uint32_t, VoicevoxSynthesisOptions, uint8_t**, size_t*);
//	using SynthesisFn      = VoicevoxResultCode (*)(const char*, uint32_t, int, bool, uint8_t**, size_t*, char**);
	using FreeWavFn        = void (*)(uint8_t*);
	using FreeJsonFn       = void (*)(char*);
	using MakeAudioQueryOptionsFn = VoicevoxAudioQueryOptions (*)();
	using MakeSynthesisOptionsFn  = VoicevoxSynthesisOptions (*)();

	using FreeAudioQueryFn        = void (*)(char*);
#endif
    // 関数ポインタ
	InitializeFn initializeFn = nullptr;
	LoadModelFn loadModelFn = nullptr;
	IsModelLoadedFn isModelLoadedFn = nullptr;
	MakeAudioQueryOptionsFn makeDefaultAudioQueryOptionsFn = nullptr;
	MakeSynthesisOptionsFn makeDefaultSynthesisOptionsFn = nullptr;
	AudioQueryFn audioQueryFn = nullptr;
	FreeAudioQueryFn freeAudioQueryJsonFn = nullptr;
	SynthesisFn synthesisFn = nullptr;
	FreeWavFn freeWavFn = nullptr;
	FinalizeFn finalizeFn = nullptr;
};

#endif // VOICEVOXTTSENGINE_H

#else

#ifndef VOICEVOXTTSENGINE_H
#define VOICEVOXTTSENGINE_H

#include "AbstractTtsEngine.h"
#include "VoiceVoxCoreWrapper.h"
#include <QString>
#include <QByteArray>

class VoiceVoxTtsEngine : public AbstractTtsEngine {
public:
    explicit VoiceVoxTtsEngine();
    ~VoiceVoxTtsEngine();

    bool synthesize(const QString& text, QString& vvoxKana, QByteArray& outWav) override;

    // 実験用: AquesTalk風記法（カナ＋'/_ アクセント記号）を直接VoiceVoxへ渡して合成する。
    // create_audio_query（テキスト入力）ではなく create_audio_query_from_kana を使うため、
    // VoiceVox自身の再アクセント推定を経由せず、渡したアクセント記号がそのまま使われる。
    bool synthesizeFromKana(const QString& kanaText, QString& vvoxKana, QByteArray& outWav);

private:
    bool initialized = false;
    int speakerId = 0;
};

#endif // VOICEVOXTTSENGINE_H

#endif
