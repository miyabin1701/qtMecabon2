#ifndef AIANALYSISREQUEST_H
#define AIANALYSISREQUEST_H

#include <QString>

struct AiAnalysisRequest {
    int lineNumber;
    QString originalText;     // 元の漢字混じり文章（分かち書き済み）
    QString mecabKana;        // MeCabによるかな（分かち書き済み）
    QString openJTalkKana;    // OpenJTalkによるかな（VoiceVox経由）
};


#endif // AIANALYSISREQUEST_H
