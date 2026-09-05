// MecabDllWrapper.h
#pragma once

#include <QString>
#include <Windows.h>
#include <mutex>
#include "mecab.h"

class MecabUniDicWrapper
{
public:
    MecabUniDicWrapper();
    ~MecabUniDicWrapper();
    static MecabUniDicWrapper& instance();  // ★

    bool load(const QString& dllPath);
    void unload();
    bool isLoaded() const;

    mecab_model_t* createModel(int argc, char **argv);
    mecab_model_t* getSharedModel();  // ★ 共有モデル取得（初期化されてなければ作成）
    void destroyModel(mecab_model_t* model);
	void mecab_destroy(mecab_t *mecab);
	const char* mecab_sparse_tostr(mecab_t *mecab, const char *str);

    mecab_t* createTagger(mecab_model_t* model);
    mecab_lattice_t* createLattice(mecab_model_t* model);
    void destroyLattice(mecab_lattice_t* lattice);
    const mecab_node_t* getBosNode(mecab_lattice_t* lattice);
    void setSentence(mecab_lattice_t* lattice, const char* sentence);
    void parseLattice(mecab_t* tagger, mecab_lattice_t* lattice);
	QString buildArgumentString();
	void buildArgumentsForModelNew(QVector<QByteArray>& argStorage, QVector<char*>& argvOut);

private:
    HMODULE m_handle = nullptr;

    // Function pointers
    mecab_model_t* (*fpmecab_model_new)(int argc, char **argv) = nullptr;
    mecab_t* (*fpmecab_model_new_tagger)(mecab_model_t*) = nullptr;
    mecab_lattice_t* (*fpmecab_model_new_lattice)(mecab_model_t*) = nullptr;
    void (*fpmecab_model_destroy)(mecab_model_t*) = nullptr;
    void (*fpmecab_lattice_destroy)(mecab_lattice_t*) = nullptr;
    const mecab_node_t* (*fpmecab_lattice_get_bos_node)(mecab_lattice_t*) = nullptr;
    void (*fpmecab_lattice_set_sentence)(mecab_lattice_t*, const char*) = nullptr;
    void (*fpmecab_parse_lattice)(mecab_t*, mecab_lattice_t*) = nullptr;
    void (*fpmecab_destroy)(mecab_t*) = nullptr;
    const char* (*fpmecab_sparse_tostr)(mecab_t*, const char *) = nullptr;

    bool resolve();
	// ★ 共有モデル
    std::once_flag sharedInitFlag;
    mecab_model_t* sharedModel_ = nullptr;

};
