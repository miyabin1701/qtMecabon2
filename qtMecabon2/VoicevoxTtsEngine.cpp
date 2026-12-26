#include "VoiceVoxApiSwitch.h"

#if OLDVOICEVOXversionNo

// VoiceVoxTtsEngine.cpp
#include "VoiceVoxTtsEngine.h"
#include "ProfileManager.h"
#include "VoiceVoxCoreWrapper.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDebug>

VoiceVoxTtsEngine::VoiceVoxTtsEngine()
{
    initialized = VoiceVoxCoreWrapper::instance().ensureInitialized();
}

VoiceVoxTtsEngine::~VoiceVoxTtsEngine() {
    unloadVoiceVoxCore();
}

bool VoiceVoxTtsEngine::loadVoiceVoxCore() {
    if (!dll.load()) {
        qWarning() << "[VoiceVox] DLL load failed:" << dll.errorString();
        return false;
    }

    initializeFn = reinterpret_cast<InitializeFn>(dll.resolve("voicevox_initialize"));
    loadModelFn = reinterpret_cast<LoadModelFn>(dll.resolve("voicevox_load_model"));
    isModelLoadedFn = reinterpret_cast<IsModelLoadedFn>(dll.resolve("voicevox_is_model_loaded"));
    makeDefaultAudioQueryOptionsFn = reinterpret_cast<MakeAudioQueryOptionsFn>(dll.resolve("voicevox_make_default_audio_query_options"));
    makeDefaultSynthesisOptionsFn = reinterpret_cast<MakeSynthesisOptionsFn>(dll.resolve("voicevox_make_default_synthesis_options"));
    audioQueryFn = reinterpret_cast<AudioQueryFn>(dll.resolve("voicevox_audio_query"));
    freeAudioQueryJsonFn = reinterpret_cast<FreeAudioQueryFn>(dll.resolve("voicevox_audio_query_json_free"));
    synthesisFn = reinterpret_cast<SynthesisFn>(dll.resolve("voicevox_synthesis"));
    freeWavFn = reinterpret_cast<FreeWavFn>(dll.resolve("voicevox_wav_free"));
    finalizeFn = reinterpret_cast<FinalizeFn>(dll.resolve("voicevox_finalize"));

    if (!initializeFn || !loadModelFn || makeDefaultAudioQueryOptionsFn || makeDefaultSynthesisOptionsFn ||
		audioQueryFn || !freeAudioQueryJsonFn || !synthesisFn || !freeWavFn || !finalizeFn) {
        qWarning() << "[VoiceVox] Symbol resolution failed";
        return false;
    }

    const auto& vvox = ProfileManager::instance().settings().vvox;
	VoicevoxInitializeOptions options;
	options.acceleration_mode = vvox.useGpu ? VOICEVOX_ACCELERATION_MODE_GPU : VOICEVOX_ACCELERATION_MODE_CPU;
    options.cpu_num_threads = 0;
    options.load_all_models = false;
    options.open_jtalk_dict_dir = "open_jtalk_dic_utf_8";

    if (initializeFn(options) != VOICEVOX_RESULT_OK) {
        qWarning() << "[VoiceVox] Initialization failed";
        return false;
    }

    initialized = true;
    return true;
}

void VoiceVoxTtsEngine::unloadVoiceVoxCore() {
    if (initialized && finalizeFn)
        finalizeFn();

    dll.unload();
    initialized = false;
    loadedSpeakerId = static_cast<uint32_t>(-1);

    initializeFn = nullptr;
    loadModelFn = nullptr;
    isModelLoadedFn = nullptr;
    makeDefaultAudioQueryOptionsFn = nullptr;
    makeDefaultSynthesisOptionsFn = nullptr;
    audioQueryFn = nullptr;
    freeAudioQueryJsonFn = nullptr;
    synthesisFn = nullptr;
    freeWavFn = nullptr;
    finalizeFn = nullptr;
}

bool VoiceVoxTtsEngine::ensureModelLoaded(uint32_t speakerId) {
    if (!isModelLoadedFn || !loadModelFn)
        return false;

    if (loadedSpeakerId == speakerId)
        return true;

    if (!isModelLoadedFn(speakerId)) {
        VoicevoxResultCode result = loadModelFn(speakerId);
        if (result != VOICEVOX_RESULT_OK) {
            qWarning() << "[VoiceVox] model load failed for speaker" << speakerId;
            return false;
        }
    }

    loadedSpeakerId = speakerId;
    return true;
}

