// ClaudeReadingClient.h
// Claude API を使って語彙の読みを問い合わせる非同期クライアント
#pragma once

#include <QObject>
#include <QString>

class QNetworkAccessManager;

class ClaudeReadingClient : public QObject {
    Q_OBJECT
public:
    explicit ClaudeReadingClient(QObject* parent = nullptr);

    // 非同期で Claude API に読み問い合わせ
    // surface : 問い合わせ語彙（例: "人気"）
    // context : 原文全体（例: "中には人気もなく"）
    // apiKey  : Anthropic API キー
    // model   : モデルID（空なら "claude-opus-4-6" を使用）
    void queryReading(const QString& surface, const QString& context,
                      const QString& apiKey, const QString& model);

signals:
    // 読み取得成功: surface と katakana 読みを返す
    void readingReady(const QString& surface, const QString& reading);
    // エラー発生
    void errorOccurred(const QString& message);

private:
    QNetworkAccessManager* nam_;
};
