#include "AccentCorrectionDialog.h"
#include "VoiceVoxCoreWrapper.h"
#include "VoiceVoxApiSwitch.h"
#include "profilemanager.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFile>
#include <QTextStream>
#include <QMessageBox>
#include <QApplication>
#include <QtConcurrent>
#include <windows.h>   // PlaySound

// ============================================================
// ユーティリティ
// ============================================================

QStringList AccentCorrectionDialog::splitMorae(const QString& kana)
{
    // 小書きカナ(ァィゥェォャュョヮ)は直前モーラに付属
    static const QString smallKana = QStringLiteral("ァィゥェォャュョヮ");
    QStringList result;
    for (const QChar c : kana) {
        if (!result.isEmpty() && smallKana.contains(c))
            result.last() += c;
        else
            result.append(QString(c));
    }
    return result;
}

QString AccentCorrectionDialog::toHatsuon(const QString& kana)
{
    static const QString oRow = QStringLiteral("オコソトノホモヨロゴゾドボポヲ");
    static const QString uRow = QStringLiteral("ウクスツヌフムユルグズヅブプ");
    QString r;
    r.reserve(kana.size());
    for (int i = 0; i < kana.size(); ++i) {
        QChar c = kana[i];
        if (i + 1 < kana.size() && kana[i + 1] == u'\u30A6') {
            if (oRow.contains(c) || uRow.contains(c)) {
                r += c;
                r += QChar(u'\u30FC');
                ++i;
                continue;
            }
        }
        r += c;
    }
    return r;
}

bool AccentCorrectionDialog::isHighMora(int idx, int accentType, int moraCount)
{
    Q_UNUSED(moraCount)
    if (accentType == 0)      return (idx >= 1);          // 平板: L H H H...
    if (accentType == 1)      return (idx == 0);          // 頭高: H L L L...
    return (idx >= 1 && idx < accentType);                // 中高: L H...H L...
}

QString AccentCorrectionDialog::makePatternStr(int accentType, int moraCount)
{
    QString s;
    for (int i = 0; i < moraCount; ++i)
        s += isHighMora(i, accentType, moraCount)
             ? QStringLiteral("高") : QStringLiteral("低");
    return s;
}

// ============================================================
// コンストラクタ
// ============================================================

