#include "VoiceVoxApiSwitch.h"

#if OLDVOICEVOXversionNo
#include "VoiceVoxCoreWrapper.h"
#include "profilemanager.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QDebug>
#include <QCoreApplication>

VoiceVoxCoreWrapper& VoiceVoxCoreWrapper::instance() {
    static VoiceVoxCoreWrapper instance;
    return instance;
}

bool VoiceVoxCoreWrapper::loadLibrary(const QString& dllPath) {
    QMutexLocker locker(&mutex);
    if (lib.isLoaded())
        return audioQueryFunc != nullptr;  // 解決済みかどうかで判定

    QString path = dllPath.isEmpty()
        ? QCoreApplication::applicationDirPath() + "/voicevox_core.dll"
        : dllPath;
    lib.setFileName(path);
    if (!lib.load()) {
        qWarning() << "Failed to load VoiceVox library:" << lib.errorString();
        return false;
    }

    if (!resolveFunctions()) {
        lib.unload();  // 解決失敗時はアンロードして次回リトライ可能にする
        return false;
    }
    return true;
}

void VoiceVoxCoreWrapper::unloadLibrary() {
    QMutexLocker locker(&mutex);
    if (lib.isLoaded()) {
        lib.unload();
        audioQueryFunc = nullptr;
        freeCStringFunc = nullptr;
        initializeFunc = nullptr;
        synthesisFunc = nullptr;
        freeWavFunc = nullptr;
		makeInitOptsFunc = nullptr;
		makeSynthOptsFunc = nullptr;
		loadModelFunc = nullptr;
		makeAudioQueryOptsFunc = nullptr;
		fn_voicevox_core_version = nullptr;
		this->initialized = false;
    }
}

bool VoiceVoxCoreWrapper::isLoaded() const {
    return lib.isLoaded();
}

bool VoiceVoxCoreWrapper::initialize(int speakerId, bool useGpu) {
    QMutexLocker locker(&mutex);
    if (this->initialized && initializeFunc && speakerId == this->speakerId && useGpu == this->useGpu)
        return true;

	const SettingValues& settings = ProfileManager::instance().settings();
    VoicevoxInitializeOptions opts = makeInitOptsFunc();
	opts.acceleration_mode = static_cast<VoicevoxAccelerationMode>( useGpu ?
		( VoicevoxAccelerationMode::VOICEVOX_ACCELERATION_MODE_GPU ):
		( VoicevoxAccelerationMode::VOICEVOX_ACCELERATION_MODE_CPU ));
    opts.cpu_num_threads = 0;
    opts.load_all_models = false;
	QByteArray dictPathUtf8 = settings.mecab.systemDictionaryFolder.toUtf8();
	opts.open_jtalk_dict_dir = dictPathUtf8.constData();

    if (initializeFunc(&opts) != 0)
        return false;
	this->initialized = true;
	this->speakerId = speakerId;
	this->useGpu = useGpu;
	if ( speakerId < 0 )
	{	return true;
	}
    return (loadModelFunc(speakerId) == 0);
}

bool VoiceVoxCoreWrapper::predictKana(const QString& text, QString& outKana, QString* outKanaRaw) {
    QMutexLocker locker(&mutex);
    if (!audioQueryFunc || !freeCStringFunc)
        return false;

    QByteArray utf8 = text.toUtf8();
    char* jsonStr = nullptr;

	VoicevoxAudioQueryOptions opts = makeAudioQueryOptsFunc();
	int result = audioQueryFunc(utf8.constData(), /*speakerId=*/0, opts, &jsonStr);
    if (result != 0 || !jsonStr)
        return false;

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(QByteArray(jsonStr), &err);
    freeCStringFunc(jsonStr);

    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return false;

    QJsonObject root = doc.object();
    QString raw = root.value("kana").toString();
    if (outKanaRaw) *outKanaRaw = raw;  // _/'記号付き生カナを保存

    outKana = raw;
    outKana.replace("/", " ");
    outKana.remove("'");
    return !outKana.isEmpty();
}

int VoiceVoxCoreWrapper::audioQueryJson(const QString& text, QString& outJson) {
    QMutexLocker locker(&mutex);
    if (!audioQueryFunc || !freeCStringFunc || !makeAudioQueryOptsFunc) return -1;
    if (!initialized) return -2;  // initialize() 未呼び出し
    QByteArray utf8 = text.toUtf8();
    char* jsonStr = nullptr;
    VoicevoxAudioQueryOptions opts = makeAudioQueryOptsFunc();
    int rc = audioQueryFunc(utf8.constData(), /*speakerId=*/0, opts, &jsonStr);
    if (rc != 0 || !jsonStr) return rc;
    outJson = QString::fromUtf8(jsonStr);
    freeCStringFunc(jsonStr);
    return 0;
}

bool VoiceVoxCoreWrapper::synthesizeJson(const QString& json, QByteArray& outWav) {
    QMutexLocker locker(&mutex);
    if (!synthesisFunc || !freeWavFunc || !makeSynthOptsFunc) return false;
    QByteArray utf8 = json.toUtf8();
    uint8_t* wavPtr = nullptr;
    size_t wavSize = 0;
    VoicevoxSynthesisOptions opts = makeSynthOptsFunc();
    int rc = synthesisFunc(utf8.constData(), /*speakerId=*/0, opts, &wavSize, &wavPtr);
    if (rc != 0 || !wavPtr) return false;
    outWav = QByteArray(reinterpret_cast<const char*>(wavPtr), static_cast<int>(wavSize));
    freeWavFunc(wavPtr);
    return true;
}

