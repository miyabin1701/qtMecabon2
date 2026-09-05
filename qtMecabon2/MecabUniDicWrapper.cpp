// MecabDllWrapper.cpp

#include "MecabUniDicWrapper.h"
#include "ProfileManager.h"
#include <QDebug>

MecabUniDicWrapper::MecabUniDicWrapper() {}

MecabUniDicWrapper::~MecabUniDicWrapper() {
    unload();
}

MecabUniDicWrapper& MecabUniDicWrapper::instance() {
    static MecabUniDicWrapper instance;
    return instance;
}

bool MecabUniDicWrapper::load(const QString& dllPath) {
    if (m_handle) return true;

    m_handle = LoadLibraryW(reinterpret_cast<LPCWSTR>(dllPath.utf16()));
    if (!m_handle) {
        qWarning() << "Failed to load DLL:" << dllPath;
        return false;
    }

    return resolve();
}

void MecabUniDicWrapper::unload() {
    if (m_handle) {
        FreeLibrary(m_handle);
        m_handle = nullptr;
    }
}

bool MecabUniDicWrapper::isLoaded() const {
    return m_handle != nullptr;
}

bool MecabUniDicWrapper::resolve() {
    fpmecab_model_new = reinterpret_cast<mecab_model_t* (*)(int argc, char **argv)>(GetProcAddress(m_handle, "mecab_model_new"));
    fpmecab_model_new_tagger = reinterpret_cast<mecab_t* (*)(mecab_model_t*)>(GetProcAddress(m_handle, "mecab_model_new_tagger"));
    fpmecab_model_new_lattice = reinterpret_cast<mecab_lattice_t* (*)(mecab_model_t*)>(GetProcAddress(m_handle, "mecab_model_new_lattice"));
    fpmecab_model_destroy = reinterpret_cast<void (*)(mecab_model_t*)>(GetProcAddress(m_handle, "mecab_model_destroy"));
    fpmecab_lattice_destroy = reinterpret_cast<void (*)(mecab_lattice_t*)>(GetProcAddress(m_handle, "mecab_lattice_destroy"));
    fpmecab_lattice_get_bos_node = reinterpret_cast<const mecab_node_t* (*)(mecab_lattice_t*)>(GetProcAddress(m_handle, "mecab_lattice_get_bos_node"));
    fpmecab_lattice_set_sentence = reinterpret_cast<void (*)(mecab_lattice_t*, const char*)>(GetProcAddress(m_handle, "mecab_lattice_set_sentence"));
    fpmecab_parse_lattice = reinterpret_cast<void (*)(mecab_t*, mecab_lattice_t*)>(GetProcAddress(m_handle, "mecab_parse_lattice"));
    fpmecab_destroy = reinterpret_cast<void (*)(mecab_t*)>(GetProcAddress(m_handle, "mecab_destroy"));
    fpmecab_sparse_tostr = reinterpret_cast<const char* (*)(mecab_t*, const char *)>(GetProcAddress(m_handle, "mecab_sparse_tostr"));

    return fpmecab_model_new && fpmecab_model_new_tagger && fpmecab_model_new_lattice &&
           fpmecab_model_destroy && fpmecab_lattice_destroy && fpmecab_lattice_get_bos_node &&
           fpmecab_lattice_set_sentence && fpmecab_parse_lattice && fpmecab_destroy && fpmecab_sparse_tostr;
}

mecab_model_t* MecabUniDicWrapper::createModel(int argc, char **argv) {
    if (!fpmecab_model_new) return nullptr;
	return fpmecab_model_new(argc, argv);
}

void MecabUniDicWrapper::destroyModel(mecab_model_t* model) {
    if (fpmecab_model_destroy && model) {
        fpmecab_model_destroy(model);
    }
}

void MecabUniDicWrapper::mecab_destroy(mecab_t *mecab) {
    if (fpmecab_destroy && mecab) {
        fpmecab_destroy(mecab);
    }
}

mecab_t* MecabUniDicWrapper::createTagger(mecab_model_t* model) {
    return fpmecab_model_new_tagger ? fpmecab_model_new_tagger(model) : nullptr;
}

mecab_lattice_t* MecabUniDicWrapper::createLattice(mecab_model_t* model) {
    return fpmecab_model_new_lattice ? fpmecab_model_new_lattice(model) : nullptr;
}

void MecabUniDicWrapper::destroyLattice(mecab_lattice_t* lattice) {
    if (fpmecab_lattice_destroy && lattice) {
        fpmecab_lattice_destroy(lattice);
    }
}

const mecab_node_t* MecabUniDicWrapper::getBosNode(mecab_lattice_t* lattice) {
    return fpmecab_lattice_get_bos_node ? fpmecab_lattice_get_bos_node(lattice) : nullptr;
}

void MecabUniDicWrapper::setSentence(mecab_lattice_t* lattice, const char* sentence) {
    if (fpmecab_lattice_set_sentence) {
        fpmecab_lattice_set_sentence(lattice, sentence);
    }
}

void MecabUniDicWrapper::parseLattice(mecab_t* tagger, mecab_lattice_t* lattice) {
    if (fpmecab_parse_lattice) {
        fpmecab_parse_lattice(tagger, lattice);
    }
}

mecab_model_t* MecabUniDicWrapper::getSharedModel()
{
    std::call_once(sharedInitFlag, [this]() {
        if (fpmecab_model_new) {
			QVector<QByteArray> argStorage;
			QVector<char*> argv;
			MecabUniDicWrapper::instance().buildArgumentsForModelNew(argStorage, argv);
            sharedModel_ = fpmecab_model_new(argv.size(), argv.data());
        }
    });
    return sharedModel_;
}

QString MecabUniDicWrapper::buildArgumentString() {
    const SettingValues& settings = ProfileManager::instance().settings();
    QStringList args;

    if (!settings.mecab.systemDictionaryFolder.isEmpty()) {
        QString sysDic = settings.mecab.systemDictionaryFolder;
        sysDic.replace("/", "\\");
        args << "-d" << QString("\"%1\"").arg(sysDic);  // ← \" でエスケープ

        QString rcPath = sysDic;
        int idx = rcPath.indexOf("\\final", Qt::CaseInsensitive);
        if (idx != -1) {
            rcPath.replace(idx, rcPath.length() - idx, "\\etc\\mecabrc");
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

void MecabUniDicWrapper::buildArgumentsForModelNew(QVector<QByteArray>& argStorage, QVector<char*>& argvOut)
{
    const SettingValues& settings = ProfileManager::instance().settings();

    QStringList args;
    args << "mecab";  // argv[0] にダミーコマンド名を入れる

    if (!settings.mecab.systemDictionaryFolder.isEmpty()) {
        QString sysDic = settings.mecab.systemDictionaryFolder;
        sysDic.replace("/", "\\");
        args << "-d" << sysDic;

        QString rcPath = sysDic;
        int idx = rcPath.indexOf("\\final", Qt::CaseInsensitive);
        if (idx != -1) {
            rcPath.replace(idx, rcPath.length() - idx, "\\etc\\mecabrc");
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

const char* MecabUniDicWrapper::mecab_sparse_tostr(mecab_t *mecab, const char *str)
{   if (fpmecab_sparse_tostr) {
        return ( fpmecab_sparse_tostr(mecab, str));
    }
	return NULL;
}