AccentCorrectionDialog::AccentCorrectionDialog(const QString& selectedText,
                                               QWidget* parent)
    : QDialog(parent)
    , selectedText_(selectedText)
{
    setWindowTitle(QStringLiteral("発音補正"));
    setModal(true);
    resize(600, 320);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(8);

    // ── 解析中メッセージ ──────────────────────────────────
    statusLabel_ = new QLabel(QStringLiteral("VoiceVox で解析中…"), this);
    statusLabel_->setStyleSheet(QStringLiteral("color:#cc6600;"));
    mainLayout->addWidget(statusLabel_);

    // ── 上段: トークン選択エリア ──────────────────────────
    mainLayout->addWidget(new QLabel(QStringLiteral("① 補正したい語彙をクリック:"), this));
    {
        auto* tokenScroll = new QScrollArea(this);
        tokenScroll->setFrameShape(QFrame::StyledPanel);
        tokenScroll->setWidgetResizable(true);
        tokenScroll->setMaximumHeight(70);
        tokenScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        tokenScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

        tokenArea_ = new QWidget(tokenScroll);
        tokenLayout_ = new QHBoxLayout(tokenArea_);
        tokenLayout_->setContentsMargins(4, 4, 4, 4);
        tokenLayout_->setSpacing(4);
        tokenLayout_->addStretch();
        tokenArea_->setLayout(tokenLayout_);
        tokenScroll->setWidget(tokenArea_);
        mainLayout->addWidget(tokenScroll);

        tokenBtnGroup_ = new QButtonGroup(this);
        tokenBtnGroup_->setExclusive(true);
        connect(tokenBtnGroup_, &QButtonGroup::idClicked,
                this, &AccentCorrectionDialog::onTokenSelected);
    }

    // ── 選択トークン情報 ──────────────────────────────────
    selectedInfo_ = new QLabel(QStringLiteral("← 語彙を選んでください"), this);
    selectedInfo_->setStyleSheet(QStringLiteral("color:gray;font-style:italic;"));
    mainLayout->addWidget(selectedInfo_);

    // ── 下段: アクセント型選択エリア ─────────────────────
    mainLayout->addWidget(new QLabel(QStringLiteral("② 型をクリックして試聴:"), this));
    {
        auto* accentScroll = new QScrollArea(this);
        accentScroll->setFrameShape(QFrame::StyledPanel);
        accentScroll->setWidgetResizable(true);
        accentScroll->setMaximumHeight(120);
        accentScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        accentScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

        accentArea_ = new QWidget(accentScroll);
        accentLayout_ = new QHBoxLayout(accentArea_);
        accentLayout_->setContentsMargins(4, 4, 4, 4);
        accentLayout_->setSpacing(6);
        accentLayout_->addStretch();
        accentArea_->setLayout(accentLayout_);
        accentScroll->setWidget(accentArea_);
        mainLayout->addWidget(accentScroll);

        accentBtnGroup_ = new QButtonGroup(this);
        accentBtnGroup_->setExclusive(true);
        connect(accentBtnGroup_, &QButtonGroup::idClicked,
                this, &AccentCorrectionDialog::onAccentButtonClicked);
    }

    // ── 区切り線 ─────────────────────────────────────────
    auto* line = new QFrame(this);
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    mainLayout->addWidget(line);

    // ── 注意事項 ─────────────────────────────────────────
    auto* noteLabel = new QLabel(
        QStringLiteral("⚠ 登録後は辞書ビルドを実行してください。ビルド完了後に読み上げへ反映されます。"),
        this);
    noteLabel->setStyleSheet(QStringLiteral("color:#888;font-size:8pt;"));
    noteLabel->setWordWrap(true);
    mainLayout->addWidget(noteLabel);

    // ── 登録 / キャンセル ────────────────────────────────
    {
        auto* row = new QHBoxLayout;
        row->addStretch();
        registerBtn_ = new QPushButton(QStringLiteral("登録"), this);
        registerBtn_->setEnabled(false);
        registerBtn_->setDefault(true);
        auto* cancelBtn = new QPushButton(QStringLiteral("キャンセル"), this);
        row->addWidget(registerBtn_);
        row->addWidget(cancelBtn);
        mainLayout->addLayout(row);
        connect(registerBtn_, &QPushButton::clicked,
                this, &AccentCorrectionDialog::onRegisterClicked);
        connect(cancelBtn, &QPushButton::clicked,
                this, &QDialog::reject);
    }

    setLayout(mainLayout);

    // 解析はバックグラウンドで実行、完了後 UI を更新
    QtConcurrent::run([this]() {
        const bool ok = analyzeWithVoiceVox(selectedText_);
        QMetaObject::invokeMethod(this, [this, ok]() {
            if (ok) {
                statusLabel_->setText(QStringLiteral("語彙を選択してください"));
                statusLabel_->setStyleSheet(QStringLiteral("color:gray;"));
                buildTokenButtons();
            } else {
                statusLabel_->setText(QStringLiteral(
                    "⚠ VoiceVox 解析失敗（VoiceVox が未使用または未初期化）"));
                statusLabel_->setStyleSheet(QStringLiteral("color:red;"));
            }
        }, Qt::QueuedConnection);
    });
}

// ============================================================
// VoiceVox 解析
// ============================================================

bool AccentCorrectionDialog::analyzeWithVoiceVox(const QString& text)
{
    const auto& settings = ProfileManager::instance().settings();
    if (settings.ttsSelector != TTSNAME::VVoxCore)
        return false;

    auto& vvox = VoiceVoxCoreWrapper::instance();
    if (!vvox.isLoaded())
        return false;

    const int styleId = settings.vvox.speakerId;
    char* jsonStr = nullptr;
#if OLDVOICEVOXversionNo
    if (vvox.audioQuery(text.toUtf8().constData(), styleId, vvox.makeAudioQueryOpts(), &jsonStr) != 0 || !jsonStr)
        return false;
#else
    if (vvox.audioQuery(text.toUtf8().constData(), styleId, &jsonStr) != 0 || !jsonStr)
        return false;
#endif

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(QByteArray(jsonStr), &err);
    vvox.freeCString(jsonStr);

    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return false;

    audioQueryJson_  = doc.object();
    accentPhrases_   = audioQueryJson_[QStringLiteral("accent_phrases")].toArray();
    return !accentPhrases_.isEmpty();
}

// ============================================================
// UI 構築
// ============================================================