bool VoiceVoxTtsEngine::synthesize(const QString& text, QString& vvoxKana, QByteArray& wavData) {
//bool VoiceVoxTtsEngine::synthesize(const QString& kanaText, QByteArray& wavData) {
    // --- DLLロードチェックと初期化 ---
    VoiceVoxCoreWrapper& wrapper = VoiceVoxCoreWrapper::instance();
	if (!wrapper.ensureInitialized()) {
		qWarning() << "VoiceVoxCoreWrapper: Failed to load DLL at startup";
		return false;
	}
	auto settings = ProfileManager::instance().settings();
	int speakerId = ProfileManager::instance().settings().vvox.speakerId;
	bool useGpu = ProfileManager::instance().settings().vvox.useGpu;
	if (!wrapper.initialize(speakerId, useGpu)) {
//	if (!wrapper.initialize(-1, useGpu)) {
		qWarning() << "VoiceVoxCoreWrapper: Failed to initialize voicevox-core";
		return false;
	}

    QByteArray kanaUtf8 = text.toUtf8();
    char* queryJson = nullptr;

    auto queryOpts = wrapper.makeAudioQueryOpts();
    int result = wrapper.audioQuery(kanaUtf8.constData(), settings.vvox.speakerId, queryOpts, &queryJson);
    if (result != VOICEVOX_RESULT_OK) {
        qWarning() << "[VoiceVox] audio_query failed";
		return false;
    }

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(QByteArray(queryJson), &err);
    wrapper.freeCString(queryJson);
    if (err.error != QJsonParseError::NoError) {
        qWarning() << "[VoiceVox] JSON parse error:" << err.errorString();
        return false;
    }

// "kana" フィールドを抽出
	QJsonObject obj = doc.object();
	if (obj.contains("kana")) {
		vvoxKana = obj["kana"].toString();
	} else {
		qWarning() << "[VoiceVox] 'kana' field not found in audio_query.";
		vvoxKana.clear();  // 空にしておく
	}

#if 1
#if 0
//    QJsonObject	obj	=	doc.object();
	obj["volume_scale"]		=	settings.vvox.volume;
	obj["speed_scale"]		=	obj["speed_scale"].toDouble() * settings.vvox.speed;
	obj["pitch_scale"]		=	settings.vvox.pitch;
	obj["intonation_scale"]	=	settings.vvox.intonation;
#else
	obj["volume_scale"]       = obj["volume_scale"].toDouble()       * settings.vvox.volume;
	obj["speed_scale"]        = obj["speed_scale"].toDouble()        * settings.vvox.speed;
	obj["pitch_scale"]        = obj["pitch_scale"].toDouble()        + settings.vvox.pitch; // 加算の方が自然（±対応）
//	obj["intonation_scale"]   = obj["intonation_scale"].toDouble()   * settings.vvox.intonation;
//	obj["pre_phoneme_length"]  = obj["pre_phoneme_length"].toDouble()  * settings.vvox.prePhonemeLength;
//	obj["post_phoneme_length"] = obj["post_phoneme_length"].toDouble() * settings.vvox.postPhonemeLength;
#endif

    QJsonArray phrases = obj["accent_phrases"].toArray();
    for (int i = 0; i < phrases.size(); ++i) {
        QJsonObject phr = phrases[i].toObject();
        if (phr.contains("pause_mora")) {
            QJsonObject mora = phr["pause_mora"].toObject();
            if (mora.contains("vowel_length")) {
                mora["vowel_length"] = mora["vowel_length"].toDouble() * settings.vvox.intonation;
                phr["pause_mora"] = mora;
            }
        }
        phrases[i] = phr;
    }
    obj["accent_phrases"] = phrases;
#endif

    QJsonDocument modifiedDoc(obj);
    QByteArray modifiedJson = modifiedDoc.toJson(QJsonDocument::Compact);

    uintptr_t wavSize = 0;
    uint8_t* wavPtr = nullptr;

    auto synOpts = wrapper.makeSynthesisOpts();
    int synResult = wrapper.synthesis(modifiedJson.constData(), settings.vvox.speakerId, synOpts, &wavSize, &wavPtr);
    if (synResult != VOICEVOX_RESULT_OK) {
        qWarning() << "[VoiceVox] synthesis failed";
        return false;
    }

    wavData = QByteArray(reinterpret_cast<const char*>(wavPtr), static_cast<int>(wavSize));
	wrapper.freeWav(wavPtr);
   return true;
}

