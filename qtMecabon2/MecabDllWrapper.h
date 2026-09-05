// MecabDllWrapper.h
#pragma once

#include <QString>
#include <Windows.h>
#include "mecab.h"

class MecabDllWrapper
{
public:
    MecabDllWrapper();
    ~MecabDllWrapper();
    static MecabDllWrapper& instance();  // ★

    bool load(const QString& dllPath);
    void unload();
    bool isLoaded() const;

    mecab_model_t* createModel(int argc, char **argv);
    mecab_model_t* getSharedModel();  // ★ 共有モデル取得（初期化されてなければ作成）
    void destroyModel(mecab_model_t* model);

    mecab_t* createTagger(mecab_model_t* model);
    void destroyTagger(mecab_t* tagger);
    mecab_lattice_t* createLattice(mecab_model_t* model);
    void destroyLattice(mecab_lattice_t* lattice);
    const mecab_node_t* getBosNode(mecab_lattice_t* lattice);
    const mecab_node_t* getBeginNodes(mecab_lattice_t* lattice, size_t pos);
    void setSentence(mecab_lattice_t* lattice, const char* sentence);
    void parseLattice(mecab_t* tagger, mecab_lattice_t* lattice);
    void latticeSetRequestType(mecab_lattice_t* lattice, int request_type);
    void latticeAddRequestType(mecab_lattice_t* lattice, int request_type);
    bool latticeNext(mecab_lattice_t* lattice);
    int transitionCost(mecab_model_t* model, unsigned short rcAttr, unsigned short lcAttr);
	QString buildArgumentString();
	void buildArgumentsForModelNew(QVector<QByteArray>& argStorage, QVector<char*>& argvOut);
	QString mecabVersion();

private:
    HMODULE m_handle = nullptr;

    // Function pointers
    mecab_model_t* (*fpmecab_model_new)(int argc, char **argv) = nullptr;
    mecab_t* (*fpmecab_model_new_tagger)(mecab_model_t*) = nullptr;
    mecab_lattice_t* (*fpmecab_model_new_lattice)(mecab_model_t*) = nullptr;
    void (*fpmecab_model_destroy)(mecab_model_t*) = nullptr;
    void (*fpmecab_lattice_destroy)(mecab_lattice_t*) = nullptr;
    void (*fpmecab_destroy)(mecab_t*) = nullptr;
    const mecab_node_t* (*fpmecab_lattice_get_bos_node)(mecab_lattice_t*) = nullptr;
    const mecab_node_t* (*fpmecab_lattice_get_begin_nodes)(mecab_lattice_t*, size_t) = nullptr;
    void (*fpmecab_lattice_set_sentence)(mecab_lattice_t*, const char*) = nullptr;
    void (*fpmecab_parse_lattice)(mecab_t*, mecab_lattice_t*) = nullptr;
    const char * (*fpmecab_version)() = nullptr;
    void (*fpmecab_lattice_set_request_type)(mecab_lattice_t*, int) = nullptr;
    void (*fpmecab_lattice_add_request_type)(mecab_lattice_t*, int) = nullptr;
    int  (*fpmecab_lattice_next)(mecab_lattice_t*) = nullptr;
    int  (*fpmecab_model_transition_cost)(mecab_model_t*, unsigned short, unsigned short) = nullptr;

    bool resolve();
    // ★ 共有モデル（once_flag は再ロード後も再初期化できるよう bool で管理）
    bool sharedInitialized_ = false;
    mecab_model_t* sharedModel_ = nullptr;
    // 辞書ビルド中フラグ: true の間は load() を拒否してロックを防ぐ
    bool buildInProgress_ = false;

public:
    void setBuildInProgress(bool b) { buildInProgress_ = b; }
    bool isBuildInProgress() const  { return buildInProgress_; }
};