void AccentCorrectionDialog::buildTokenButtons()
{
    // 既存ボタンをクリア
    for (QAbstractButton* b : tokenBtnGroup_->buttons()) {
        tokenBtnGroup_->removeButton(b);
        delete b;
    }
    // stretchを除いたウィジェットを削除
    while (tokenLayout_->count() > 1)
        delete tokenLayout_->takeAt(0)->widget();

    // accent_phrases をトークンボタンとして横並びに追加
    for (int i = 0; i < accentPhrases_.size(); ++i) {
        const QJsonObject phrase = accentPhrases_[i].toObject();
        const QJsonArray  moras  = phrase[QStringLiteral("moras")].toArray();

        // surface = モーラのテキストを連結
        QString surface;
        for (const auto& mv : moras)
            surface += mv.toObject()[QStringLiteral("text")].toString();

        // ポーズモーラがある場合は「、」「。」のような区切り
        const QJsonValue pauseMora = phrase[QStringLiteral("pause_mora")];
        if (!pauseMora.isNull() && pauseMora.isObject())
            surface += pauseMora.toObject()[QStringLiteral("text")].toString();

        auto* btn = new QPushButton(surface, tokenArea_);
        btn->setCheckable(true);
        btn->setMinimumWidth(40);
        btn->setToolTip(QStringLiteral("現在アクセント型: %1")
                            .arg(phrase[QStringLiteral("accent")].toInt()));
        tokenBtnGroup_->addButton(btn, i);
        tokenLayout_->insertWidget(tokenLayout_->count() - 1, btn);  // stretch の前に挿入
    }
}

void AccentCorrectionDialog::buildAccentButtons(int phraseIndex)
{
    // 既存ボタンをクリア
    for (QAbstractButton* b : accentBtnGroup_->buttons()) {
        accentBtnGroup_->removeButton(b);
        delete b;
    }
    while (accentLayout_->count() > 1)
        delete accentLayout_->takeAt(0)->widget();

    if (phraseIndex < 0 || phraseIndex >= accentPhrases_.size())
        return;

    const QJsonObject phrase = accentPhrases_[phraseIndex].toObject();
    const QJsonArray  moras  = phrase[QStringLiteral("moras")].toArray();
    const int curAccent      = phrase[QStringLiteral("accent")].toInt();
    const int moraCount      = moras.size();

    // モーラ列を取得 (テキストのみ)
    QStringList moraeTexts;
    for (const auto& mv : moras)
        moraeTexts << mv.toObject()[QStringLiteral("text")].toString();

    // 型0〜型N のボタンを生成
    for (int t = 0; t <= moraCount; ++t) {
        auto* col       = new QWidget(accentArea_);
        auto* colLayout = new QVBoxLayout(col);
        colLayout->setSpacing(2);
        colLayout->setContentsMargins(0, 0, 0, 0);

        // ボタン本体
        auto* btn = new QPushButton(QStringLiteral("型%1").arg(t), col);
        btn->setCheckable(true);
        btn->setMinimumWidth(52);
        if (t == curAccent) {
            btn->setChecked(true);
            selectedAccentType_ = t;
        }
        accentBtnGroup_->addButton(btn, t);
        colLayout->addWidget(btn);

        // モーラ高低ラベル (8モーラ以下のみ色分け表示)
        if (moraCount <= 8) {
            auto* moraRow    = new QWidget(col);
            auto* moraLayout = new QHBoxLayout(moraRow);
            moraLayout->setSpacing(1);
            moraLayout->setContentsMargins(0, 0, 0, 0);
            for (int i = 0; i < moraCount; ++i) {
                bool hi = isHighMora(i, t, moraCount);
                auto* ml = new QLabel(moraeTexts[i], moraRow);
                ml->setAlignment(Qt::AlignCenter);
                ml->setStyleSheet(hi
                    ? QStringLiteral("background:#3399ff;color:white;"
                                     "border-radius:3px;padding:1px 3px;font-size:9pt;")
                    : QStringLiteral("background:#dddddd;color:#333;"
                                     "border-radius:3px;padding:1px 3px;font-size:9pt;"));
                ml->setMinimumWidth(20);
                moraLayout->addWidget(ml);
            }
            col->setMinimumWidth(moraCount * 24 + 4);
            colLayout->addWidget(moraRow);
        } else {
            auto* pl = new QLabel(makePatternStr(t, moraCount), col);
            pl->setAlignment(Qt::AlignCenter);
            pl->setStyleSheet(QStringLiteral("color:gray;font-size:8pt;"));
            colLayout->addWidget(pl);
        }

        accentLayout_->insertWidget(accentLayout_->count() - 1, col);
    }
}

// ============================================================
// スロット
// ============================================================