bool VoiceVoxCoreWrapper::resolveFunctions() {
    audioQueryFunc = reinterpret_cast<AudioQueryFunc>(lib.resolve("voicevox_audio_query"));
    freeCStringFunc = reinterpret_cast<FreeCStringFunc>(lib.resolve("voicevox_audio_query_json_free"));
    initializeFunc = reinterpret_cast<InitializeFunc>(lib.resolve("voicevox_initialize"));
    synthesisFunc = reinterpret_cast<SynthesisFunc>(lib.resolve("voicevox_synthesis"));
    freeWavFunc = reinterpret_cast<FreeWavFunc>(lib.resolve("voicevox_wav_free"));
	makeInitOptsFunc = reinterpret_cast<MakeInitOptsFunc>(lib.resolve("voicevox_make_default_initialize_options"));
	makeSynthOptsFunc = reinterpret_cast<MakeSynthOptsFunc>(lib.resolve("voicevox_make_default_synthesis_options"));
	loadModelFunc = reinterpret_cast<LoadModelFunc>(lib.resolve("voicevox_load_model"));
	makeAudioQueryOptsFunc = (MakeAudioQueryOptsFunc)lib.resolve("voicevox_make_default_audio_query_options");
	fn_voicevox_core_version = reinterpret_cast<FnVoicevoxCoreVersion>(
		lib.resolve("voicevox_get_version"));

    return audioQueryFunc && freeCStringFunc && initializeFunc && synthesisFunc &&
			freeWavFunc && makeInitOptsFunc && makeSynthOptsFunc &&
			loadModelFunc && makeAudioQueryOptsFunc && fn_voicevox_core_version;
}

QString VoiceVoxCoreWrapper::version() const
{
    if (fn_voicevox_core_version)
        return QString::fromUtf8(fn_voicevox_core_version());
    return QStringLiteral("(不明)");
}

bool VoiceVoxCoreWrapper::ensureInitialized()
{
    if (!isLoaded() || !audioQueryFunc) {
        QString dllPath = QCoreApplication::applicationDirPath() + "/voicevox_core.dll";
        if (!loadLibrary(dllPath))
            return false;
    }
    return audioQueryFunc != nullptr;
}

#else
// ==================== 新バージョンAPI (0.16.4系) ====================
#include "VoiceVoxCoreWrapper.h"
#include "profilemanager.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDebug>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QApplication>
#include <QClipboard>
#include <QPushButton>
#include <windows.h>
#include <cstdlib>

// voicevox_onnxruntime.dll は MSVC 14.43 ツールセットでビルドされている。
// システムの VC++ 再頒布可能パッケージ(MSVCP140.dll)がそれより古いと、
// DLL の静的初期化子実行中(DLL_PROCESS_ATTACH)に MSVCP140!mtx_do_lock で
// NULL 参照アクセス違反が発生し、LoadLibrary が ERROR_DLL_INIT_FAILED で
// 落ちる（cdb.exe でスタックトレースを確認済み）。
// SEH で握りつぶすより、ロードを試みる前にファイルバージョンをチェックして
// 弾く方が安全（ローダーロック中の例外はSEHで捕捉しても状態が壊れる恐れがある）。
static constexpr quint16 REQUIRED_VC_MAJOR = 14;
static constexpr quint16 REQUIRED_VC_MINOR = 43;
static constexpr quint16 REQUIRED_VC_BUILD = 0;

static bool checkVCRedistVersion(quint16 reqMajor, quint16 reqMinor, quint16 reqBuild,
                                  QString* detectedVersion = nullptr) {
    wchar_t sysDir[MAX_PATH];
    if (!GetSystemDirectoryW(sysDir, MAX_PATH)) {
        qWarning() << "[VoiceVox] GetSystemDirectoryW failed";
        return false;
    }
    const QString dllPath = QString::fromWCharArray(sysDir) + "\\MSVCP140.dll";

    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(reinterpret_cast<LPCWSTR>(dllPath.utf16()), &handle);
    if (size == 0) {
        qWarning() << "[VoiceVox] GetFileVersionInfoSizeW failed for" << dllPath;
        return false;
    }

    QByteArray buf(static_cast<int>(size), 0);
    if (!GetFileVersionInfoW(reinterpret_cast<LPCWSTR>(dllPath.utf16()), handle, size, buf.data())) {
        qWarning() << "[VoiceVox] GetFileVersionInfoW failed for" << dllPath;
        return false;
    }

    VS_FIXEDFILEINFO* fileInfo = nullptr;
    UINT fileInfoLen = 0;
    if (!VerQueryValueW(buf.data(), L"\\", reinterpret_cast<LPVOID*>(&fileInfo), &fileInfoLen) || !fileInfo) {
        qWarning() << "[VoiceVox] VerQueryValueW failed for" << dllPath;
        return false;
    }

    const quint16 major = HIWORD(fileInfo->dwFileVersionMS);
    const quint16 minor = LOWORD(fileInfo->dwFileVersionMS);
    const quint16 build = HIWORD(fileInfo->dwFileVersionLS);
    qDebug() << "[VoiceVox] MSVCP140.dll version:" << major << "." << minor << "." << build
             << "(required >=" << reqMajor << "." << reqMinor << "." << reqBuild << ")";

    if (detectedVersion)
        *detectedVersion = QString("%1.%2.%3").arg(major).arg(minor).arg(build);

    if (major != reqMajor) return major > reqMajor;
    if (minor != reqMinor) return minor > reqMinor;
    return build >= reqBuild;
}

