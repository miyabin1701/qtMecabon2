#ifndef LLAMA_WRAPPER_H
#define LLAMA_WRAPPER_H

#if 0

#include "llama.h"  // llama_model_paramsなどが必要
#include <QString>
#include <QMutex>

class LlamaWrapper {
public:
    static LlamaWrapper& instance();

    bool ensureInitialized();  // llamaモデルの初期化

    // 推論：原文とターゲット語彙から仮名を推定
    QString inferKana(const QString& sentence, const QString& targetWord);

    // トークン→文字列
    QString decodeToken(int token);

private:
    LlamaWrapper();
    ~LlamaWrapper();

    QMutex mutex;
    llama_model* model = nullptr;
    llama_context* ctx = nullptr;
    bool initialized = false;

    // プロンプトを与えて実行
    QString runPrompt(const QString& prompt);
};

#endif

#endif // LLAMA_WRAPPER_H