#else
// ==================== 新バージョンAPI (0.16.4系) ====================
#include "VoiceVoxTtsEngine.h"
#include "ProfileManager.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDebug>
#include <QRegularExpression>
#include <utility>
#include "Globals.h"
#include "TtsStallTrace.h"

VoiceVoxTtsEngine::VoiceVoxTtsEngine() {
    initialized = VoiceVoxCoreWrapper::instance().ensureInitialized();
}

VoiceVoxTtsEngine::~VoiceVoxTtsEngine() {
    // Finalization is handled inside the wrapper if needed
}

bool VoiceVoxTtsEngine::synthesize(const QString& text, QString& vvoxKana, QByteArray& wavData) {
    VoiceVoxCoreWrapper& wrapper = VoiceVoxCoreWrapper::instance();
    auto settings = ProfileManager::instance().settings();
    int speakerId = settings.vvox.speakerId;
    bool useGpu = settings.vvox.useGpu;

    TtsStallTrace::updateCurrentStage(QStringLiteral("voicevox-initialize-text"));
    if (!wrapper.initialize(speakerId, useGpu)) {
        qWarning() << "VoiceVoxCoreWrapper: Failed to initialize";
        return false;
    }

    QByteArray kanaUtf8 = text.toUtf8();
    char* queryJson = nullptr;

    // 0.16.x: audioQuery に options パラメータ無し
    TtsStallTrace::updateCurrentStage(QStringLiteral("voicevox-audio-query-text"), text.left(80));
    int result = wrapper.audioQuery(kanaUtf8.constData(), speakerId, &queryJson);
    if (result != VOICEVOX_RESULT_OK) {
        qWarning() << "[VoiceVox] audio_query failed";
        return false;
    }

    TtsStallTrace::updateCurrentStage(QStringLiteral("voicevox-json-parse-text"));
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(QByteArray(queryJson), &err);
    wrapper.freeCString(queryJson);

    if (err.error != QJsonParseError::NoError) {
        qWarning() << "[VoiceVox] JSON parse error:" << err.errorString();
        return false;
    }

    QJsonObject obj = doc.object();
    if (obj.contains("kana")) {
        vvoxKana = obj["kana"].toString();
    } else {
        qWarning() << "[VoiceVox] 'kana' field not found.";
        vvoxKana.clear();
    }

    // ★ VOICEVOXのAudioQueryスキーマは、accent_phrases配列や、その内側のmora/
    //   pause_mora/vowel_length等はsnake_caseだが、トップレベルのスケール系
    //   フィールド（speedScale/pitchScale/volumeScale/intonationScale/
    //   prePhonemeLength/postPhonemeLength/outputSamplingRate）はcamelCaseという
    //   混在規則になっている（voicevox_core_new.hのvoicevox_audio_query_validate
    //   説明コメント内`speedScale`/`volumeScale`/`prePhonemeLength`等の表記で確認）。
    //   以前はここで誤ってsnake_case（speed_scale等）のキーを設定しており、実際に
    //   参照される"speedScale"等とは別の無意味なキーを追加するだけで、速度/ピッチ/
    //   音量の変更がVoiceVox側に一切反映されていなかった（無音＝pause_mora.vowel_length
    //   は元々ネストされたsnake_caseで正しかったため、そこだけは効いていた）。
#if VOICEVOX14
    // 旧バージョン(0.14系以前?)のsnake_case命名。現在のcore.dllでは無効なキーに
    // なるため通常はコンパイルされない（VoiceVoxApiSwitch.hのVOICEVOX14参照）。
    obj["volume_scale"]     = obj["volume_scale"].toDouble()     * settings.vvox.volume;
    obj["speed_scale"]      = obj["speed_scale"].toDouble()      * settings.vvox.speed;
    obj["pitch_scale"]      = obj["pitch_scale"].toDouble()      + settings.vvox.pitch;
#else
    obj["volumeScale"]      = obj["volumeScale"].toDouble()      * settings.vvox.volume;
    obj["speedScale"]       = obj["speedScale"].toDouble()       * settings.vvox.speed;
    obj["pitchScale"]       = obj["pitchScale"].toDouble()       + settings.vvox.pitch;
#endif

    QJsonArray phrases = obj["accent_phrases"].toArray();
    for (int i = 0; i < phrases.size(); ++i) {
        QJsonObject phr = phrases[i].toObject();
        if (phr.contains("pause_mora")) {
            QJsonObject mora = phr["pause_mora"].toObject();
            if (mora.contains("vowel_length")) {
                mora["vowel_length"] = mora["vowel_length"].toDouble() * settings.vvox.intonation;
                phr["pause_mora"] = mora;
            }
        }
        phrases[i] = phr;
    }
    obj["accent_phrases"] = phrases;

    QJsonDocument modifiedDoc(obj);
    QByteArray modifiedJson = modifiedDoc.toJson(QJsonDocument::Compact);

    uintptr_t wavSize = 0;
    uint8_t* wavPtr = nullptr;
    auto synOpts = wrapper.makeSynthesisOpts();
    TtsStallTrace::updateCurrentStage(QStringLiteral("voicevox-synthesis-text"));
    int synResult = wrapper.synthesis(modifiedJson.constData(), speakerId, synOpts, &wavSize, &wavPtr);
    if (synResult != VOICEVOX_RESULT_OK) {
        qWarning() << "[VoiceVox] synthesis failed";
        return false;
    }

    TtsStallTrace::updateCurrentStage(QStringLiteral("voicevox-copy-wav-text"));
    wavData = QByteArray(reinterpret_cast<const char*>(wavPtr), static_cast<int>(wavSize));
    wrapper.freeWav(wavPtr);
    return true;
}

