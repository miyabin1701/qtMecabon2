// AccentAdjustDialog.cpp
#include "AccentAdjustDialog.h"
#include "VoiceVoxCoreWrapper.h"
#include "Globals.h"
#include "PlaybackEntry.h"
#include "profilemanager.h"
#include "playbackthread.h"
#include <QtConcurrent/QtConcurrent>
#include "portaudio/include/portaudio.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QMessageBox>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QTextStream>
#include <QSet>
#include <QFont>

// ── ヘルパ：カタカナ文字列の拍数を計算 ──────────────────────────────
static int calcMoraCount(const QString& kana) {
    int count = 0;
    for (const QChar& c : kana) {
        ushort u = c.unicode();
        if (u >= 0x30A0 && u <= 0x30FF)
            count++;
    }
    return qMax(count, 1);
}

// ── ヘルパ：mora i が高音かどうか ───────────────────────────────────
static bool isHighMora(int i, int accentType) {
    if (accentType == 0) return (i > 0);
    if (accentType == 1) return (i == 0);
    return (i > 0 && i < accentType);
}

// ── ヘルパ：アクセント型の型名 ──────────────────────────────────────
static QString accentTypeName(int accent, int mora) {
    if (accent == 0)      return QStringLiteral("平板型");
    if (accent == 1)      return QStringLiteral("頭高型");
    if (accent == mora)   return QStringLiteral("尾高型");
    return QStringLiteral("中高型");
}

// ── ヘルパ：H/L パターン文字列を生成 ────────────────────────────────
static QString hlPattern(int accentType, int moraCount) {
    QString pat;
    for (int i = 0; i < moraCount; i++)
        pat += isHighMora(i, accentType) ? 'H' : 'L';
    return pat;
}

// ── コンストラクタ ───────────────────────────────────────────────────
AccentAdjustDialog::AccentAdjustDialog(const QString& filePath, int lineNumber,
                                       const QString& surface, const QString& yomi,
                                       const QString& accentStr,
                                       QWidget* parent)
    : QDialog(parent)
    , filePath_(filePath)
    , lineNumber_(lineNumber)
    , surface_(surface)
    , yomi_(yomi)
{
    setWindowTitle(tr("アクセント調整"));
    setMinimumWidth(340);

    QStringList parts = accentStr.split('/');
    origAccent_ = parts.value(0).toInt();
    moraCount_  = parts.size() >= 2 ? parts.value(1).toInt() : calcMoraCount(yomi);

    auto* layout = new QVBoxLayout(this);

    // 語彙・読み
    auto* grid = new QGridLayout;
    grid->addWidget(new QLabel(tr("語彙：")), 0, 0);
    surfaceLabel_ = new QLabel(surface_);
    surfaceLabel_->setStyleSheet("font-weight:bold; font-size:14pt;");
    grid->addWidget(surfaceLabel_, 0, 1);
    grid->addWidget(new QLabel(tr("読み：")), 1, 0);
    yomiLabel_ = new QLabel(yomi_);
    grid->addWidget(yomiLabel_, 1, 1);
    layout->addLayout(grid);

    layout->addSpacing(8);

    // アクセント選択コンボボックス
    // 各項目: "LHHH  0型（平板型）"
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel(tr("アクセント：")));
    accentCombo_ = new QComboBox;
    accentCombo_->setFont(QFont("Courier New", 10));
    QSet<QString> seenPats;
    int selectIdx = 0;
    for (int a = 0; a <= moraCount_; a++) {
        QString pat  = hlPattern(a, moraCount_);
        if (seenPats.contains(pat)) continue;
        seenPats.insert(pat);
        QString name = accentTypeName(a, moraCount_);
        accentCombo_->addItem(QString("%1  %2型（%3）").arg(pat).arg(a).arg(name), a);
        if (a == origAccent_) selectIdx = accentCombo_->count() - 1;
    }
    accentCombo_->setCurrentIndex(selectIdx);
    row->addWidget(accentCombo_, 1);
    layout->addLayout(row);

    layout->addSpacing(8);

    // ボタン行
    auto* btnRow = new QHBoxLayout;
    playBtn_   = new QPushButton(tr("▶ 再生"));
    okBtn_     = new QPushButton(tr("確定"));
    cancelBtn_ = new QPushButton(tr("キャンセル"));
    okBtn_->setDefault(true);
    btnRow->addWidget(playBtn_);
    btnRow->addStretch();
    btnRow->addWidget(okBtn_);
    btnRow->addWidget(cancelBtn_);
    layout->addLayout(btnRow);

    auto* note = new QLabel(tr("※ 確定後、辞書ビルドを実行すると反映されます。"));
    note->setStyleSheet("color: gray; font-size: 9pt;");
    layout->addWidget(note);

    connect(playBtn_,   &QPushButton::clicked, this, &AccentAdjustDialog::onPlay);
    connect(okBtn_,     &QPushButton::clicked, this, &AccentAdjustDialog::onAccept);
    connect(cancelBtn_, &QPushButton::clicked, this, &QDialog::reject);
}

// ── VoiceVox 再生 ────────────────────────────────────────────────────
void AccentAdjustDialog::onPlay() {
    synthesizeAndPlay(accentCombo_->currentData().toInt());
}

