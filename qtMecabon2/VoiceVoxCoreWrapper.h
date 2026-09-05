#include "VoiceVoxApiSwitch.h"

#if OLDVOICEVOXversionNo
// ==================== 旧バージョンAPI (現行) ====================
#ifndef VOICEVOXCOREWRAPPER_H
#define VOICEVOXCOREWRAPPER_H

#include <QLibrary>
#include <QMutex>
#include <QString>
#include <QByteArray>
#include "voicevox_core.h"

class VoiceVoxCoreWrapper {
public:
    static VoiceVoxCoreWrapper& instance();

    bool loadLibrary(const QString& dllPath = QString());
    void unloadLibrary();
    bool isLoaded() const;

	bool ensureInitialized();
    bool initialize(int speakerId, bool useGpu);
    bool predictKana(const QString& text, QString& outKana, QString* outKanaRaw = nullptr);
//    bool synthesizeWav(const QString& kana, QByteArray& outWav);
    QString version() const;

private:
    VoiceVoxCoreWrapper() = default;
    ~VoiceVoxCoreWrapper() = default;

    bool resolveFunctions();

    QLibrary lib;
    mutable QMutex mutex;
	bool	initialized = false;
	int		speakerId = 0;
	bool	useGpu = false;

    // 関数ポインタ
    using AudioQueryFunc = int (*)(const char*, int, VoicevoxAudioQueryOptions, char**);
    using FreeCStringFunc = void (*)(char*);
	typedef int (*InitializeFunc)(const VoicevoxInitializeOptions*);
    using SynthesisFunc = bool (*)(const char*, uint32_t, struct VoicevoxSynthesisOptions, size_t*, uint8_t **);
    using FreeWavFunc = void (*)(uint8_t*);
	using MakeInitOptsFunc    = VoicevoxInitializeOptions (*)();
	using MakeSynthOptsFunc   = VoicevoxSynthesisOptions (*)();
	using LoadModelFunc = int (*)(uint32_t);
	using MakeAudioQueryOptsFunc = VoicevoxAudioQueryOptions (*)();
	using FnVoicevoxCoreVersion = const char* (*)();

    AudioQueryFunc audioQueryFunc = nullptr;
    FreeCStringFunc freeCStringFunc = nullptr;
    InitializeFunc initializeFunc = nullptr;
    SynthesisFunc synthesisFunc = nullptr;
    FreeWavFunc freeWavFunc = nullptr;
	MakeInitOptsFunc makeInitOptsFunc = nullptr;
	MakeSynthOptsFunc makeSynthOptsFunc = nullptr;
	LoadModelFunc loadModelFunc = nullptr;
	MakeAudioQueryOptsFunc makeAudioQueryOptsFunc = nullptr;
	FnVoicevoxCoreVersion fn_voicevox_core_version = nullptr;

public:
	VoicevoxAudioQueryOptions makeAudioQueryOpts() const { return makeAudioQueryOptsFunc(); }
	VoicevoxSynthesisOptions makeSynthesisOpts() const { return makeSynthOptsFunc(); }

	int audioQuery(const char* text, int speakerId, VoicevoxAudioQueryOptions opts, char** outJson)
	{ return audioQueryFunc(text, speakerId, opts, outJson); }

	bool isInitialized() const { return initialized; }

	// predictKana と同経路で JSON を取得（アクセント調整用）
	// 戻り値: 0=成功, -1=関数未解決, -2=未初期化, その他=VoiceVoxエラーコード
	int audioQueryJson(const QString& text, QString& outJson);

	// JSON から WAV を合成（アクセント調整用）
	bool synthesizeJson(const QString& json, QByteArray& outWav);

	int synthesis(const char* json, int speakerId, VoicevoxSynthesisOptions opts, size_t* wavSize, uint8_t ** wav)
	{ return synthesisFunc(json, speakerId, opts, wavSize, wav); }

	void freeCString(char* ptr) { if (freeCStringFunc) freeCStringFunc(ptr); }
	void freeWav(uint8_t* ptr) { if (freeWavFunc) freeWavFunc(ptr); }

