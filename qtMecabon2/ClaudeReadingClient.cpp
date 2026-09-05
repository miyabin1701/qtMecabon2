// ClaudeReadingClient.cpp
#include "ClaudeReadingClient.h"
#include "ApiCostTracker.h"

#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrl>
#include <QDebug>

ClaudeReadingClient::ClaudeReadingClient(QObject* parent)
    : QObject(parent)
    , nam_(new QNetworkAccessManager(this))
{}

void ClaudeReadingClient::queryReading(const QString& surface, const QString& context,
                                        const QString& apiKey, const QString& model)
{
    if (apiKey.isEmpty()) {
        emit errorOccurred("API key is empty");
        return;
    }

    // プロンプト: カタカナ1語のみ返すよう指示
    const QString prompt = QString(
        "次の文中の「%1」の読みをカタカナ1語のみで答えてください（説明不要）。\n"
        "文：「%2」"
    ).arg(surface, context);

    // リクエストボディ
    QJsonObject textBlock;
    textBlock["type"] = "text";
    textBlock["text"] = prompt;

    QJsonObject userMsg;
    userMsg["role"]    = "user";
    userMsg["content"] = QJsonArray{ textBlock };

    const QString resolvedModel = model.isEmpty() ? QString("claude-haiku-4-5-20251001") : model;

    QJsonObject body;
    body["model"]      = resolvedModel;
    body["max_tokens"] = 64;
    body["messages"]   = QJsonArray{ userMsg };

    QNetworkRequest req(QUrl("https://api.anthropic.com/v1/messages"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("x-api-key",         apiKey.toUtf8());
    req.setRawHeader("anthropic-version", "2023-06-01");

    QNetworkReply* reply = nam_->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));

    const QString capturedSurface = surface;
    connect(reply, &QNetworkReply::finished, this, [this, reply, capturedSurface, resolvedModel]() {
        reply->deleteLater();

        if (reply->error() != QNetworkReply::NoError) {
            emit errorOccurred(reply->errorString());
            return;
        }

        const QByteArray data = reply->readAll();
        QJsonParseError parseErr;
        const QJsonDocument doc = QJsonDocument::fromJson(data, &parseErr);
        if (parseErr.error != QJsonParseError::NoError) {
            emit errorOccurred("JSON parse error: " + parseErr.errorString());
            return;
        }

        // 課金対象トークン数を反映（レスポンスが得られた時点で必ず課金されているため、
        // 以降のcontent解析の成否に関わらずここで計上する）
        const QJsonObject usage = doc.object()["usage"].toObject();
        if (!usage.isEmpty()) {
            ApiCostTracker::instance().addUsage(resolvedModel,
                usage["input_tokens"].toVariant().toLongLong(),
                usage["output_tokens"].toVariant().toLongLong());
        }

        const QJsonArray contentArr = doc.object()["content"].toArray();
        if (contentArr.isEmpty()) {
            emit errorOccurred("Empty content in response");
            return;
        }

        QString reading = contentArr[0].toObject()["text"].toString().trimmed();

        // カタカナ以外の文字を除去（句読点・改行・説明文など）
        static const QRegularExpression nonKatakana(R"([^ァ-ンヴーヷヸヹヺヽヾ])");
        reading.remove(nonKatakana);

        if (reading.isEmpty()) {
            emit errorOccurred("No katakana in response: " + contentArr[0].toObject()["text"].toString());
            return;
        }

        qDebug() << "[ClaudeReadingClient] surface=" << capturedSurface << " reading=" << reading;
        emit readingReady(capturedSurface, reading);
    });
}
