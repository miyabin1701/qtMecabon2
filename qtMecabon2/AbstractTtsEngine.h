#pragma once

#include <QString>
#include <QStringList>

// 音声合成エンジンの共通インターフェース
class AbstractTtsEngine {
public:
    virtual ~AbstractTtsEngine() = default;

    // 音声合成を行う
    virtual bool synthesize(const QString& text, QString& kanaText, QByteArray& outWav) = 0;

    // 音声モデルの事前読み込み（必要なら）
    virtual bool preload() { return true; }  // デフォルトは何もしない

    // 音声モデルの一覧を返す（VoiceVoxなどのため）
    virtual QStringList availableSpeakerNames() const { return {}; }

    // モデルの切り替え（VoiceVoxなど）
    virtual bool selectSpeaker(int speakerId) { Q_UNUSED(speakerId); return true; }
};
