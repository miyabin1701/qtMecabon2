#pragma once

#include <QString>

struct VoiceEntry {
    int lineNumber = -1;
    QString kanaText;   // 読み仮名（OpenJTalk用）
    QString wavPath;    // 出力された wav ファイルパス
    int speakerId = 0;  // 使用する話者IDなど

    bool isValid() const {
        return !kanaText.isEmpty();
    }
};