// voicevox_onnxruntime.dll 自体のバージョン（例: "1.17.3"）は VERSIONINFO リソースに
// 埋め込まれておらず（FileVersion="Internal Build"固定）、GetFileVersionInfoW では
// 取得できない。ONNX Runtime の C API バージョン不一致時のエラーメッセージ文字列
// "The requested API version [%u] is not available, ... Current ORT Version is: %s"
// の直前に ORT_VERSION 文字列がヌル終端で埋め込まれているため、バイナリを直接
// スキャンして抽出する（DLLをロードしないので古いVC++ redist環境でも安全）。
static constexpr quint16 REQUIRED_ONNX_MAJOR = 1;
static constexpr quint16 REQUIRED_ONNX_MINOR = 17;
static constexpr quint16 REQUIRED_ONNX_BUILD = 3;

static bool parseOnnxVersionTriplet(const QString& ver, quint16* major, quint16* minor, quint16* build) {
    const QStringList parts = ver.split('.');
    if (parts.size() != 3) return false;
    bool ok1 = false, ok2 = false, ok3 = false;
    *major = parts[0].toUShort(&ok1);
    *minor = parts[1].toUShort(&ok2);
    *build = parts[2].toUShort(&ok3);
    return ok1 && ok2 && ok3;
}

// 判定不能な場合（ファイルが開けない・マーカー文字列が見つからない・パース失敗）は
// 誤検知を避けるため true（問題なし）を返す。
static bool checkOnnxRuntimeVersion(const QString& dllPath, quint16 reqMajor, quint16 reqMinor, quint16 reqBuild,
                                     QString* detectedVersion = nullptr) {
    QFile f(dllPath);
    if (!f.open(QIODevice::ReadOnly)) {
        qWarning() << "[VoiceVox] onnxruntime version check: cannot open" << dllPath;
        return true;
    }
    const QByteArray data = f.readAll();
    f.close();

    const QByteArray marker = "The requested API version";
    const int markerPos = data.indexOf(marker);
    if (markerPos <= 0) {
        qWarning() << "[VoiceVox] onnxruntime version check: marker not found in" << dllPath;
        return true;
    }

    // marker直前のヌル終端文字列（ORT_VERSION）を抽出
    int end = markerPos;
    while (end > 0 && data[end - 1] == '\0') --end;
    int start = end;
    while (start > 0 && data[start - 1] != '\0') --start;
    const QString ver = QString::fromLatin1(data.mid(start, end - start));

    quint16 major = 0, minor = 0, build = 0;
    if (!parseOnnxVersionTriplet(ver, &major, &minor, &build)) {
        qWarning() << "[VoiceVox] onnxruntime version check: failed to parse" << ver;
        return true;
    }
    qDebug() << "[VoiceVox] voicevox_onnxruntime.dll ORT version:" << ver
             << "(required >=" << reqMajor << "." << reqMinor << "." << reqBuild << ")";

    if (detectedVersion)
        *detectedVersion = ver;

    if (major != reqMajor) return major > reqMajor;
    if (minor != reqMinor) return minor > reqMinor;
    return build >= reqBuild;
}

// SEH ラッパー: voicevox_onnxruntime.dll のロード中のクラッシュを捕捉
// __try/__except は C++ デストラクタのないフリー関数内でのみ安全に使用可能
static DWORD g_sehExceptionCode = 0;

static int sehFilter(DWORD code) {
    g_sehExceptionCode = code;
    return EXCEPTION_EXECUTE_HANDLER;
}

// voicevox_onnxruntime.dll を直接 LoadLibraryW でロードして
// DLL 単体でロード可能かテストする（クラッシュをSEHで捕捉）
static DWORD g_loadLibSehCode = 0;
static DWORD g_loadLibWin32Err = 0;
static HMODULE g_loadLibResult = nullptr;

static void testDirectLoadOnnxruntime() {
    g_loadLibSehCode = 0;
    g_loadLibWin32Err = 0;
    g_loadLibResult = nullptr;
    __try {
        g_loadLibResult = LoadLibraryW(L"voicevox_onnxruntime.dll");
        g_loadLibWin32Err = GetLastError();
    }
    __except (sehFilter(GetExceptionCode())) {
        g_loadLibSehCode = g_sehExceptionCode;
        g_loadLibWin32Err = GetLastError();
    }
    if (g_loadLibResult) {
        FreeLibrary(g_loadLibResult);
        g_loadLibResult = nullptr;
    }
}

static VoicevoxResultCode safeOnnxruntimeLoadOnce(
    VoicevoxResultCode(*fn)(VoicevoxLoadOnnxruntimeOptions, const VoicevoxOnnxruntime**),
    VoicevoxLoadOnnxruntimeOptions opts,
    const VoicevoxOnnxruntime** out)
{
    // out を直接渡さず、ローカル変数経由にすることで
    // デバッガの表示問題や潜在的なアドレス問題を排除する
    const VoicevoxOnnxruntime* localResult = nullptr;
    g_sehExceptionCode = 0;
    VoicevoxResultCode rc = VOICEVOX_RESULT_OK;
    __try {
        rc = fn(opts, &localResult);
    }
    __except (sehFilter(GetExceptionCode())) {
        return static_cast<VoicevoxResultCode>(g_sehExceptionCode);
    }
    *out = localResult;
    return rc;
}