	const char* voicevox_version() const { return fn_voicevox_core_version ? fn_voicevox_core_version() : "(unknown)"; }
	QString voicevoxVersion() const { return fn_voicevox_core_version ? QString::fromUtf8(fn_voicevox_core_version()) : QStringLiteral("(未ロード)"); }

};

#endif // VOICEVOXCOREWRAPPER_H

#else
// ==================== 新バージョンAPI (0.16.4系) ====================
#ifndef VOICEVOXCOREWRAPPER_H
#define VOICEVOXCOREWRAPPER_H

#include <QLibrary>
#include <QMutex>
#include <QString>
#include <QByteArray>
#include <QVector>
#include "voicevox_core.h"

class VoiceVoxCoreWrapper {
public:
    static VoiceVoxCoreWrapper& instance();

    bool loadLibrary();
    void unloadLibrary();
    bool isLoaded() const;

    bool ensureInitialized();
    bool initialize(int speakerId, bool useGpu);
    bool isInitialized() const { return initialized_; }
    QString lastErrorDetail() const;
    bool predictKana(const QString& text, QString& outKana, QString* outKanaRaw = nullptr);
    QString version() const;
    QString voicevoxVersion();

    // 0.16.x: audioQuery に options パラメータ無し
    int audioQuery(const char* text, int styleId, char** outJson);
    // AquesTalk風記法（カナ＋'/_ アクセント記号）から直接AudioQueryを生成（実験用）
    int audioQueryFromKana(const char* kana, int styleId, char** outJson);
    int synthesis(const char* json, int styleId, VoicevoxSynthesisOptions opts,
                  uintptr_t* wavSize, uint8_t** wav);
    VoicevoxSynthesisOptions makeSynthesisOpts() const;
    void freeCString(char* ptr);   // voicevox_json_free を呼ぶ
    void freeWav(uint8_t* ptr);

    // predictKana/audioQuery と同経路で JSON を取得（アクセント調整用）
    // 戻り値: 0=成功, -1=関数未解決, -2=未初期化, その他=VoiceVoxエラーコード
    int audioQueryJson(const QString& text, QString& outJson);

    // JSON から WAV を合成（アクセント調整用）
    bool synthesizeJson(const QString& json, QByteArray& outWav);

    // 起動時チェック用: VC++ 再頒布可能パッケージ(MSVCP140.dll)のバージョンが
    // voicevox_onnxruntime.dll の要求バージョン(14.43系)を満たすか判定する。
    // detectedVersion にシステムの実バージョン文字列（"14.32.31332"等）を返す（nullptr可）。
    static bool checkVCRedistVersion(QString* detectedVersion = nullptr);

    // 起動時チェック用: voicevox_onnxruntime.dll (ONNX Runtime) 自体のバージョンが
    // 動作確認済みバージョンより古くないか判定する。detectedVersion に検出値を返す（nullptr可）。
    static bool checkOnnxRuntimeVersion(QString* detectedVersion = nullptr);

    // applicationDirPath 直下に置く想定の ONNX ランタイム DLL 名
    static constexpr const char* ONNXRUNTIME_DLL_NAME = "voicevox_onnxruntime.dll";

    // applicationDirPath 直下に置く想定の VoiceVoxコア DLL 名
    // （s.vvox.corePath は旧API時代の設定で、新API(0.16.x)の loadLibrary() では
    //   使われていない未使用設定のため、実際にロードされるこのパスでチェックする）
    static constexpr const char* CORE_DLL_NAME = "voicevox_core.dll";

    // 設定ダイアログの「音声選択」コンボボックス表示用。
    struct VoiceStyleInfo {
        QString speakerName;
        QString styleName;
        int     styleId;
    };
    // vvmDir内の全*.vvmファイルを走査し、話者名/スタイル名/styleIdの一覧を返す（新API 0.16.x）。
    // ※以前は旧API時代の固定ファイル "model/metas.json" を読んでいたが、新APIではその
    //   ファイル自体が存在しないため設定ダイアログの音声選択コンボが常に空欄になる不具合が
    //   あった（settingsdialog.cpp側で本メソッドに置き換え済み）。
    QVector<VoiceStyleInfo> listAvailableVoices(const QString& vvmDir);

private:
    VoiceVoxCoreWrapper() = default;
    ~VoiceVoxCoreWrapper() = default;

