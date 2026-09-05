// MecabDllWrapper.cpp

#include "MecabDllWrapper.h"
#include "ProfileManager.h"
#include <QDebug>

MecabDllWrapper::MecabDllWrapper() {}

MecabDllWrapper::~MecabDllWrapper() {
    unload();
}

MecabDllWrapper& MecabDllWrapper::instance() {
    static MecabDllWrapper instance;
    return instance;
}

bool MecabDllWrapper::load(const QString& dllPath) {
    // 辞書ビルド中は再ロードを拒否（sys.dic ロック防止）
    if (buildInProgress_) return false;
    if (m_handle) return true;

    m_handle = LoadLibraryW(reinterpret_cast<LPCWSTR>(dllPath.utf16()));
    if (!m_handle) {
        qWarning() << "Failed to load DLL:" << dllPath;
        return false;
    }

    return resolve();
}

void MecabDllWrapper::unload() {
    if (!m_handle) return;
    // 共有モデルを先に破棄してから DLL を解放（逆順だと dangling 関数ポインタ呼び出しになる）
    if (sharedModel_ && fpmecab_model_destroy) {
        fpmecab_model_destroy(sharedModel_);
        sharedModel_ = nullptr;
    }
    sharedInitialized_ = false;
    // 関数ポインタを全てクリア（解放後の誤呼び出し防止）
    fpmecab_model_new         = nullptr;
    fpmecab_model_new_tagger  = nullptr;
    fpmecab_model_new_lattice = nullptr;
    fpmecab_model_destroy     = nullptr;
    fpmecab_lattice_destroy   = nullptr;
    fpmecab_destroy           = nullptr;
    fpmecab_lattice_get_bos_node  = nullptr;
    fpmecab_lattice_get_begin_nodes = nullptr;
    fpmecab_lattice_set_sentence  = nullptr;
    fpmecab_parse_lattice     = nullptr;
    fpmecab_version           = nullptr;
    fpmecab_lattice_set_request_type = nullptr;
    fpmecab_lattice_add_request_type = nullptr;
    fpmecab_lattice_next      = nullptr;
    fpmecab_model_transition_cost = nullptr;
    FreeLibrary(m_handle);
    m_handle = nullptr;
}

bool MecabDllWrapper::isLoaded() const {
    return m_handle != nullptr;
}

bool MecabDllWrapper::resolve() {
    fpmecab_model_new = reinterpret_cast<mecab_model_t* (*)(int argc, char **argv)>(GetProcAddress(m_handle, "mecab_model_new"));
    fpmecab_model_new_tagger = reinterpret_cast<mecab_t* (*)(mecab_model_t*)>(GetProcAddress(m_handle, "mecab_model_new_tagger"));
    fpmecab_model_new_lattice = reinterpret_cast<mecab_lattice_t* (*)(mecab_model_t*)>(GetProcAddress(m_handle, "mecab_model_new_lattice"));
    fpmecab_model_destroy = reinterpret_cast<void (*)(mecab_model_t*)>(GetProcAddress(m_handle, "mecab_model_destroy"));
    fpmecab_lattice_destroy = reinterpret_cast<void (*)(mecab_lattice_t*)>(GetProcAddress(m_handle, "mecab_lattice_destroy"));
    fpmecab_destroy = reinterpret_cast<void (*)(mecab_t*)>(GetProcAddress(m_handle, "mecab_destroy"));
    fpmecab_lattice_get_bos_node = reinterpret_cast<const mecab_node_t* (*)(mecab_lattice_t*)>(GetProcAddress(m_handle, "mecab_lattice_get_bos_node"));
    fpmecab_lattice_get_begin_nodes = reinterpret_cast<const mecab_node_t* (*)(mecab_lattice_t*, size_t)>(GetProcAddress(m_handle, "mecab_lattice_get_begin_nodes"));
    fpmecab_lattice_set_sentence = reinterpret_cast<void (*)(mecab_lattice_t*, const char*)>(GetProcAddress(m_handle, "mecab_lattice_set_sentence"));
    fpmecab_parse_lattice = reinterpret_cast<void (*)(mecab_t*, mecab_lattice_t*)>(GetProcAddress(m_handle, "mecab_parse_lattice"));
    fpmecab_version = reinterpret_cast<const char * (*)()>(GetProcAddress(m_handle, "mecab_version"));
    fpmecab_lattice_set_request_type = reinterpret_cast<void (*)(mecab_lattice_t*, int)>(GetProcAddress(m_handle, "mecab_lattice_set_request_type"));
    fpmecab_lattice_add_request_type = reinterpret_cast<void (*)(mecab_lattice_t*, int)>(GetProcAddress(m_handle, "mecab_lattice_add_request_type"));
    fpmecab_lattice_next = reinterpret_cast<int (*)(mecab_lattice_t*)>(GetProcAddress(m_handle, "mecab_lattice_next"));
    fpmecab_model_transition_cost = reinterpret_cast<int (*)(mecab_model_t*, unsigned short, unsigned short)>(GetProcAddress(m_handle, "mecab_model_transition_cost"));

    return fpmecab_model_new && fpmecab_model_new_tagger && fpmecab_model_new_lattice &&
           fpmecab_model_destroy && fpmecab_lattice_destroy && fpmecab_lattice_get_bos_node &&
           fpmecab_lattice_set_sentence && fpmecab_parse_lattice && fpmecab_version;
}

mecab_model_t* MecabDllWrapper::createModel(int argc, char **argv) {
    if (!fpmecab_model_new) return nullptr;
	return fpmecab_model_new(argc, argv);
}

void MecabDllWrapper::destroyModel(mecab_model_t* model) {
    if (fpmecab_model_destroy && model) {
        fpmecab_model_destroy(model);
    }
}