VoiceVoxCoreWrapper& VoiceVoxCoreWrapper::instance() {
    static VoiceVoxCoreWrapper instance;
    return instance;
}

QString VoiceVoxCoreWrapper::getDefaultLibraryName() const {
    return QCoreApplication::applicationDirPath() + "/" + CORE_DLL_NAME;
}

// 起動時チェック（ProfileManager::checkPathSettings）用の公開ラッパー。
// loadLibrary() 内の判定と同じ関数・同じ必須バージョンを使う。
bool VoiceVoxCoreWrapper::checkVCRedistVersion(QString* detectedVersion) {
    return ::checkVCRedistVersion(REQUIRED_VC_MAJOR, REQUIRED_VC_MINOR, REQUIRED_VC_BUILD, detectedVersion);
}

bool VoiceVoxCoreWrapper::checkOnnxRuntimeVersion(QString* detectedVersion) {
    const QString dllPath = QCoreApplication::applicationDirPath() + "/" + ONNXRUNTIME_DLL_NAME;
    return ::checkOnnxRuntimeVersion(dllPath, REQUIRED_ONNX_MAJOR, REQUIRED_ONNX_MINOR, REQUIRED_ONNX_BUILD,
                                      detectedVersion);
}

bool VoiceVoxCoreWrapper::loadLibrary() {
    QMutexLocker locker(&mutex_);
    if (lib_.isLoaded())
        return true;

    if (!::checkVCRedistVersion(REQUIRED_VC_MAJOR, REQUIRED_VC_MINOR, REQUIRED_VC_BUILD)) {
        const QString downloadUrl = QStringLiteral("https://aka.ms/vc14/vc_redist.x64.exe");
        QMessageBox box(QMessageBox::Critical, QStringLiteral("VoiceVox"),
            QStringLiteral("VoiceVoxの実行に必要な Visual C++ 再頒布可能パッケージが古いため起動できません。\n"
                           "以下のURLからダウンロードしてインストールしてください:\n%1")
                .arg(downloadUrl),
            QMessageBox::Ok);
        QPushButton* copyButton = box.addButton(QObject::tr("URLをコピー"), QMessageBox::ActionRole);
        box.exec();
        if (box.clickedButton() == copyButton)
            QApplication::clipboard()->setText(downloadUrl);
        std::exit(1);
    }

    lib_.setFileName(getDefaultLibraryName());
    if (!lib_.load()) {
        qWarning() << "Failed to load VoiceVox library:" << lib_.errorString();
        return false;
    }
    return resolveFunctions();
}

void VoiceVoxCoreWrapper::cleanup() {
    if (synthesizer_ && fn_synthesizer_delete_) {
        fn_synthesizer_delete_(synthesizer_);
        synthesizer_ = nullptr;
    }
    if (openJtalk_ && fn_open_jtalk_rc_delete_) {
        fn_open_jtalk_rc_delete_(openJtalk_);
        openJtalk_ = nullptr;
    }
    onnxruntime_ = nullptr;  // シングルトン、delete 不要
    initialized_ = false;
    speakerId_   = -1;
}

void VoiceVoxCoreWrapper::unloadLibrary() {
    QMutexLocker locker(&mutex_);
    if (!lib_.isLoaded())
        return;

    cleanup();

    fn_make_load_onnx_opts_    = nullptr;
    fn_onnxruntime_load_once_  = nullptr;
    fn_open_jtalk_rc_new_      = nullptr;
    fn_open_jtalk_rc_delete_   = nullptr;
    fn_make_initialize_opts_   = nullptr;
    fn_synthesizer_new_        = nullptr;
    fn_synthesizer_delete_     = nullptr;
    fn_voice_model_file_open_  = nullptr;
    fn_synthesizer_load_model_ = nullptr;
    fn_voice_model_file_delete_= nullptr;
    fn_create_audio_query_     = nullptr;
    fn_synthesizer_synthesis_  = nullptr;
    fn_make_synth_opts_        = nullptr;
    fn_json_free_              = nullptr;
    fn_wav_free_               = nullptr;
    fn_get_version_            = nullptr;

    lib_.unload();
}

bool VoiceVoxCoreWrapper::isLoaded() const {
    return lib_.isLoaded();
}

bool VoiceVoxCoreWrapper::ensureInitialized() {
    if (!isLoaded()) {
        if (!loadLibrary())
            return false;
    }
    return true;
}