void AccentAdjustDialog::synthesizeAndPlay(int accentType) {
    auto& vvox = VoiceVoxCoreWrapper::instance();
    if (!vvox.isLoaded()) {
        QMessageBox::warning(this, tr("エラー"), tr("VoiceVox がロードされていません。"));
        return;
    }
    if (!vvox.isInitialized()) {
        const SettingValues& settings = ProfileManager::instance().settings();
        if (!vvox.initialize(settings.vvox.speakerId, settings.vvox.useGpu)) {
            QMessageBox::warning(this, tr("エラー"), tr("VoiceVox の初期化に失敗しました。"));
            return;
        }
    }

    QString jsonStr;
    int aqRc = vvox.audioQueryJson(surface_, jsonStr);
    if (aqRc != 0) {
        QMessageBox::warning(this, tr("エラー"),
            tr("audioQuery に失敗しました。(rc=%1, text=%2)").arg(aqRc).arg(surface_));
        return;
    }

    QJsonParseError parseErr;
    QJsonDocument doc = QJsonDocument::fromJson(jsonStr.toUtf8(), &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        QMessageBox::warning(this, tr("エラー"), tr("audioQuery JSON の解析に失敗しました。"));
        return;
    }

    QJsonObject obj = doc.object();
    QJsonArray phrases = obj["accent_phrases"].toArray();
    if (!phrases.isEmpty()) {
        QJsonObject phrase = phrases[0].toObject();
        phrase["accent"] = accentType;

        QJsonArray moras = phrase["moras"].toArray();
        int n = moras.size();

        double highPitch = 0.0;
        int highCnt = 0;
        for (int i = 0; i < n; i++) {
            double p = moras[i].toObject()["pitch"].toDouble();
            if (p > 0.1) { highPitch += p; highCnt++; }
        }
        highPitch = (highCnt > 0) ? highPitch / highCnt : 5.5;
        double lowPitch = highPitch * 0.75;

        QJsonArray newMoras;
        for (int i = 0; i < n; i++) {
            bool high = isHighMora(i, accentType);
            QJsonObject mora = moras[i].toObject();
            mora["pitch"] = high ? highPitch : lowPitch;
            newMoras.append(mora);
        }
        phrase["moras"] = newMoras;
        phrases[0] = phrase;
        obj["accent_phrases"] = phrases;
        doc.setObject(obj);
    }

    QByteArray wav;
    if (!vvox.synthesizeJson(QString::fromUtf8(doc.toJson(QJsonDocument::Compact)), wav)) {
        QMessageBox::warning(this, tr("エラー"), tr("音声合成に失敗しました。"));
        return;
    }

    QtConcurrent::run([wav]() {
        WavInfo info;
        if (!info.parse(wav)) return;

        PaStreamParameters params;
        params.device = Pa_GetDefaultOutputDevice();
        if (params.device == paNoDevice) return;
        params.channelCount = info.numChannels;
        params.sampleFormat = info.sampleFormat;
        params.suggestedLatency = Pa_GetDeviceInfo(params.device)->defaultLowOutputLatency;
        params.hostApiSpecificStreamInfo = nullptr;

        PaStream* stream = nullptr;
        if (Pa_OpenStream(&stream, nullptr, &params,
                          info.sampleRate, info.frameCount,
                          paClipOff, nullptr, nullptr) != paNoError) return;

        Pa_StartStream(stream);
        Pa_WriteStream(stream, wav.constData() + info.dataOffset, info.frameCount);
        Pa_StopStream(stream);
        Pa_CloseStream(stream);
    });
}

// ── CSV 書き換えて確定 ───────────────────────────────────────────────
void AccentAdjustDialog::onAccept() {
    int newAccent = accentCombo_->currentData().toInt();

    QFile file(filePath_);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::warning(this, tr("エラー"),
            tr("ファイルを開けません:\n%1").arg(filePath_));
        return;
    }
    QStringList lines;
    QTextStream in(&file);
    in.setEncoding(QStringConverter::Utf8);
    while (!in.atEnd())
        lines.append(in.readLine());
    file.close();

    int idx = lineNumber_ - 1;
    if (idx < 0 || idx >= lines.size()) {
        QMessageBox::warning(this, tr("エラー"),
            tr("行番号 %1 が範囲外です。").arg(lineNumber_));
        return;
    }

    QStringList fields = lines[idx].split(',');
    if (fields.size() < 14) {
        QMessageBox::warning(this, tr("エラー"), tr("CSV フィールド数が不足しています。"));
        return;
    }

    QString oldAccent = fields[13];
    QString newAccentStr;
    if (oldAccent.contains('/')) {
        QString mora = oldAccent.section('/', 1);
        newAccentStr = QString("%1/%2").arg(newAccent).arg(mora);
    } else {
        newAccentStr = QString::number(newAccent);
    }
    fields[13] = newAccentStr;
    lines[idx] = fields.join(',');

    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        QMessageBox::warning(this, tr("エラー"),
            tr("ファイルへの書き込みに失敗しました:\n%1").arg(filePath_));
        return;
    }
    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    for (const QString& line : lines)
        out << line << "\n";
    file.close();

    accept();
}