mecab_t* MecabDllWrapper::createTagger(mecab_model_t* model) {
    return fpmecab_model_new_tagger ? fpmecab_model_new_tagger(model) : nullptr;
}

void MecabDllWrapper::destroyTagger(mecab_t* tagger) {
    if (m_handle && fpmecab_destroy && tagger) {
        fpmecab_destroy(tagger);
    }
}

mecab_lattice_t* MecabDllWrapper::createLattice(mecab_model_t* model) {
    return fpmecab_model_new_lattice ? fpmecab_model_new_lattice(model) : nullptr;
}

void MecabDllWrapper::destroyLattice(mecab_lattice_t* lattice) {
    if (m_handle && fpmecab_lattice_destroy && lattice) {
        fpmecab_lattice_destroy(lattice);
    }
}

const mecab_node_t* MecabDllWrapper::getBosNode(mecab_lattice_t* lattice) {
    return fpmecab_lattice_get_bos_node ? fpmecab_lattice_get_bos_node(lattice) : nullptr;
}

const mecab_node_t* MecabDllWrapper::getBeginNodes(mecab_lattice_t* lattice, size_t pos) {
    return fpmecab_lattice_get_begin_nodes ? fpmecab_lattice_get_begin_nodes(lattice, pos) : nullptr;
}

void MecabDllWrapper::setSentence(mecab_lattice_t* lattice, const char* sentence) {
    if (fpmecab_lattice_set_sentence) {
        fpmecab_lattice_set_sentence(lattice, sentence);
    }
}

void MecabDllWrapper::parseLattice(mecab_t* tagger, mecab_lattice_t* lattice) {
    if (fpmecab_parse_lattice) {
        fpmecab_parse_lattice(tagger, lattice);
    }
}

void MecabDllWrapper::latticeSetRequestType(mecab_lattice_t* lattice, int request_type) {
    if (fpmecab_lattice_set_request_type) fpmecab_lattice_set_request_type(lattice, request_type);
}

void MecabDllWrapper::latticeAddRequestType(mecab_lattice_t* lattice, int request_type) {
    if (fpmecab_lattice_add_request_type) fpmecab_lattice_add_request_type(lattice, request_type);
}

bool MecabDllWrapper::latticeNext(mecab_lattice_t* lattice) {
    return fpmecab_lattice_next ? fpmecab_lattice_next(lattice) != 0 : false;
}

int MecabDllWrapper::transitionCost(mecab_model_t* model, unsigned short rcAttr, unsigned short lcAttr) {
    return fpmecab_model_transition_cost ? fpmecab_model_transition_cost(model, rcAttr, lcAttr) : 0;
}

mecab_model_t* MecabDllWrapper::getSharedModel()
{
    // once_flag は再ロード後に再初期化できないため bool で管理する
    if (!sharedInitialized_ && fpmecab_model_new) {
        QVector<QByteArray> argStorage;
        QVector<char*> argv;
        buildArgumentsForModelNew(argStorage, argv);
        sharedModel_ = fpmecab_model_new(argv.size(), argv.data());
        sharedInitialized_ = true;
    }
    return sharedModel_;
}

QString MecabDllWrapper::buildArgumentString() {
    const SettingValues& settings = ProfileManager::instance().settings();
    QStringList args;

    if (!settings.mecab.systemDictionaryFolder.isEmpty()) {
        QString sysDic = settings.mecab.systemDictionaryFolder;
        sysDic.replace("/", "\\");
        args << "-d" << QString("\"%1\"").arg(sysDic);  // ← \" でエスケープ

        QString rcPath = sysDic;
        int idx = rcPath.indexOf("work\\", Qt::CaseInsensitive);
        if (idx != -1) {
            rcPath.replace(idx + 5, rcPath.length() - (idx + 5), "etc\\mecabrc");
            args << "-r" << QString("\"%1\"").arg(rcPath);  // ← \" に変更
        }
    }

#if 0
    if (!setting.userDictionaryPath.isEmpty()) {
        args << "-u" << QString("\\\"%1\\\"").arg(setting.userDictionaryPath);
    }
#endif

    return args.join(' ');
}

void MecabDllWrapper::buildArgumentsForModelNew(QVector<QByteArray>& argStorage, QVector<char*>& argvOut)
{
    const SettingValues& settings = ProfileManager::instance().settings();

    QStringList args;
    args << "mecab";  // argv[0] にダミーコマンド名を入れる

    if (!settings.mecab.systemDictionaryFolder.isEmpty()) {
        QString sysDic = settings.mecab.systemDictionaryFolder;
        sysDic.replace("/", "\\");
        args << "-d" << sysDic;

        QString rcPath = sysDic;
        int idx = rcPath.indexOf("work\\", Qt::CaseInsensitive);
        if (idx != -1) {
            rcPath.replace(idx + 5, rcPath.length() - (idx + 5), "etc\\mecabrc");
            args << "-r" << rcPath;
        }
    }

#if 0
    if (!setting.userDictionaryPath.isEmpty()) {
        args << "-u" << QString("\\\"%1\\\"").arg(setting.userDictionaryPath);
    }
#endif

    // バイナリ保持と argv[] 用に変換
    argStorage.clear();
    argvOut.clear();

    for (const QString& arg : args) {
        argStorage.append(arg.toUtf8());
        argvOut.append(argStorage.last().data());  // char* を追加
    }

    // 末尾に nullptr を追加する場合（必要なAPIであれば）
    // argvOut.append(nullptr);  // 通常は不要
}

QString MecabDllWrapper::mecabVersion() {
    if (fpmecab_version)
        return QString::fromUtf8(fpmecab_version());
    return "(未ロード)";
}