bool VoiceVoxCoreWrapper::initialize(int speakerId, bool useGpu) {
    QMutexLocker locker(&mutex_);
    if (initialized_ && speakerId == speakerId_ && useGpu == useGpu_)
        return true;

    lastErrorDetail_.clear();

    const SettingValues& settings = ProfileManager::instance().settings();

    // 1. ONNX Runtime ロード（シングルトン）
    if (!onnxruntime_) {
        qDebug() << "[VoiceVox] calling fn_make_load_onnx_opts_, ptr=" << (void*)fn_make_load_onnx_opts_;
        VoicevoxLoadOnnxruntimeOptions onnxOpts = fn_make_load_onnx_opts_();
        qDebug() << "[VoiceVox] onnxruntime filename:" << onnxOpts.filename;
        if (!onnxOpts.filename) {
            lastErrorDetail_ = QStringLiteral("ONNX Runtime filename is unavailable (possible DLL mismatch)");
            qWarning() << "[VoiceVox] onnxOpts.filename is null (DLL version mismatch?)";
            return false;
        }

        // The Core default contains only a module name.  Its resolution can
        // depend on the process working directory, which is not necessarily
        // the directory containing qtMecabon2.exe (file associations and
        // launchers commonly change it).  Always load the runtime deployed
        // next to the executable by absolute path.
        const QString onnxAbsolutePath = QDir::toNativeSeparators(
            QCoreApplication::applicationDirPath() + "/" + ONNXRUNTIME_DLL_NAME);
        QByteArray onnxAbsolutePathUtf8 = onnxAbsolutePath.toUtf8();
        onnxOpts.filename = onnxAbsolutePathUtf8.constData();
        qDebug() << "[VoiceVox] using absolute ONNX Runtime path:" << onnxAbsolutePath;
        // --- 診断: DLL 単体での直接ロードテスト ---
        testDirectLoadOnnxruntime();
        qDebug() << "[VoiceVox] directLoad: handle=" << (void*)g_loadLibResult
                 << "win32err=" << g_loadLibWin32Err
                 << "sehCode=" << Qt::hex << g_loadLibSehCode;
        if (g_loadLibSehCode != 0) {
            qWarning() << "[VoiceVox] voicevox_onnxruntime.dll crashes on direct LoadLibrary!"
                       << "sehCode=" << Qt::hex << g_loadLibSehCode
                       << "- TLSコールバックかDllMainのクラッシュ";
        } else if (g_loadLibWin32Err != 0 && g_loadLibResult == nullptr) {
            qWarning() << "[VoiceVox] voicevox_onnxruntime.dll failed to load directly"
                       << "win32err=" << g_loadLibWin32Err << "(126=依存DLL見つからない)";
        }
        // ---
        qDebug() << "[VoiceVox] calling safeOnnxruntimeLoadOnce...";
        VoicevoxResultCode rc = safeOnnxruntimeLoadOnce(fn_onnxruntime_load_once_, onnxOpts, &onnxruntime_);
        qDebug() << "[VoiceVox] safeOnnxruntimeLoadOnce returned rc=" << Qt::hex << (uint)rc
                 << "onnxruntime_=" << (void*)onnxruntime_
                 << "sehCode=" << Qt::hex << g_sehExceptionCode;
        if (!onnxruntime_ || rc != VOICEVOX_RESULT_OK) {
            lastErrorDetail_ = QStringLiteral("ONNX Runtime initialization failed: result=%1, SEH=0x%2, path=%3")
                .arg(static_cast<uint>(rc))
                .arg(static_cast<uint>(g_sehExceptionCode), 0, 16)
                .arg(onnxAbsolutePath);
            qWarning() << "[VoiceVox] onnxruntime_load_once failed"
                       << "rc=" << Qt::hex << (uint)rc
                       << "sehCode=" << Qt::hex << g_sehExceptionCode
                       << "(0xC0000005=アクセス違反, 0=例外なし=通常失敗)";
            return false;
        }
    }

    // 設定変更時は既存オブジェクトを破棄して再構築
    if (synthesizer_ && fn_synthesizer_delete_) {
        fn_synthesizer_delete_(synthesizer_);
        synthesizer_ = nullptr;
    }
    if (openJtalk_ && fn_open_jtalk_rc_delete_) {
        fn_open_jtalk_rc_delete_(openJtalk_);
        openJtalk_ = nullptr;
    }

    // 2. OpenJTalk オブジェクト生成（MeCab/OpenJTalk マージ辞書を使用）
    QByteArray dictPathUtf8 = settings.mecab.systemDictionaryFolder.toUtf8();
    VoicevoxResultCode rc = fn_open_jtalk_rc_new_(dictPathUtf8.constData(), &openJtalk_);
    if (rc != VOICEVOX_RESULT_OK) {
        lastErrorDetail_ = QStringLiteral("OpenJTalk initialization failed: result=%1, dictionary=%2")
            .arg(static_cast<uint>(rc)).arg(settings.mecab.systemDictionaryFolder);
        qWarning() << "[VoiceVox] open_jtalk_rc_new failed:" << rc
                   << "dict:" << settings.mecab.systemDictionaryFolder;
        return false;
    }

    // 3. Synthesizer 生成
    VoicevoxInitializeOptions initOpts = fn_make_initialize_opts_();
    initOpts.acceleration_mode = useGpu
        ? VOICEVOX_ACCELERATION_MODE_GPU
        : VOICEVOX_ACCELERATION_MODE_CPU;
    initOpts.cpu_num_threads = 0;

    rc = fn_synthesizer_new_(onnxruntime_, openJtalk_, initOpts, &synthesizer_);
    if (rc != VOICEVOX_RESULT_OK) {
        lastErrorDetail_ = QStringLiteral("Synthesizer initialization failed: result=%1")
            .arg(static_cast<uint>(rc));
        qWarning() << "[VoiceVox] synthesizer_new failed:" << rc;
        fn_open_jtalk_rc_delete_(openJtalk_);
        openJtalk_ = nullptr;
        return false;
    }

    // 4. 指定 styleId を含む VVM だけロード
    QDir vvmDir(settings.vvox.vvmDir);
    if (settings.vvox.vvmDir.isEmpty() || !vvmDir.exists()) {
        lastErrorDetail_ = QStringLiteral("VVM directory does not exist: %1")
            .arg(settings.vvox.vvmDir);
        qWarning() << "[VoiceVox] vvmDir is empty or not found - set in settings";
        fn_synthesizer_delete_(synthesizer_);
        synthesizer_ = nullptr;
        fn_open_jtalk_rc_delete_(openJtalk_);
        openJtalk_ = nullptr;
        return false;
    } else {
        const auto vvmFiles = vvmDir.entryInfoList({"*.vvm"}, QDir::Files);
        if (vvmFiles.isEmpty()) {
            lastErrorDetail_ = QStringLiteral("No VVM files in: %1").arg(settings.vvox.vvmDir);
            qWarning() << "[VoiceVox] no .vvm files in:" << settings.vvox.vvmDir;
        }

        const VoicevoxStyleId targetStyleId = static_cast<VoicevoxStyleId>(speakerId);
        bool loaded = false;
        bool matchingStyleFound = false;
        for (const QFileInfo& fi : vvmFiles) {
            QByteArray pathUtf8 = fi.absoluteFilePath().toUtf8();
            VoicevoxVoiceModelFile* modelFile = nullptr;
            rc = fn_voice_model_file_open_(pathUtf8.constData(), &modelFile);
            if (rc != VOICEVOX_RESULT_OK) {
                lastErrorDetail_ = QStringLiteral("Failed to open VVM: %1, result=%2")
                    .arg(fi.absoluteFilePath()).arg(static_cast<uint>(rc));
                qWarning() << "[VoiceVox] voice_model_file_open failed:" << rc << fi.fileName();
                continue;
            }

            // メタ JSON から styleId が含まれるか確認
            bool hasStyle = false;
            if (fn_voice_model_file_metas_) {
                char* metaJson = fn_voice_model_file_metas_(modelFile);
                if (metaJson) {
                    QJsonDocument metaDoc = QJsonDocument::fromJson(QByteArray(metaJson));
                    fn_json_free_(metaJson);
                    // JSON: [ { "styles": [ { "id": N, ... }, ... ] }, ... ]
                    for (const QJsonValue& speaker : metaDoc.array()) {
                        for (const QJsonValue& style : speaker["styles"].toArray()) {
                            if (static_cast<VoicevoxStyleId>(style["id"].toInt()) == targetStyleId) {
                                hasStyle = true;
                                break;
                            }
                        }
                        if (hasStyle) break;
                    }
                }
            }

            if (!hasStyle) {
                fn_voice_model_file_delete_(modelFile);
                continue;
            }

            matchingStyleFound = true;

            rc = fn_synthesizer_load_model_(synthesizer_, modelFile);
            fn_voice_model_file_delete_(modelFile);
            if (rc != VOICEVOX_RESULT_OK) {
                lastErrorDetail_ = QStringLiteral("Voice model load failed: %1, styleId=%2, result=%3")
                    .arg(fi.absoluteFilePath()).arg(speakerId).arg(static_cast<uint>(rc));
                qWarning() << "[VoiceVox] load_voice_model failed:" << rc << fi.fileName();
            } else {
                qDebug() << "[VoiceVox] loaded:" << fi.fileName() << "styleId:" << targetStyleId;
                loaded = true;
            }
            break;  // 1つ見つかればOK
        }
        if (!loaded) {
            if (lastErrorDetail_.isEmpty()) {
                lastErrorDetail_ = matchingStyleFound
                    ? QStringLiteral("Failed to load the voice model for styleId=%1").arg(speakerId)
                    : QStringLiteral("No VVM contains styleId=%1 (directory: %2)")
                          .arg(speakerId).arg(settings.vvox.vvmDir);
            }
            // ★ 指定styleIdに対応するVVMが1つも見つからない場合、synthesizer_は
            // 「有効な音声モデルを1つも持たない」状態のまま残る。この状態で
            // audio_query/synthesisを呼び出すのはvoicevox_core.dll側で想定外の
            // 状態遷移であり、ハング（ONNXセッションが応答不能になる等）や
            // 原因不明のクラッシュにつながる。以前はここでwarningのみ出して
            // initialized_=true; return true; していたため、呼び出し元
            // （PreVoiceVoxAnalysisThread等）は初期化成功と誤認して再生を
            // 続行してしまっていた（「音声選択しないで読み上げるとハングする」
            // 不具合の原因）。ここで明確に失敗として返し、synthesizer_/openJtalk_
            // を破棄してクリーンな状態に戻す。
            qWarning() << "[VoiceVox] no VVM found for styleId:" << targetStyleId
                       << "- aborting initialize (playback would hang/fail with no loaded model)";
            fn_synthesizer_delete_(synthesizer_);
            synthesizer_ = nullptr;
            fn_open_jtalk_rc_delete_(openJtalk_);
            openJtalk_ = nullptr;
            return false;
        }
    }

    initialized_ = true;
    speakerId_   = speakerId;
    useGpu_      = useGpu;
    return true;
}