    QString getDefaultLibraryName() const;
    bool resolveFunctions();
    void cleanup();

    QLibrary lib_;
    mutable QMutex mutex_;
    bool initialized_ = false;
    int  speakerId_   = -1;
    bool useGpu_      = false;
    QString lastErrorDetail_;

    // 0.16.x オブジェクトポインタ
    const VoicevoxOnnxruntime* onnxruntime_  = nullptr;
    OpenJtalkRc*               openJtalk_    = nullptr;
    VoicevoxSynthesizer*       synthesizer_  = nullptr;

    // 関数ポインタ型
    using FnMakeLoadOnnxOpts  = VoicevoxLoadOnnxruntimeOptions(*)();
    using FnLoadOnnxruntime   = VoicevoxResultCode(*)(VoicevoxLoadOnnxruntimeOptions, const VoicevoxOnnxruntime**);
    using FnOpenJtalkNew      = VoicevoxResultCode(*)(const char*, OpenJtalkRc**);
    using FnOpenJtalkDelete   = void(*)(OpenJtalkRc*);
    using FnMakeInitOpts      = VoicevoxInitializeOptions(*)();
    using FnSynthesizerNew    = VoicevoxResultCode(*)(const VoicevoxOnnxruntime*, const OpenJtalkRc*, VoicevoxInitializeOptions, VoicevoxSynthesizer**);
    using FnSynthesizerDelete = void(*)(VoicevoxSynthesizer*);
    using FnVoiceModelOpen    = VoicevoxResultCode(*)(const char*, VoicevoxVoiceModelFile**);
    using FnVoiceModelLoad    = VoicevoxResultCode(*)(const VoicevoxSynthesizer*, const VoicevoxVoiceModelFile*);
    using FnVoiceModelDelete  = void(*)(VoicevoxVoiceModelFile*);
    using FnVoiceModelMetas   = char*(*)(const VoicevoxVoiceModelFile*);
    using FnCreateAudioQuery  = VoicevoxResultCode(*)(const VoicevoxSynthesizer*, const char*, VoicevoxStyleId, char**);
    using FnCreateAudioQueryFromKana = VoicevoxResultCode(*)(const VoicevoxSynthesizer*, const char*, VoicevoxStyleId, char**);
    using FnSynthesis         = VoicevoxResultCode(*)(const VoicevoxSynthesizer*, const char*, VoicevoxStyleId, VoicevoxSynthesisOptions, uintptr_t*, uint8_t**);
    using FnMakeSynthOpts     = VoicevoxSynthesisOptions(*)();
    using FnJsonFree          = void(*)(char*);
    using FnWavFree           = void(*)(uint8_t*);
    using FnGetVersion        = const char*(*)();

    FnMakeLoadOnnxOpts  fn_make_load_onnx_opts_    = nullptr;
    FnLoadOnnxruntime   fn_onnxruntime_load_once_  = nullptr;
    FnOpenJtalkNew      fn_open_jtalk_rc_new_      = nullptr;
    FnOpenJtalkDelete   fn_open_jtalk_rc_delete_   = nullptr;
    FnMakeInitOpts      fn_make_initialize_opts_   = nullptr;
    FnSynthesizerNew    fn_synthesizer_new_        = nullptr;
    FnSynthesizerDelete fn_synthesizer_delete_     = nullptr;
    FnVoiceModelOpen    fn_voice_model_file_open_  = nullptr;
    FnVoiceModelLoad    fn_synthesizer_load_model_ = nullptr;
    FnVoiceModelDelete  fn_voice_model_file_delete_= nullptr;
    FnVoiceModelMetas   fn_voice_model_file_metas_ = nullptr;
    FnCreateAudioQuery  fn_create_audio_query_     = nullptr;
    FnCreateAudioQueryFromKana fn_create_audio_query_from_kana_ = nullptr;
    FnSynthesis         fn_synthesizer_synthesis_  = nullptr;
    FnMakeSynthOpts     fn_make_synth_opts_        = nullptr;
    FnJsonFree          fn_json_free_              = nullptr;
    FnWavFree           fn_wav_free_               = nullptr;
    FnGetVersion        fn_get_version_            = nullptr;
};

#endif // VOICEVOXCOREWRAPPER_H
#endif
