// export_head_bin.pyが書き出すhead_<surface>.bin(独自バイナリ形式)を読み込む。
// フォーマットはexport_head_bin.py冒頭のコメント参照。
#pragma once

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

struct VocabHead {
    int32_t hiddenDim = 0;
    int32_t nClasses = 0;
    std::vector<float> weight;  // (nClasses x hiddenDim), 行優先
    std::vector<float> bias;    // (nClasses)
    std::vector<std::string> classes;

    // hidden: hiddenDim要素のベクトル。argmax(weight @ hidden + bias)のクラス名を返す。
    const std::string& predict(const float* hidden) const {
        int bestIdx = 0;
        float bestScore = -1e30f;
        for (int c = 0; c < nClasses; ++c) {
            float score = bias[c];
            const float* row = weight.data() + static_cast<size_t>(c) * hiddenDim;
            for (int h = 0; h < hiddenDim; ++h) {
                score += row[h] * hidden[h];
            }
            if (score > bestScore) {
                bestScore = score;
                bestIdx = c;
            }
        }
        return classes[bestIdx];
    }
};

inline VocabHead loadVocabHead(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        throw std::runtime_error("ヘッドファイルを開けません: " + path.string());
    }

    char magic[4];
    f.read(magic, 4);
    if (std::memcmp(magic, "VHED", 4) != 0) {
        throw std::runtime_error("不正なヘッドファイル形式: " + path.string());
    }

    VocabHead head;
    f.read(reinterpret_cast<char*>(&head.hiddenDim), sizeof(int32_t));
    f.read(reinterpret_cast<char*>(&head.nClasses), sizeof(int32_t));

    head.weight.resize(static_cast<size_t>(head.hiddenDim) * head.nClasses);
    f.read(reinterpret_cast<char*>(head.weight.data()), head.weight.size() * sizeof(float));

    head.bias.resize(head.nClasses);
    f.read(reinterpret_cast<char*>(head.bias.data()), head.bias.size() * sizeof(float));

    head.classes.reserve(head.nClasses);
    for (int i = 0; i < head.nClasses; ++i) {
        int32_t len = 0;
        f.read(reinterpret_cast<char*>(&len), sizeof(int32_t));
        std::string s(len, '\0');
        f.read(s.data(), len);
        head.classes.push_back(std::move(s));
    }

    if (!f) {
        throw std::runtime_error("ヘッドファイルの読み込みに失敗: " + path.string());
    }
    return head;
}