QString VoiceVoxCoreWrapper::lastErrorDetail() const {
    QMutexLocker locker(&mutex_);
    return lastErrorDetail_;
}

QVector<VoiceVoxCoreWrapper::VoiceStyleInfo> VoiceVoxCoreWrapper::listAvailableVoices(const QString& vvmDirPath) {
    QVector<VoiceStyleInfo> result;
    // ★ ensureInitialized()/loadLibrary()もmutex_をロックするため、先にここで呼んでおく
    // （保持したまま呼ぶとQMutexが非再帰でデッドロックする）。
    if (!ensureInitialized())
        return result;

    QMutexLocker locker(&mutex_);
    if (!fn_voice_model_file_open_ || !fn_voice_model_file_metas_ || !fn_voice_model_file_delete_)
        return result;

    QDir vvmDir(vvmDirPath);
    if (!vvmDir.exists())
        return result;

    const auto vvmFiles = vvmDir.entryInfoList({"*.vvm"}, QDir::Files);
    for (const QFileInfo& fi : vvmFiles) {
        QByteArray pathUtf8 = fi.absoluteFilePath().toUtf8();
        VoicevoxVoiceModelFile* modelFile = nullptr;
        VoicevoxResultCode rc = fn_voice_model_file_open_(pathUtf8.constData(), &modelFile);
        if (rc != VOICEVOX_RESULT_OK)
            continue;

        char* metaJson = fn_voice_model_file_metas_(modelFile);
        if (metaJson) {
            QJsonDocument metaDoc = QJsonDocument::fromJson(QByteArray(metaJson));
            fn_json_free_(metaJson);
            for (const QJsonValue& speaker : metaDoc.array()) {
                const QString speakerName = speaker["name"].toString();
                for (const QJsonValue& style : speaker["styles"].toArray()) {
                    VoiceStyleInfo info;
                    info.speakerName = speakerName;
                    info.styleName   = style["name"].toString();
                    info.styleId     = style["id"].toInt();
                    result.append(info);
                }
            }
        }
        fn_voice_model_file_delete_(modelFile);
    }
    return result;
}

