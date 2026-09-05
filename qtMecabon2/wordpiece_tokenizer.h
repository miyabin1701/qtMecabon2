// 組み込みステップ3: BertJapaneseTokenizerのWordpieceTokenizerと同じ挙動の
// greedy longest-match-firstサブワード分割をC++で再現する。
//
// アルゴリズムはtransformers.models.bert_japanese.tokenization_bert_japanese.
// WordpieceTokenizer.tokenize()と1対1で対応(max_input_chars_per_word=100固定)。
// MeCabによる単語分割そのものはここでは扱わない(qtMecabon2本体には既存のMeCab
// ラッパーがあるため、その分かち書き結果を1単語ずつこのクラスに渡す想定)。
#pragma once

#include <cstdint>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

class WordpieceTokenizer {
public:
    explicit WordpieceTokenizer(const std::string& vocabPath, const std::string& unkToken = "[UNK]")
        : unkToken_(unkToken) {
        std::ifstream f(vocabPath);
        if (!f) throw std::runtime_error("語彙ファイルを開けません: " + vocabPath);
        std::string line;
        int32_t idx = 0;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();  // CRLF対策
            vocab_[line] = idx;
            idToToken_.push_back(line);
            ++idx;
        }
        auto it = vocab_.find(unkToken_);
        if (it == vocab_.end()) throw std::runtime_error("語彙に" + unkToken_ + "がありません");
        unkId_ = it->second;
    }

    int32_t tokenToId(const std::string& token) const {
        auto it = vocab_.find(token);
        return it != vocab_.end() ? it->second : unkId_;
    }

    // 1つのMeCab単語(既に分かち書き済み)をサブワードtoken id列に分割する。
    // Python版のUnicode文字単位(コードポイント単位)走査に合わせ、UTF-8を
    // コードポイント列にデコードしてから同じgreedyアルゴリズムを適用する。
    std::vector<int32_t> tokenizeWord(const std::string& word) const {
        std::vector<std::string> chars = splitUtf8Chars(word);
        constexpr size_t kMaxInputCharsPerWord = 100;

        if (chars.size() > kMaxInputCharsPerWord) {
            return {unkId_};
        }

        std::vector<int32_t> subTokens;
        size_t start = 0;
        while (start < chars.size()) {
            size_t end = chars.size();
            int32_t curId = -1;
            while (start < end) {
                std::string substr;
                for (size_t k = start; k < end; ++k) substr += chars[k];
                if (start > 0) substr = "##" + substr;
                auto it = vocab_.find(substr);
                if (it != vocab_.end()) {
                    curId = it->second;
                    break;
                }
                --end;
            }
            if (curId == -1) {
                return {unkId_};  // is_bad: 単語全体を[UNK]化
            }
            subTokens.push_back(curId);
            start = end;
        }
        return subTokens;
    }

private:
    static std::vector<std::string> splitUtf8Chars(const std::string& s) {
        std::vector<std::string> out;
        size_t i = 0;
        while (i < s.size()) {
            unsigned char c = static_cast<unsigned char>(s[i]);
            size_t len = 1;
            if ((c & 0x80) == 0x00) len = 1;
            else if ((c & 0xE0) == 0xC0) len = 2;
            else if ((c & 0xF0) == 0xE0) len = 3;
            else if ((c & 0xF8) == 0xF0) len = 4;
            out.push_back(s.substr(i, len));
            i += len;
        }
        return out;
    }

    std::unordered_map<std::string, int32_t> vocab_;
    std::vector<std::string> idToToken_;
    std::string unkToken_;
    int32_t unkId_ = 0;
};