void AccentCorrectionDialog::onTokenSelected(int phraseIndex)
{
    selectedPhraseIdx_ = phraseIndex;
    registerBtn_->setEnabled(false);

    if (phraseIndex < 0 || phraseIndex >= accentPhrases_.size()) return;

    const QJsonObject phrase = accentPhrases_[phraseIndex].toObject();
    const QJsonArray  moras  = phrase[QStringLiteral("moras")].toArray();

    // 読みを再構成
    QString surface, reading;
    for (const auto& mv : moras) {
        surface += mv.toObject()[QStringLiteral("text")].toString();
        reading += mv.toObject()[QStringLiteral("text")].toString();
    }
    const int curAccent = phrase[QStringLiteral("accent")].toInt();

    selectedInfo_->setText(
        QStringLiteral("<b>%1</b>  [%2]  現在の型: <b>%3</b>  %4")
            .arg(surface, reading)
            .arg(curAccent)
            .arg(makePatternStr(curAccent, moras.size())));
    selectedInfo_->setStyleSheet(QString());

    statusLabel_->setText(QStringLiteral("② 型ボタンをクリックして試聴"));
    statusLabel_->setStyleSheet(QStringLiteral("color:gray;"));

    buildAccentButtons(phraseIndex);
}

void AccentCorrectionDialog::onAccentButtonClicked(int accentType)
{
    selectedAccentType_ = accentType;
    registerBtn_->setEnabled(true);

    statusLabel_->setText(QStringLiteral("合成中…  型%1").arg(accentType));
    statusLabel_->setStyleSheet(QStringLiteral("color:#cc6600;"));

    const int pi = selectedPhraseIdx_;
    const int at = accentType;

    QtConcurrent::run([this, pi, at]() {
        QByteArray wav = synthesizePhrase(pi, at);

        if (wav.isEmpty()) {
            QMetaObject::invokeMethod(this, [this](){
                statusLabel_->setText(QStringLiteral("⚠ 合成失敗"));
                statusLabel_->setStyleSheet(QStringLiteral("color:red;"));
            }, Qt::QueuedConnection);
            return;
        }

        PlaySound(reinterpret_cast<LPCWSTR>(wav.constData()),
                  NULL, SND_MEMORY | SND_SYNC | SND_NODEFAULT);

        QMetaObject::invokeMethod(this, [this, at](){
            statusLabel_->setText(
                QStringLiteral("試聴完了  型%1  →「登録」で確定").arg(at));
            statusLabel_->setStyleSheet(QStringLiteral("color:green;"));
        }, Qt::QueuedConnection);
    });
}

void AccentCorrectionDialog::onRegisterClicked()
{
    if (selectedPhraseIdx_ < 0) return;

    if (saveToAddWordCsv(selectedPhraseIdx_, selectedAccentType_)) {
        QMessageBox::information(this, QStringLiteral("登録完了"),
            QStringLiteral("addWord.csv に登録しました。\n"
                           "次回辞書ビルド後に反映されます。"));
        accept();
    } else {
        QMessageBox::warning(this, QStringLiteral("登録失敗"),
            QStringLiteral("addWord.csv への書き込みに失敗しました。\n"
                           "ビルドフォルダのパス設定を確認してください。"));
    }
}

// ============================================================
// 合成プレビュー (選択フレーズ単体)
// ============================================================