bool VoiceVoxCoreWrapper::predictKana(const QString& text, QString& outKana, QString* outKanaRaw) {
    QMutexLocker locker(&mutex_);
    if (!synthesizer_ || !fn_create_audio_query_)
        return false;

    const SettingValues& settings = ProfileManager::instance().settings();
    QByteArray utf8 = text.toUtf8();
    char* jsonStr = nullptr;

    VoicevoxResultCode rc = fn_create_audio_query_(
        synthesizer_, utf8.constData(),
        static_cast<VoicevoxStyleId>(settings.vvox.speakerId), &jsonStr);
    if (rc != VOICEVOX_RESULT_OK || !jsonStr)
        return false;

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(QByteArray(jsonStr), &err);
    fn_json_free_(jsonStr);

    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return false;

    QString raw = doc.object().value("kana").toString();
    if (outKanaRaw) *outKanaRaw = raw;  // _/'記号付き生カナを保存

    outKana = raw;
    outKana.remove("/");
    outKana.remove("'");
    outKana.remove("_");
    return !outKana.isEmpty();
}

int VoiceVoxCoreWrapper::audioQuery(const char* text, int styleId, char** outJson) {
    QMutexLocker locker(&mutex_);
    if (!synthesizer_ || !fn_create_audio_query_)
        return -1;
    return static_cast<int>(fn_create_audio_query_(
        synthesizer_, text, static_cast<VoicevoxStyleId>(styleId), outJson));
}

int VoiceVoxCoreWrapper::audioQueryFromKana(const char* kana, int styleId, char** outJson) {
    QMutexLocker locker(&mutex_);
    if (!synthesizer_ || !fn_create_audio_query_from_kana_)
        return -1;
    return static_cast<int>(fn_create_audio_query_from_kana_(
        synthesizer_, kana, static_cast<VoicevoxStyleId>(styleId), outJson));
}

int VoiceVoxCoreWrapper::synthesis(const char* json, int styleId,
                                   VoicevoxSynthesisOptions opts,
                                   uintptr_t* wavSize, uint8_t** wav) {
    QMutexLocker locker(&mutex_);
    if (!synthesizer_ || !fn_synthesizer_synthesis_)
        return -1;
    return static_cast<int>(fn_synthesizer_synthesis_(
        synthesizer_, json, static_cast<VoicevoxStyleId>(styleId), opts, wavSize, wav));
}

VoicevoxSynthesisOptions VoiceVoxCoreWrapper::makeSynthesisOpts() const {
    QMutexLocker locker(&mutex_);
    if (fn_make_synth_opts_)
        return fn_make_synth_opts_();
    return VoicevoxSynthesisOptions{false};
}

void VoiceVoxCoreWrapper::freeCString(char* ptr) {
    QMutexLocker locker(&mutex_);
    if (fn_json_free_ && ptr)
        fn_json_free_(ptr);
}

void VoiceVoxCoreWrapper::freeWav(uint8_t* ptr) {
    QMutexLocker locker(&mutex_);
    if (fn_wav_free_ && ptr)
        fn_wav_free_(ptr);
}

QString VoiceVoxCoreWrapper::version() const {
    QMutexLocker locker(&mutex_);
    return fn_get_version_ ? QString::fromUtf8(fn_get_version_()) : QStringLiteral("(不明)");
}

QString VoiceVoxCoreWrapper::voicevoxVersion() {
    return fn_get_version_ ? QString::fromUtf8(fn_get_version_()) : "(未ロード)";
}