// 実験用: AquesTalk風記法をそのままVoiceVoxへ渡す（create_audio_query_from_kana経由）
bool VoiceVoxTtsEngine::synthesizeFromKana(const QString& kanaText, QString& vvoxKana, QByteArray& wavData) {
    VoiceVoxCoreWrapper& wrapper = VoiceVoxCoreWrapper::instance();
    auto settings = ProfileManager::instance().settings();
    int speakerId = settings.vvox.speakerId;
    bool useGpu = settings.vvox.useGpu;

    TtsStallTrace::updateCurrentStage(QStringLiteral("voicevox-initialize-kana"));
    if (!wrapper.initialize(speakerId, useGpu)) {
        qWarning() << "VoiceVoxCoreWrapper: Failed to initialize";
        return false;
    }

    // 補正後カナはトークンをスペース区切りで保持しているが、
    // AquesTalk風記法はアクセント句区切りに "/" を使う（スペース非対応）。
    QString kana = kanaText.trimmed();
    kana.replace(QRegularExpression("\\s+"), QStringLiteral("/"));

    // 分かち書きで句読点が独立トークンになっていると、上の空白変換により
    // 「ミタイ/、」のような並びになる。VOICEVOX の kana 文法では句読点の
    // 直前にアクセント句区切りを置けないため、句読点へ隣接する / は除去する。
    // 句読点自体は残し、VOICEVOX 側の通常のポーズ解釈に渡す。
    kana.replace(QRegularExpression(QStringLiteral("/+(?=[、。？！])")), QString());
    kana.replace(QRegularExpression(QStringLiteral("(?<=[、。？！])/+")), QString());

    // 小書き母音が単独アクセント句になるとVoiceVoxのkanaパーサーが
    // result=13を返す（例: "/ァ'/", "/ェ'"）。句内の「ファ」「シェ」等は
    // 正しい複合モーラなので触らず、マーカーを除く本文が1文字だけの句に限定して
    // 通常サイズへ直す。
    static const std::pair<QChar, QChar> standaloneSmallVowels[] = {
        {u'ァ', u'ア'}, {u'ィ', u'イ'}, {u'ゥ', u'ウ'},
        {u'ェ', u'エ'}, {u'ォ', u'オ'},
    };
    for (const auto& vowel : standaloneSmallVowels) {
        const QString pattern = QStringLiteral("(^|/)(_?)%1(')(?=/|$)").arg(vowel.first);
        const QString replacement = QStringLiteral("\\1\\2%1\\3").arg(vowel.second);
        kana.replace(QRegularExpression(pattern), replacement);
    }

    QByteArray kanaUtf8 = kana.toUtf8();
    char* queryJson = nullptr;

    TtsStallTrace::updateCurrentStage(QStringLiteral("voicevox-audio-query-kana"), kana.left(80));
    int result = wrapper.audioQueryFromKana(kanaUtf8.constData(), speakerId, &queryJson);
    if (result != VOICEVOX_RESULT_OK) {
        qWarning() << "[VoiceVox] audio_query_from_kana failed:" << result << "kana=" << kana;
        // kana直接投入経路のエラーをユーザーにも見える形で常時ログ出力
        // （このあとテキスト経路にフォールバックするので即audibleな問題にはならないが、
        //   頻発する場合はreinsertAccentMarkers()側のアクセント記法生成に不具合がある兆候）
        logQueue.push(QString("  VoiceVox: [エラー] kana解析失敗 result=%1 kana=\"%2\"")
            .arg(result).arg(kana));
        return false;
    }

    TtsStallTrace::updateCurrentStage(QStringLiteral("voicevox-json-parse-kana"));
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(QByteArray(queryJson), &err);
    wrapper.freeCString(queryJson);

    if (err.error != QJsonParseError::NoError) {
        qWarning() << "[VoiceVox] JSON parse error:" << err.errorString();
        return false;
    }

    QJsonObject obj = doc.object();
    if (obj.contains("kana")) {
        vvoxKana = obj["kana"].toString();
    } else {
        vvoxKana.clear();
    }

    // ★ synthesize()側と同じ理由（トップレベルはcamelCaseスキーマ）でキー名修正。
#if VOICEVOX14
    obj["volume_scale"] = obj["volume_scale"].toDouble() * settings.vvox.volume;
    obj["speed_scale"]  = obj["speed_scale"].toDouble()  * settings.vvox.speed;
    obj["pitch_scale"]  = obj["pitch_scale"].toDouble()  + settings.vvox.pitch;
#else
    obj["volumeScale"] = obj["volumeScale"].toDouble() * settings.vvox.volume;
    obj["speedScale"]  = obj["speedScale"].toDouble()  * settings.vvox.speed;
    obj["pitchScale"]  = obj["pitchScale"].toDouble()  + settings.vvox.pitch;
#endif

    QJsonArray phrases = obj["accent_phrases"].toArray();
    for (int i = 0; i < phrases.size(); ++i) {
        QJsonObject phr = phrases[i].toObject();
        if (phr.contains("pause_mora")) {
            QJsonObject mora = phr["pause_mora"].toObject();
            if (mora.contains("vowel_length")) {
                mora["vowel_length"] = mora["vowel_length"].toDouble() * settings.vvox.intonation;
                phr["pause_mora"] = mora;
            }
        }
        phrases[i] = phr;
    }
    obj["accent_phrases"] = phrases;

    QJsonDocument modifiedDoc(obj);
    QByteArray modifiedJson = modifiedDoc.toJson(QJsonDocument::Compact);

    uintptr_t wavSize = 0;
    uint8_t* wavPtr = nullptr;
    auto synOpts = wrapper.makeSynthesisOpts();
    TtsStallTrace::updateCurrentStage(QStringLiteral("voicevox-synthesis-kana"));
    int synResult = wrapper.synthesis(modifiedJson.constData(), speakerId, synOpts, &wavSize, &wavPtr);
    if (synResult != VOICEVOX_RESULT_OK) {
        qWarning() << "[VoiceVox] synthesis failed";
        return false;
    }

    TtsStallTrace::updateCurrentStage(QStringLiteral("voicevox-copy-wav-kana"));
    wavData = QByteArray(reinterpret_cast<const char*>(wavPtr), static_cast<int>(wavSize));
    wrapper.freeWav(wavPtr);
    return true;
}

#endif
