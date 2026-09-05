#include "llamawrapper.h"
#include "profilemanager.h"
#include <QFile>
#include <QTextStream>
#include <QStringConverter>
#include <algorithm>

#if 0

LlamaWrapper::LlamaWrapper() {}

LlamaWrapper::~LlamaWrapper() {
    if (ctx) llama_free(ctx);
    if (model) llama_free_model(model);
}

LlamaWrapper& LlamaWrapper::instance() {
    static LlamaWrapper instance;
    return instance;
}

bool LlamaWrapper::ensureInitialized() {
    if (initialized) return true;

    const SettingValues& settings = ProfileManager::instance().settings();

    llama_model_params model_params = llama_model_default_params();
    model = llama_load_model_from_file(settings.llama.modelPath.toStdString().c_str(), model_params);
    if (!model) {
        qWarning() << "モデルのロードに失敗";
        return false;
    }

    llama_context_params ctx_params = llama_context_default_params();
    ctx = llama_new_context_with_model(model, ctx_params);
    if (!ctx) {
        qWarning() << "コンテキストの作成に失敗";
        llama_free_model(model);
        model = nullptr;
        return false;
    }

    initialized = true;
    return true;
}


QString LlamaWrapper::decodeToken(int token) {
    char token_str[256] = {};

    const llama_vocab* vocab = llama_model_get_vocab(llama_get_model(ctx));
	int written = llama_token_to_piece(vocab, token, token_str, sizeof(token_str), 0, false);
    return written > 0 ? QString::fromUtf8(token_str, written) : QString();
}

//int llama_decode(llama_context * ctx, const llama_batch & batch);

QString LlamaWrapper::runPrompt(const QString& prompt) {
    if (!ensureInitialized()) {
        qWarning() << "Llama not initialized.";
        return QString();
    }

    QByteArray utf8Prompt = prompt.toUtf8();
    const struct llama_vocab* vocab = llama_model_get_vocab(model);

    std::vector<llama_token> tokens(4096);
    int n_tokens = llama_tokenize(
        vocab,
        utf8Prompt.constData(),
        utf8Prompt.size(),
        tokens.data(),
        tokens.size(),
        true,  // add_bos
        false  // special
    );

    if (n_tokens <= 0) {
        qWarning() << "Tokenization failed";
        return QString();
    }

    tokens.resize(n_tokens);

    // llama_batch の初期化（n_tokens 個、n_past=0、1シーケンス）
    llama_batch batch = llama_batch_init(n_tokens, 0, 1);
    for (int i = 0; i < n_tokens; ++i) {
//	    llama_batch_add(&batch, tokens[i], i, {0}, false);
        batch.token[i]  = tokens[i];
        batch.pos[i]    = i;     // トークン位置（0から順に）
		batch.seq_id[i] = new llama_seq_id[1];  // 1要素の配列を確保
		batch.seq_id[i][0] = 0;                 // 単一シーケンスID = 0
		batch.logits[i] = true; 
    }
	batch.n_tokens = n_tokens;

    int status = llama_decode(ctx, batch);
    llama_batch_free(batch);

    if (status != 0) {
        qWarning() << "llama_decode failed: " << status;
		for (int i = 0; i < n_tokens; ++i) {
			delete[] batch.seq_id[i];
		}
		return QString();
    }

    // 出力生成トークンの収集
    QString result;
    const int max_output_tokens = 100;
    for (int i = 0; i < max_output_tokens; ++i) {
		const llama_vocab * vocab = llama_model_get_vocab(model);
		int vocab_size = llama_n_vocab(vocab);  // モデルから語彙数を取得
		const float* logits = llama_get_logits(ctx);

		int max_index = 0;
		float max_logit = logits[0];

		for (int i = 1; i < vocab_size; ++i) {
			if (logits[i] > max_logit) {
				max_logit = logits[i];
				max_index = i;
			}
		}

		llama_token next_token = max_index;

        if (next_token == llama_token_eos(vocab))  // 終了トークンなら中断
            break;

        char token_str[512] = {};
        llama_token_to_piece(vocab, next_token, token_str, sizeof(token_str), 0, false);
        result += QString::fromUtf8(token_str);

        // 推論状態を更新（次のトークンを入力として追加）
        llama_batch one_token = llama_batch_init(1, i + n_tokens, 1);
        one_token.token[0] = next_token;
        one_token.pos[0] = i + n_tokens;
        one_token.seq_id[0] = 0;

        if (llama_decode(ctx, one_token) != 0) {
            qWarning() << "llama_decode failed during generation.";
            llama_batch_free(one_token);
            break;
        }

        llama_batch_free(one_token);
    }
	for (int i = 0; i < n_tokens; ++i) {
		delete[] batch.seq_id[i];
	}

    return result.trimmed();
}

QString LlamaWrapper::inferKana(const QString& sentence, const QString& targetWord) {
    if (!ctx || !model) {
        if (!ensureInitialized()) return QString();
    }

    QString prompt = QStringLiteral(
        "次の文に含まれる語「%1」の読みをひらがなで答えてください。\n文：%2\n読み："
    ).arg(targetWord, sentence);

    QString result = runPrompt(prompt).trimmed();

    QFile logFile("llama_prompt_debug.log");
    if (logFile.open(QIODevice::Append | QIODevice::Text)) {
        QTextStream out(&logFile);
        out.setEncoding(QStringConverter::Encoding::Utf8);
        out << "▼ prompt:\n" << prompt << "\n";
        out << "▲ response: " << result << "\n";
        out << "----------------------------------------\n";
		out.flush();  // ★ flush を追加
    }

    return result;
}

#endif