int VoiceVoxCoreWrapper::audioQueryJson(const QString& text, QString& outJson) {
    QMutexLocker locker(&mutex_);
    if (!synthesizer_ || !fn_create_audio_query_) return -1;
    if (!initialized_) return -2;  // initialize() 未呼び出し
    const SettingValues& settings = ProfileManager::instance().settings();
    QByteArray utf8 = text.toUtf8();
    char* jsonStr = nullptr;
    VoicevoxResultCode rc = fn_create_audio_query_(
        synthesizer_, utf8.constData(),
        static_cast<VoicevoxStyleId>(settings.vvox.speakerId), &jsonStr);
    if (rc != VOICEVOX_RESULT_OK || !jsonStr) return static_cast<int>(rc);
    outJson = QString::fromUtf8(jsonStr);
    fn_json_free_(jsonStr);
    return 0;
}

bool VoiceVoxCoreWrapper::synthesizeJson(const QString& json, QByteArray& outWav) {
    QMutexLocker locker(&mutex_);
    if (!synthesizer_ || !fn_synthesizer_synthesis_ || !fn_make_synth_opts_) return false;
    const SettingValues& settings = ProfileManager::instance().settings();
    QByteArray utf8 = json.toUtf8();
    uint8_t* wavPtr = nullptr;
    uintptr_t wavSize = 0;
    VoicevoxSynthesisOptions opts = fn_make_synth_opts_();
    VoicevoxResultCode rc = fn_synthesizer_synthesis_(
        synthesizer_, utf8.constData(),
        static_cast<VoicevoxStyleId>(settings.vvox.speakerId), opts, &wavSize, &wavPtr);
    if (rc != VOICEVOX_RESULT_OK || !wavPtr) return false;
    outWav = QByteArray(reinterpret_cast<const char*>(wavPtr), static_cast<int>(wavSize));
    fn_wav_free_(wavPtr);
    return true;
}

bool VoiceVoxCoreWrapper::resolveFunctions() {
    fn_make_load_onnx_opts_    = reinterpret_cast<FnMakeLoadOnnxOpts>(lib_.resolve("voicevox_make_default_load_onnxruntime_options"));
    fn_onnxruntime_load_once_  = reinterpret_cast<FnLoadOnnxruntime>(lib_.resolve("voicevox_onnxruntime_load_once"));
    fn_open_jtalk_rc_new_      = reinterpret_cast<FnOpenJtalkNew>(lib_.resolve("voicevox_open_jtalk_rc_new"));
    fn_open_jtalk_rc_delete_   = reinterpret_cast<FnOpenJtalkDelete>(lib_.resolve("voicevox_open_jtalk_rc_delete"));
    fn_make_initialize_opts_   = reinterpret_cast<FnMakeInitOpts>(lib_.resolve("voicevox_make_default_initialize_options"));
    fn_synthesizer_new_        = reinterpret_cast<FnSynthesizerNew>(lib_.resolve("voicevox_synthesizer_new"));
    fn_synthesizer_delete_     = reinterpret_cast<FnSynthesizerDelete>(lib_.resolve("voicevox_synthesizer_delete"));
    fn_voice_model_file_open_  = reinterpret_cast<FnVoiceModelOpen>(lib_.resolve("voicevox_voice_model_file_open"));
    fn_synthesizer_load_model_ = reinterpret_cast<FnVoiceModelLoad>(lib_.resolve("voicevox_synthesizer_load_voice_model"));
    fn_voice_model_file_delete_= reinterpret_cast<FnVoiceModelDelete>(lib_.resolve("voicevox_voice_model_file_delete"));
    fn_voice_model_file_metas_ = reinterpret_cast<FnVoiceModelMetas>(lib_.resolve("voicevox_voice_model_file_create_metas_json"));
    fn_create_audio_query_     = reinterpret_cast<FnCreateAudioQuery>(lib_.resolve("voicevox_synthesizer_create_audio_query"));
    fn_create_audio_query_from_kana_ = reinterpret_cast<FnCreateAudioQueryFromKana>(lib_.resolve("voicevox_synthesizer_create_audio_query_from_kana"));
    fn_synthesizer_synthesis_  = reinterpret_cast<FnSynthesis>(lib_.resolve("voicevox_synthesizer_synthesis"));
    fn_make_synth_opts_        = reinterpret_cast<FnMakeSynthOpts>(lib_.resolve("voicevox_make_default_synthesis_options"));
    fn_json_free_              = reinterpret_cast<FnJsonFree>(lib_.resolve("voicevox_json_free"));
    fn_wav_free_               = reinterpret_cast<FnWavFree>(lib_.resolve("voicevox_wav_free"));
    fn_get_version_            = reinterpret_cast<FnGetVersion>(lib_.resolve("voicevox_get_version"));

    bool ok = fn_make_load_onnx_opts_   && fn_onnxruntime_load_once_ &&
              fn_open_jtalk_rc_new_     && fn_open_jtalk_rc_delete_  &&
              fn_make_initialize_opts_  && fn_synthesizer_new_       && fn_synthesizer_delete_ &&
              fn_voice_model_file_open_ && fn_synthesizer_load_model_&& fn_voice_model_file_delete_ &&
              fn_create_audio_query_   && fn_synthesizer_synthesis_  &&
              fn_make_synth_opts_      && fn_json_free_              && fn_wav_free_;
    if (!ok)
        qWarning() << "[VoiceVox] Symbol resolution failed";
    return ok;
}
#endif