QByteArray AccentCorrectionDialog::synthesizePhrase(int phraseIndex, int accentType)
{
    const auto& settings = ProfileManager::instance().settings();
    if (settings.ttsSelector != TTSNAME::VVoxCore) return {};

    auto& vvox = VoiceVoxCoreWrapper::instance();
    if (!vvox.isLoaded()) return {};

    const int styleId = settings.vvox.speakerId;

    // 選択フレーズのテキストを取得して単体で audio_query
    if (phraseIndex < 0 || phraseIndex >= accentPhrases_.size()) return {};
    const QJsonObject phrase0 = accentPhrases_[phraseIndex].toObject();
    const QJsonArray  moras0  = phrase0[QStringLiteral("moras")].toArray();

    QString phraseText;
    for (const auto& mv : moras0)
        phraseText += mv.toObject()[QStringLiteral("text")].toString();

    // フレーズ単体を audio_query
    char* jsonStr = nullptr;
#if OLDVOICEVOXversionNo
    if (vvox.audioQuery(phraseText.toUtf8().constData(), styleId, vvox.makeAudioQueryOpts(), &jsonStr) != 0 || !jsonStr)
        return {};
#else
    if (vvox.audioQuery(phraseText.toUtf8().constData(), styleId, &jsonStr) != 0 || !jsonStr)
        return {};
#endif

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(QByteArray(jsonStr), &err);
    vvox.freeCString(jsonStr);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return {};

    QJsonObject root        = doc.object();
    QJsonArray  phrases     = root[QStringLiteral("accent_phrases")].toArray();
    if (phrases.isEmpty()) return {};

    // 最初のフレーズのみ対象にアクセント型を書き換え
    QJsonObject phrase = phrases[0].toObject();
    QJsonArray  moras  = phrase[QStringLiteral("moras")].toArray();

    // 有声モーラのピッチ平均を基準に H/L を適用
    double sumPitch = 0.0; int countV = 0;
    for (const auto& mv : moras) {
        double p = mv.toObject()[QStringLiteral("pitch")].toDouble();
        if (p > 0.5) { sumPitch += p; ++countV; }
    }
    const double avg  = (countV > 0) ? sumPitch / countV : 5.5;
    const double hiPitch = avg * 1.10;
    const double loPitch = avg * 0.88;

    const int n = moras.size();
    for (int i = 0; i < n; ++i) {
        QJsonObject mora = moras[i].toObject();
        if (mora[QStringLiteral("pitch")].toDouble() < 0.1) {
            moras[i] = mora;
            continue;
        }
        mora[QStringLiteral("pitch")] = isHighMora(i, accentType, n) ? hiPitch : loPitch;
        moras[i] = mora;
    }

    phrase[QStringLiteral("moras")]  = moras;
    phrase[QStringLiteral("accent")] = accentType;
    phrases[0]                       = phrase;
    root[QStringLiteral("accent_phrases")] = phrases;

    const QByteArray modJson = QJsonDocument(root).toJson(QJsonDocument::Compact);

    VoicevoxSynthesisOptions opts = vvox.makeSynthesisOpts();
    uintptr_t wavSize = 0;
    uint8_t*  wavPtr  = nullptr;
    if (vvox.synthesis(modJson.constData(), styleId, opts, &wavSize, &wavPtr) != 0 || !wavPtr)
        return {};

    QByteArray wav(reinterpret_cast<const char*>(wavPtr), static_cast<int>(wavSize));
    vvox.freeWav(wavPtr);
    return wav;
}

// ============================================================
// addWord.csv への保存
// ============================================================

bool AccentCorrectionDialog::saveToAddWordCsv(int phraseIndex, int accentType)
{
    if (phraseIndex < 0 || phraseIndex >= accentPhrases_.size()) return false;

    const QString buildFolder =
        ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder;
    if (buildFolder.isEmpty()) return false;

    const QString csvPath = buildFolder + QStringLiteral("/seed/addWord.csv");

    // フレーズから surface と reading を取得
    const QJsonObject phrase = accentPhrases_[phraseIndex].toObject();
    const QJsonArray  moras  = phrase[QStringLiteral("moras")].toArray();

    QString surface, reading;
    for (const auto& mv : moras) {
        const QString t = mv.toObject()[QStringLiteral("text")].toString();
        surface += t;
        reading += t;
    }
    const QString hatsuon   = toHatsuon(reading);
    const int     moraCount = moras.size();
    const QString accentStr = QStringLiteral("%1/%2").arg(accentType).arg(moraCount);

    // naist-jdic 15 フィールド形式
    // surface,lid,rid,cost,品詞,品詞細分1,品詞細分2,品詞細分3,活用型,活用形,原形,読み,発音,アクセント型,語種
    const QString newLine =
        surface
        + QStringLiteral(",1285,1285,3000,名詞,一般,*,*,*,*,")
        + surface  + QStringLiteral(",")
        + reading  + QStringLiteral(",")
        + hatsuon  + QStringLiteral(",")
        + accentStr + QStringLiteral(",C2");

    // 既存行を読み込む
    QStringList lines;
    {
        QFile f(csvPath);
        if (f.exists()) {
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
            QTextStream in(&f);
            in.setEncoding(QStringConverter::Utf8);
            while (!in.atEnd()) lines.append(in.readLine());
        }
    }

    // 同 surface+reading の既存行を置換（なければ追記）
    bool replaced = false;
    for (QString& ln : lines) {
        const QString t = ln.trimmed();
        if (t.isEmpty() || t.startsWith('#') || t.startsWith('x')) continue;
        const QStringList f = t.split(',');
        if (f.size() >= 13 && f[0] == surface && f[11] == reading) {
            ln = newLine;
            replaced = true;
            break;
        }
    }
    if (!replaced) lines.append(newLine);

    // 書き戻す
    QFile f(csvPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
        return false;
    QTextStream out(&f);
    out.setEncoding(QStringConverter::Utf8);
    for (const QString& ln : lines) out << ln << '\n';

    return true;
}
