// MecabParserThread.h
#include "PreVoiceVoxAnalysisThread.h"
#include "AnalysisThread.h"
#include "DbLookupThread.h"

#pragma once

#include <QThread>

// KatakanaChainHelper.h

#ifndef KATAKANACHAINHELPER_H
#define KATAKANACHAINHELPER_H

#include <QString>
#include <functional>
#include "AiAnalysisEntry.h"  // AiAnalysisEntry 構造体が定義されているヘッダーを include

class KatakanaChainHelper
{
public:
//    KatakanaChainHelper();

    // ノード単位で処理する：カタカナ語彙の連結処理
    void processNode(const QString& surface,
                     const QString& feature,
                     int lineNumber);

    // 外部から強制リセットしたいとき（次行開始時など）
    void reset();

private:
    bool active = false;
    QString originalText;
    QString mecabKana;
    int lineNumber = -1;
};

#endif // KATAKANACHAINHELPER_H

class MecabParserThread : public QThread
{
    Q_OBJECT
public:
    explicit MecabParserThread(QObject* parent = nullptr) : QThread(parent) {}
    void run() override;

signals:
    void requestFeed();
    void mecabLineParsed(const QString& line);
    void linePlaybackStarted(int lineNumber);  // TtsSynthesisThread からの中継
private slots:
    void onLinePlaybackStarted(int lineNumber);

private:
//	QString convertKanaToVoiceVoxStyle(const QString& src);
	PreVoiceVoxAnalysisThread* preVoiceVoxThread = nullptr;
	AnalysisThread *aiThread = nullptr;
	DbLookupThread* dbLookupThread = nullptr;   // ★ 並列DB検索スレッド
};
