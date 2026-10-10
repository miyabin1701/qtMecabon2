// 組み込みステップ4: 複数語彙(表記)ヘッドを一括管理し、1回のBERTエンコーダ呼び出しで
// 文中に出現する全ての対応表記を判定するラッパー。yomikataのfurigana()相当。
//
// 設計方針:
// - WordPiece分割・エンコーダ推論は1文につき1回だけ実行する(表記ごとに繰り返さない)。
// - input_ids中で「ロードされた語彙ヘッドのいずれかの表記」と完全一致するトークンを
//   全て走査し、見つかった位置ごとにそのヘッドで推論する。
// - 同じ表記が複数回出現する場合は、出現順に全て推論結果を返す(先頭だけを見ない)。
#pragma once

#include <windows.h>

#include <cstdint>
#include <algorithm>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include "encoder_infer.h"
#include "head_loader.h"
#include "wordpiece_tokenizer.h"

namespace fs = std::filesystem;

struct SurfacePrediction {
    std::string surface;
    int64_t position;
    std::string reading;
};

class MultiVocabPredictor {
public:
    MultiVocabPredictor(const fs::path& onnxDir, BertEncoderSession& encoder, WordpieceTokenizer& wordpiece)
        : encoder_(encoder), wordpiece_(wordpiece) {
        clsId_ = wordpiece_.tokenToId("[CLS]");
        sepId_ = wordpiece_.tokenToId("[SEP]");
        onnxDir_ = onnxDir;
    }

    // ヘッドを持つ表記を追加登録する(初回参照時に自動ロードもされるが、明示登録も可)。
    void loadHead(const std::string& surface) {
        if (heads_.find(surface) != heads_.end()) return;
        fs::path headPath = onnxDir_ / (L"head_" + toWide(surface) + L".bin");
        heads_.emplace(surface, loadVocabHead(headPath));
        surfaceIds_[surface] = wordpiece_.tokenToId(surface);
    }

    // 学習ヘッドが指定読みをクラスとして持つか確認する。
    // MeCab元読みがクラスに無いヘッドで上書きすると、その読みを必ず壊すため、
    // ランタイム側の安全弁に使用する。
    bool hasClass(const std::string& surface, const std::string& reading) const {
        const auto it = heads_.find(surface);
        if (it == heads_.end()) return false;
        const auto& classes = it->second.classes;
        return std::find(classes.begin(), classes.end(), reading) != classes.end();
    }

    // MeCab単語列(既に分かち書き済み)を受け取り、登録済み表記のうち文中に現れた
    // 全ての出現について読みを推論して返す。
    std::vector<SurfacePrediction> predict(const std::vector<std::string>& words) {
        std::vector<int64_t> inputIds;
        inputIds.push_back(clsId_);
        for (const auto& w : words) {
            for (int32_t id : wordpiece_.tokenizeWord(w)) inputIds.push_back(id);
        }
        inputIds.push_back(sepId_);
        std::vector<int64_t> attentionMask(inputIds.size(), 1);

        int64_t seqLen = 0, hiddenDim = 0;
        std::vector<float> hidden = encoder_.run(inputIds, attentionMask, seqLen, hiddenDim);

        std::vector<SurfacePrediction> results;
        for (size_t pos = 0; pos < inputIds.size(); ++pos) {
            for (const auto& [surface, id] : surfaceIds_) {
                if (inputIds[pos] != id) continue;
                const float* vec = hidden.data() + pos * hiddenDim;
                results.push_back({surface, static_cast<int64_t>(pos), heads_.at(surface).predict(vec)});
            }
        }
        return results;
    }

private:
    static std::wstring toWide(const std::string& s) {
        if (s.empty()) return L"";
        int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring out(len, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
        return out;
    }

    BertEncoderSession& encoder_;
    WordpieceTokenizer& wordpiece_;
    fs::path onnxDir_;
    int64_t clsId_, sepId_;
    std::unordered_map<std::string, VocabHead> heads_;
    std::unordered_map<std::string, int32_t> surfaceIds_;
};
