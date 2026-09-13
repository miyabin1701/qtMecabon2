//#include "settingsdialog.h"

// SettingsDialog.cpp
// qtMeCabon 設定ダイアログの GUI 構成（ソースファイル）

#include "SettingsDialog.h"
#include "settingValuesQt.h"
#include <cmath>
#include "profilemanager.h"
#include "VoiceVoxCoreWrapper.h"
#include "ClickSafeDial.h"
#include "ApiCostTracker.h"
#include <QTabWidget>
#include <QVBoxLayout>
#include <QFormLayout>
#include <QFileDialog>
#include <QFileInfo>
#include <QDir>
#include <QComboBox>
#include <QAbstractItemView>
#include <QLineEdit>
#include <QCheckBox>
#include <QDial>
#include <QPushButton>
#include <QLabel>
#include <QSpinBox>
#include <QHBoxLayout>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QListWidget>
#include <QInputDialog>
#include <QTableWidget>
#include <QHeaderView>
#include <QScrollArea>
#include <QMessageBox>
#include <QClipboard>
#include <QGuiApplication>
#include <windows.h>
#include <sapi.h>
#pragma warning(push)
#pragma warning(disable: 4996)
#include <sphelper.h>  // ← これが特に必要！
#pragma warning(pop)
#include <atlbase.h>
#include <QStringList>
#include <QJsonArray>
#include <QJsonParseError>
#include <QCoreApplication>
#include <QToolTip>
#include <QMediaDevices>
#include <QAudioDevice>
#include <QComboBox>

// 記号読みテーブルに登録可能な文字か判定する。
// 漢字・ひらがな・カタカナ・英数字（Unicode文字カテゴリ L*/N*）を登録すると、
// 通常の単語解析まで巻き込んで誤変換してしまうため、句読点・記号カテゴリ（P*/S*）
// のみ許可する。ただし旧仮名の「ゐ」「ゑ」（および片仮名「ヰ」「ヱ」）は
// 現代仮名への読み替え登録ができるよう例外的に許可する。
static bool isRegistrableSymbolChar(const QString& s)
{
    if (s.size() != 1)
        return false;
    QChar ch = s.at(0);
    static const QString exceptions = QStringLiteral("ゐゑヰヱ");
    if (exceptions.contains(ch))
        return true;
    switch (ch.category()) {
        case QChar::Punctuation_Dash:
        case QChar::Punctuation_Open:
        case QChar::Punctuation_Close:
        case QChar::Punctuation_Connector:
        case QChar::Punctuation_Other:
        case QChar::Punctuation_InitialQuote:
        case QChar::Punctuation_FinalQuote:
        case QChar::Symbol_Math:
        case QChar::Symbol_Currency:
        case QChar::Symbol_Modifier:
        case QChar::Symbol_Other:
            return true;
        default:
            return false;
    }
}

static const QStringList qsRegistryEntry = {
    QString::fromWCharArray(SPCAT_VOICES)  // SAPIの音声カテゴリ
    // 他にも必要があれば追加（例：SPCAT_AUDIOOUT など）
};

QString RegGetString(HKEY hKey, const wchar_t* subKey, const wchar_t* valueName)
{
    DWORD dataSize = 0;
    LONG retCode;

    // サイズ取得（NULLポインタ指定）
    retCode = ::RegGetValueW(hKey, subKey, valueName, RRF_RT_REG_SZ, nullptr, nullptr, &dataSize);
    if (retCode != ERROR_SUCCESS || dataSize == 0)
        return QString();

    // バッファ確保
    std::wstring buffer(dataSize / sizeof(wchar_t), L'\0');

    // 値取得
    retCode = ::RegGetValueW(hKey, subKey, valueName, RRF_RT_REG_SZ, nullptr, buffer.data(), &dataSize);
    if (retCode != ERROR_SUCCESS)
        return QString();

    return QString::fromWCharArray(buffer.data());
}

// RegGetString は以前提示した QString 版を使用

int SettingsDialog::makeVoiceListAdd(QComboBox *p_VoiceSel, const QString &entry)
{   const SettingValues& settings = ProfileManager::instance().settings();
    CComPtr<ISpObjectTokenCategory> cpSpCategory;
    CComPtr<IEnumSpObjectTokens> cpSpEnumTokens;
    CComPtr<ISpObjectToken> tok[64];
    ULONG i, cnt = 0, n;
    HRESULT hr;

//	CoInitialize();
    // カテゴリ取得
    hr = SpGetCategoryFromId(reinterpret_cast<LPCWSTR>(entry.utf16()), &cpSpCategory);
    if (FAILED(hr)) return -1;

    hr = cpSpCategory->EnumTokens(nullptr, nullptr, &cpSpEnumTokens);
    if (FAILED(hr)) return -1;

    hr = cpSpEnumTokens->GetCount(&n);
    if (n > std::size(tok)) n = std::size(tok);

    QSet<QString> addedSet;

    for (i = 0; i < n; ++i)
    {
        hr = cpSpEnumTokens->Item(i, &tok[i]);
        if (FAILED(hr)) continue;

        LPWSTR ws = nullptr;
        hr = tok[i]->GetId(&ws);
        if (FAILED(hr)) continue;

        QString fullPath = QString::fromWCharArray(ws);
        CoTaskMemFree(ws);

        QString regPath = fullPath.section('\\', 1);  // "HKEY_LOCAL_MACHINE\SOFTWARE\Classes\CLSID\..." → サブキー部分だけ
        QString attrPath = regPath + "\\Attributes";

        QString name     = RegGetString(HKEY_LOCAL_MACHINE, reinterpret_cast<LPCWSTR>(attrPath.utf16()), L"Name");
        QString gender   = RegGetString(HKEY_LOCAL_MACHINE, reinterpret_cast<LPCWSTR>(attrPath.utf16()), L"Gender");
        QString language = RegGetString(HKEY_LOCAL_MACHINE, reinterpret_cast<LPCWSTR>(attrPath.utf16()), L"Language");
        QString age      = RegGetString(HKEY_LOCAL_MACHINE, reinterpret_cast<LPCWSTR>(attrPath.utf16()), L"Age");

        // VOICEVOX for SAPI を除外する（pprof->sapi.pwszVoicevox4sapiRunPath の Qt版判定が必要）
        if (!settings.sapi.voicevox4sapiRunPath.isEmpty()) {
            if (name.startsWith("VOICEVOX", Qt::CaseInsensitive)) {
                continue;
            }
        }

        QString itemText = QString("%1[%2 %3 %4 %5]").arg(name).arg(gender).arg(age).arg(language);

        if (p_VoiceSel && !addedSet.contains(itemText)) {
            p_VoiceSel->addItem(itemText);
            addedSet.insert(itemText);
            cnt++;

            QString validText = "Name=" + name;
            if (settings.sapi.voiceName == validText) {
                p_VoiceSel->setCurrentIndex(cnt - 1);  // インデックスは0ベース
                qDebug() << "選択中:" << validText << " index=" << cnt - 1;
            }
        }
    }

    return static_cast<int>(cnt);
}

int SettingsDialog::makeVoiceList(QComboBox *p_VoiceSel)
{
    if (!p_VoiceSel) return 0;

    p_VoiceSel->clear();
    p_VoiceSel->addItem("未選択");

    for (const QString &entry : qsRegistryEntry)
    {
        makeVoiceListAdd(p_VoiceSel, entry);
    }

    return p_VoiceSel->count();
}


void SettingsDialog::VoicevoxmodelListRead(QComboBox *p_VoiceSel, const QString& vvmDirPath)
{   const SettingValues& settings = ProfileManager::instance().settings();

    if (!p_VoiceSel) return;
    const QString modelDir = vvmDirPath.isEmpty() ? settings.vvox.vvmDir : vvmDirPath;
    const int selectedStyleId = p_VoiceSel->currentData().isValid()
        ? p_VoiceSel->currentData().toInt()
        : settings.vvox.speakerId;

    p_VoiceSel->clear();
    const QString corePath = QCoreApplication::applicationDirPath() + "/voicevox_core.dll";
    if (!QFileInfo::exists(corePath)) {
        p_VoiceSel->addItem(tr("voicevox_core.dll が見つかりません"));
        p_VoiceSel->setToolTip(tr("実行ファイルと同じフォルダーに voicevox_core.dll を配置してください。"));
        return;
    }

    // ★ 以前はVoiceVoxコア旧API(0.14系以前)が使っていた固定ファイル
    // applicationDirPath()+"/model/metas.json" を読んでいたが、新API(0.16.x)への移行後は
    // このファイル自体が存在せず、file.open()が常に失敗してコンボボックスが一切
    // populateされない（＝設定ダイアログの「音声選択」が常に空欄になる）バグになっていた。
    // 新APIではモデルは vvox.vvmDir 内の *.vvm ファイル群から動的に読み込むため、
    // VoiceVoxCoreWrapper::listAvailableVoices() でそれらを直接走査する。
    const QVector<VoiceVoxCoreWrapper::VoiceStyleInfo> voices =
        VoiceVoxCoreWrapper::instance().listAvailableVoices(modelDir);
    if (voices.isEmpty()) {
        p_VoiceSel->addItem(tr("VVMから音声モデルを取得できません"));
        p_VoiceSel->setToolTip(tr("VVMフォルダー、VOICEVOX Coreの版、必要なDLLを確認してください。"));
        qDebug() << "[VoiceVox] listAvailableVoices: no voices found in vvmDir:" << modelDir;
        return;
    }

    p_VoiceSel->setToolTip(QString());
    QString dummy = u8"未選択 --- 操作時以外の IndexChanged message 回避用";
    p_VoiceSel->addItem(dummy);

    int idx = 1;  // 0はダミーの "未選択"

    for (const VoiceVoxCoreWrapper::VoiceStyleInfo &v : voices) {
            int speakerId = v.styleId;
            QString item = QString("%1 - %2 ID:%3").arg(v.speakerName, v.styleName).arg(speakerId);

            if (p_VoiceSel->findText(item) == -1) {
                p_VoiceSel->addItem(item, speakerId);  // speakerId を userData に保持
                if (selectedStyleId == speakerId) {
                    p_VoiceSel->setCurrentIndex(idx);
                }
                idx++;
            }
    }
}


SettingsDialog::SettingsDialog(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle("qtMeCabon Setting");
    resize(600, 400);
	setMinimumWidth(600);  // 任意の横幅（今より少し広め）

    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    tabWidget = new QTabWidget(this);

    auto addScrollableTab = [this](QWidget* contents, const QString& title) {
        auto* scroll = new QScrollArea(tabWidget);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setFrameShape(QFrame::NoFrame);
        contents->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
        scroll->setWidget(contents);
        return tabWidget->addTab(scroll, title);
    };

    addScrollableTab(createMecabTab(), tr("Mecab"));
#ifdef Q_OS_WIN
	sapiTabIndex = addScrollableTab(createSapiTab(), tr("SAPI 5.4"));
	tabWidget->setTabVisible(sapiTabIndex, false);
#endif
	voicevoxTabIndex = addScrollableTab(createVoiceVoxTab(), tr("VoiceVox core"));
	tabWidget->setTabVisible(voicevoxTabIndex, false);

// Mecabなどの常時表示タブはそのまま addTab するだけでOK
//    tabWidget->addTab(createAqt10Tab(), tr("Aqtk10跡地"));
    fasttextTabIndex = addScrollableTab(createFastTextTab(), tr("fastText"));
//    llamaTabIndex = tabWidget->addTab(createLlamaTab(), tr("llama.cpp"));
    addScrollableTab(createClaudeApiTab(), tr("Claude API"));
    addScrollableTab(createDictTab(), tr("辞書"));
    addScrollableTab(createMorphologyTestTab(), tr("形態素解析テスト"));
    addScrollableTab(createOtherTab(), tr("その他"));
    addScrollableTab(createTeikeibunTab(), tr("定型文"));

    // --- プロファイルデータをUIに反映 ---
    const SettingValues& settings = ProfileManager::instance().settings();

    // MeCab
    mecabPathEdit->setText(settings.mecab.mecabPath);
    systemDicEdit->setText(settings.mecab.systemDictionaryFolder);
	userDicFullEdit->setText(settings.mecab.userDictionaryPath);
    userDicCsvEdit->setText(settings.mecab.userDictionaryCsvPath);
    systemDicBuildEdit->setText(settings.mecab.systemDictionaryBuildFolder);
    neologdCsvDirEdit->setText(settings.mecab.neologdCsvDir);
    novelSaveFolderEdit->setText(settings.oper.novelSaveFolder);
    aiVocabularyNovelFolderEdit->setText(settings.oper.aiVocabularyNovelFolder);
    // 辞書パス
    kojienExeEdit->setText(settings.koujien.koujienExePath);
    kojienDataEdit->setText(settings.koujien.koujienDataPath);
    jmdictDbEdit->setText(settings.koujien.jmdictDbPath);
    jmdictEnabledCheck->setChecked(settings.koujien.jmdictEnabled);
    aozoraDbEdit->setText(settings.koujien.aozoraDbPath);
    aozoraEnabledCheck->setChecked(settings.koujien.aozoraEnabled);
    jumanExeEdit->setText(settings.jyuman.jumanExePath);
    jumanOptionsEdit->setText(settings.jyuman.jumanOptions);
    jumanEnabledCheck->setChecked(settings.jyuman.jumanEnabled);
    morphologyTestExeEdit->setText(settings.morphologyTest.exePath);
    morphologyTestOptionsEdit->setText(settings.morphologyTest.options);
    morphologyTestTimeoutSpin->setValue(settings.morphologyTest.timeoutMs);
    morphologyTestEnabledCheck->setChecked(settings.morphologyTest.enabled);
    // Claude API
    claudeApiKeyEdit->setText(settings.claude.apiKey);
    claudeApiEnabledCheck->setChecked(false); // 未デバッグのため現在は無効固定
    claudeApiModelEdit->setText(settings.claude.model);
    // other
    tempDirEdit->setText(settings.other.tempFolderPath);
    editorEdit->setText(settings.other.editorPath);
    TagjumpEdit->setText(settings.other.editorTagjumpCommand);
    BackColorCheck->setChecked( settings.other.selBackColorBlack);
    displayPauseCheck->setChecked( settings.other.displayOutputOffThenPause);
    misreadPostProcessingCheck->setChecked(settings.other.misreadPostProcessingEnabled);
    misreadAutoCollectionCheck->setChecked(settings.other.misreadAutoCollectionEnabled);
    for (const auto& entry : settings.other.symbolReadingTable) {
        addSymbolReadingRow(entry.symbol, entry.reading);
    }
	infoLinesEdit->setText(QString("%1").arg(settings.other.infoWinLines));

    mainLayout->addWidget(tabWidget);

    QHBoxLayout* bottomLayout = new QHBoxLayout();
    ttsSelCombo = new QComboBox();
	// 現在はVOICEVOX Core専用。コンボ自体は将来ほかのTTSを再検証した際に
	// 選択肢を戻せるよう残しておく。
	ttsSelCombo->addItem("VoiceVox core", QVariant::fromValue(static_cast<int>(TTSNAME::VVoxCore)));
//	ttsSelCombo->addItem("AqTk10",   QVariant::fromValue(static_cast<int>(TTSNAME::AQTK10)));
	ttsSelCombo->setCurrentText("VoiceVox core");
	tabWidget->setTabVisible(voicevoxTabIndex, true);


    QLabel* notice = new QLabel(tr("辞書更新時はアプリを再起動してください！"));
//    QPushButton* okButton = new QPushButton("OK");
//    connect(okButton, &QPushButton::clicked, this, &QDialog::accept);
	QDialogButtonBox* buttonBox = new QDialogButtonBox(
		QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
		Qt::Horizontal, this
	);
	connect(buttonBox, &QDialogButtonBox::accepted, this, &SettingsDialog::accept);
	connect(buttonBox, &QDialogButtonBox::rejected, this, &SettingsDialog::reject);

    bottomLayout->addWidget(new QLabel("TTS SEL"));
    bottomLayout->addWidget(ttsSelCombo);
    bottomLayout->addStretch();
    bottomLayout->addWidget(notice);
    bottomLayout->addStretch();
    bottomLayout->addWidget(buttonBox);

    mainLayout->addLayout(bottomLayout);
	connect(ttsSelCombo, &QComboBox::currentTextChanged,
        this, &SettingsDialog::onTtsSelectionChanged);

}

QWidget* SettingsDialog::createMecabTab() {
    QWidget* tab = new QWidget();
    QFormLayout* layout = new QFormLayout(tab);

	//    layout->addRow(tr("MeCabパス"), new QLineEdit());
    QPushButton* mecabPathLabel = new QPushButton(tr("MeCabパス…"));
    mecabPathLabel->setFlat(true);
    mecabPathLabel->setCursor(Qt::PointingHandCursor);
    mecabPathLabel->setToolTip(tr("クリックして mecab.exe を選択"));

    mecabPathEdit = new QLineEdit();  // ← メンバ変数を使う

	layout->addRow(mecabPathLabel, mecabPathEdit);

	// ボタン押下でファイルダイアログを開く
    connect(mecabPathLabel, &QPushButton::clicked, this, [=]() {
        QString currentPath = mecabPathEdit->text();  // ← 最新のUI値を反映
        QString exePath = QFileDialog::getOpenFileName(
            tab,
            tr("mecab.exe を選択"),
            currentPath.isEmpty()
                ? "C:/Program Files (x86)/MeCab/bin"
                : currentPath,
            tr("実行ファイル (*.exe);;すべてのファイル (*)")
        );
        if (!exePath.isEmpty()) {
            mecabPathEdit->setText(exePath);
        }
    });
	connect(mecabPathEdit, &QLineEdit::textChanged, mecabPathEdit, [=](const QString& text) {
		mecabPathEdit->setToolTip(text);
	});

    // --- システム辞書フォルダ ---
    QPushButton* sysDicLabel = new QPushButton(tr("システム辞書フォルダー..."));
    sysDicLabel->setFlat(true);
    sysDicLabel->setCursor(Qt::PointingHandCursor);
    sysDicLabel->setToolTip(tr("クリックして システム辞書フォルダー を選択"));

//    systemDicEdit = new QLineEdit(mecab.systemDictionaryFolder);
    systemDicEdit = new QLineEdit();
    layout->addRow(sysDicLabel, systemDicEdit);
    connect(sysDicLabel, &QPushButton::clicked, this, [=]() {
        QString path = QFileDialog::getExistingDirectory(tab, tr("システム辞書フォルダーを選択"), systemDicEdit->text());
        if (!path.isEmpty()) systemDicEdit->setText(path);
    });
	connect(systemDicEdit, &QLineEdit::textChanged, systemDicEdit, [=](const QString& text) {
		systemDicEdit->setToolTip(text);
	});

    // --- ユーザー辞書フルパス ---
    // ★ 誤読修正の実運用経験上、sys.dic を直接リビルドしないと誤読は直せない
    // （-u の追加ユーザー辞書だけでは既存エントリとのコスト競合・同形異音語判定に
    // 対応できない）ため、誤解を招くこの設定はUI上で無効化している。
    QPushButton* userDicLabel = new QPushButton(tr("ユーザー辞書フルパス..."));
    userDicLabel->setFlat(true);
    userDicLabel->setCursor(Qt::PointingHandCursor);
    userDicLabel->setToolTip(tr("誤読修正には sys.dic 自体のリビルドが必要なため、この設定は無効化しています"));
    userDicLabel->setEnabled(false);

//    systemDicEdit = new QLineEdit(mecab.systemDictionaryFolder);
    userDicFullEdit = new QLineEdit();
    userDicFullEdit->setEnabled(false);
    userDicFullEdit->setToolTip(tr("誤読修正には sys.dic 自体のリビルドが必要なため、この設定は無効化しています"));
    layout->addRow(userDicLabel, userDicFullEdit);
    connect(userDicLabel, &QPushButton::clicked, this, [=]() {
        QString path = QFileDialog::getExistingDirectory(tab, tr("システム辞書フォルダーを選択"), userDicFullEdit->text());
        if (!path.isEmpty()) userDicFullEdit->setText(path);
    });

    // --- ユーザーCSV辞書パス ---
    // ★ こちらは実際は起動時に一切参照されておらず（sys.dic ビルド時に使う「seed」CSVとは別物）、
    // 保存しても何の効果もない死んだ設定だったため、混乱を避けるため同様に無効化している。
    QPushButton* usercsvDicLabel = new QPushButton(tr("ユーザーCSV辞書パス..."));
    usercsvDicLabel->setFlat(true);
    usercsvDicLabel->setCursor(Qt::PointingHandCursor);
    usercsvDicLabel->setToolTip(tr("誤読修正には sys.dic 自体のリビルドが必要なため、この設定は無効化しています"));
    usercsvDicLabel->setEnabled(false);

//    systemDicEdit = new QLineEdit(mecab.systemDictionaryFolder);
    userDicCsvEdit = new QLineEdit();
    userDicCsvEdit->setEnabled(false);
    userDicCsvEdit->setToolTip(tr("誤読修正には sys.dic 自体のリビルドが必要なため、この設定は無効化しています"));
    layout->addRow(usercsvDicLabel, userDicCsvEdit);
    connect(usercsvDicLabel, &QPushButton::clicked, this, [=]() {
        QString path = QFileDialog::getExistingDirectory(tab, tr("システム辞書フォルダーを選択"), userDicCsvEdit->text());
        if (!path.isEmpty()) userDicCsvEdit->setText(path);
    });

    // --- システム辞書構築フォルダー ---
    QPushButton* systemDicBuildLabel = new QPushButton(tr("システム辞書構築フォルダー..."));
    systemDicBuildLabel->setFlat(true);
    systemDicBuildLabel->setCursor(Qt::PointingHandCursor);
    systemDicBuildLabel->setToolTip(tr("クリックして システム辞書構築フォルダー を選択"));

//    systemDicEdit = new QLineEdit(mecab.systemDictionaryFolder);
    systemDicBuildEdit = new QLineEdit();
    layout->addRow(systemDicBuildLabel, systemDicBuildEdit);
    connect(systemDicBuildLabel, &QPushButton::clicked, this, [=]() {
        QString path = QFileDialog::getExistingDirectory(tab, tr("システム辞書フォルダーを選択"), systemDicBuildEdit->text());
        if (!path.isEmpty()) systemDicBuildEdit->setText(path);
    });
	connect(systemDicBuildEdit, &QLineEdit::textChanged, systemDicBuildEdit, [=](const QString& text) {
		systemDicBuildEdit->setToolTip(text);
	});

    // --- Web小説取得 保存先フォルダー ---
    // 上の「システム辞書構築フォルダー」とは目的が別（辞書ビルド作業用ではなく、
    // Web小説取得機能が本文.txt/resume.jsonを保存する場所）なので独立設定にしている。
    QPushButton* novelSaveFolderLabel = new QPushButton(tr("Web小説取得 保存先フォルダー..."));
    novelSaveFolderLabel->setFlat(true);
    novelSaveFolderLabel->setCursor(Qt::PointingHandCursor);
    novelSaveFolderLabel->setToolTip(tr("クリックして Web小説取得機能の本文保存先フォルダー を選択"));

    novelSaveFolderEdit = new QLineEdit();
    layout->addRow(novelSaveFolderLabel, novelSaveFolderEdit);
    connect(novelSaveFolderLabel, &QPushButton::clicked, this, [=]() {
        QString path = QFileDialog::getExistingDirectory(tab, tr("Web小説取得 保存先フォルダーを選択"), novelSaveFolderEdit->text());
        if (!path.isEmpty()) novelSaveFolderEdit->setText(path);
    });
    connect(novelSaveFolderEdit, &QLineEdit::textChanged, novelSaveFolderEdit, [=](const QString& text) {
        novelSaveFolderEdit->setToolTip(text);
    });

    // --- AI語彙検索 小説フォルダー ---
    // Web取得先とは別。ユーザーが所有するTXT群から、学習に不足している
    // 同形異音語の文例をローカル検索するための明示的な検索ルート。
    QPushButton* aiVocabularyNovelFolderLabel = new QPushButton(tr("AI語彙検索 小説フォルダー..."));
    aiVocabularyNovelFolderLabel->setFlat(true);
    aiVocabularyNovelFolderLabel->setCursor(Qt::PointingHandCursor);
    aiVocabularyNovelFolderLabel->setToolTip(tr(
        "クリックして、AIさんが不足語彙の文例検索に使う小説TXTフォルダーを選択"));

    aiVocabularyNovelFolderEdit = new QLineEdit();
    aiVocabularyNovelFolderEdit->setPlaceholderText(tr("未設定（自動検索しません）"));
    layout->addRow(aiVocabularyNovelFolderLabel, aiVocabularyNovelFolderEdit);
    connect(aiVocabularyNovelFolderLabel, &QPushButton::clicked, this, [=]() {
        QString path = QFileDialog::getExistingDirectory(
            tab, tr("AI語彙検索に使う小説フォルダーを選択"),
            aiVocabularyNovelFolderEdit->text());
        if (!path.isEmpty()) aiVocabularyNovelFolderEdit->setText(path);
    });
    connect(aiVocabularyNovelFolderEdit, &QLineEdit::textChanged,
            aiVocabularyNovelFolderEdit, [=](const QString& text) {
        aiVocabularyNovelFolderEdit->setToolTip(text);
    });
    QLabel* aiVocabularyNovelFolderHelp = new QLabel(tr(
        "AIさんが、BERT・補正DB・コーパスに不足している複数読み語彙の文例を、"
        "このフォルダー内のTXTから検索するために使います。"
        "Web小説取得の保存先も、TXTが存在する場合は収集・学習・テスト候補へ自動的に加えます。"
        "ダウンロードした小説のPDFもこのフォルダーへ保存し、TXT化して検索対象にしてください。"
        "本文は外部へ送信しません。"));
    aiVocabularyNovelFolderHelp->setWordWrap(true);
    layout->addRow(QString(), aiVocabularyNovelFolderHelp);

    // --- オリジナルneologdフォルダー ---
    QPushButton* neologdCsvDirLabel = new QPushButton(tr("オリジナルneologdフォルダー..."));
    neologdCsvDirLabel->setFlat(true);
    neologdCsvDirLabel->setCursor(Qt::PointingHandCursor);
    neologdCsvDirLabel->setToolTip(tr("クリックして NEologd の neologd-*.csv が入っているオリジナルフォルダー を選択（未設定可、NEologd変換をスキップ／初回は入手案内を表示します）"));

    neologdCsvDirEdit = new QLineEdit();
    layout->addRow(neologdCsvDirLabel, neologdCsvDirEdit);
    connect(neologdCsvDirLabel, &QPushButton::clicked, this, [=]() {
        auto& settings = ProfileManager::instance().settings();
        if (!settings.mecab.neologdDlGuideSeen) {
            // DL案内ダイアログ（バージョン固定・日付付きファイル名を明示）
            QDialog dlg(this);
            dlg.setWindowTitle(tr("NEologd辞書の入手"));
            dlg.setMinimumWidth(560);
            QVBoxLayout* vl = new QVBoxLayout(&dlg);
            QLabel* info = new QLabel(tr(
                "<b>mecab-ipadic-NEologd</b> は新語対応の追加辞書データです（任意）。<br><br>"
                "以下の <b>seed/</b> ディレクトリから、日付付きファイル名で固定された"
                "次の11ファイルをダウンロードしてください（最新のリポジトリには継続更新される"
                "ファイルも含まれますが、本プロジェクトは下記バージョンの組み合わせのみ動作確認済みです）：<br><br>"
                "<a href='https://github.com/neologd/mecab-ipadic-neologd/tree/master/seed'>"
                "https://github.com/neologd/mecab-ipadic-neologd/tree/master/seed</a><br><br>"
                "<tt>"
                "neologd-adjective-exp-dict-seed.20151126.csv.xz<br>"
                "neologd-adjective-std-dict-seed.20151126.csv.xz<br>"
                "neologd-adjective-verb-dict-seed.20160324.csv.xz<br>"
                "neologd-adverb-dict-seed.20150623.csv.xz<br>"
                "neologd-common-noun-ortho-variant-dict-seed.20170228.csv.xz<br>"
                "neologd-date-time-infreq-dict-seed.20190415.csv.xz<br>"
                "neologd-ill-formed-words-dict-seed.20170127.csv.xz<br>"
                "neologd-interjection-dict-seed.20170216.csv.xz<br>"
                "neologd-noun-sahen-conn-ortho-variant-dict-seed.20160323.csv.xz<br>"
                "neologd-proper-noun-ortho-variant-dict-seed.20161110.csv.xz<br>"
                "neologd-quantity-infreq-dict-seed.20190415.csv.xz"
                "</tt><br><br>"
                "ダウンロード後、<tt>.xz</tt> を展開して11個の <tt>.csv</tt> を1つのフォルダにまとめ、"
                "次の画面でそのフォルダーを指定してください。"));
            info->setOpenExternalLinks(true);
            info->setWordWrap(true);
            vl->addWidget(info);
            {
                QPushButton* copyUrlBtn = new QPushButton(tr("URLをコピー"));
                vl->addWidget(copyUrlBtn);
                const QString url = "https://github.com/neologd/mecab-ipadic-neologd/tree/master/seed";
                connect(copyUrlBtn, &QPushButton::clicked, &dlg, [copyUrlBtn, url]() {
                    QGuiApplication::clipboard()->setText(url);
                    copyUrlBtn->setText(tr("コピーしました"));
                });
                QPushButton* copyListBtn = new QPushButton(tr("ファイル名一覧をコピー"));
                vl->addWidget(copyListBtn);
                const QString fileList =
                    "neologd-adjective-exp-dict-seed.20151126.csv.xz\n"
                    "neologd-adjective-std-dict-seed.20151126.csv.xz\n"
                    "neologd-adjective-verb-dict-seed.20160324.csv.xz\n"
                    "neologd-adverb-dict-seed.20150623.csv.xz\n"
                    "neologd-common-noun-ortho-variant-dict-seed.20170228.csv.xz\n"
                    "neologd-date-time-infreq-dict-seed.20190415.csv.xz\n"
                    "neologd-ill-formed-words-dict-seed.20170127.csv.xz\n"
                    "neologd-interjection-dict-seed.20170216.csv.xz\n"
                    "neologd-noun-sahen-conn-ortho-variant-dict-seed.20160323.csv.xz\n"
                    "neologd-proper-noun-ortho-variant-dict-seed.20161110.csv.xz\n"
                    "neologd-quantity-infreq-dict-seed.20190415.csv.xz";
                connect(copyListBtn, &QPushButton::clicked, &dlg, [copyListBtn, fileList]() {
                    QGuiApplication::clipboard()->setText(fileList);
                    copyListBtn->setText(tr("コピーしました"));
                });
            }
            QCheckBox* noMore = new QCheckBox(tr("次回から表示しない"));
            vl->addWidget(noMore);
            QDialogButtonBox* bb = new QDialogButtonBox(
                QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
            connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
            connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
            vl->addWidget(bb);
            if (dlg.exec() != QDialog::Accepted) return;
            if (noMore->isChecked()) {
                settings.mecab.neologdDlGuideSeen = true;
                ProfileManager::instance().save();
            }
        }
        QString path = QFileDialog::getExistingDirectory(tab, tr("オリジナルneologdフォルダーを選択"), neologdCsvDirEdit->text());
        if (!path.isEmpty()) neologdCsvDirEdit->setText(path);
    });
	connect(neologdCsvDirEdit, &QLineEdit::textChanged, neologdCsvDirEdit, [=](const QString& text) {
		neologdCsvDirEdit->setToolTip(text);
	});


//    userDicCsvEdit = new QLineEdit();
//    systemDicBuildEdit = new QLineEdit();
//	settings.mecab.userDictionaryCsvPath = userDicCsvEdit->text();
//	settings.mecab.systemDictionaryBuildFolder = systemDicBuildEdit->text();
//    layout->addRow(tr("ユーザーCSV辞書パス"), new QLineEdit());
//    layout->addRow(tr("システム辞書構築フォルダー"), new QLineEdit());
    layout->addRow(tr("CSV辞書文字セット"), new QComboBox());

    return tab;
}

QWidget* SettingsDialog::createSapiTab() {
#if 1
    QWidget* tab = new QWidget();
    QFormLayout* layout = new QFormLayout(tab);
    SettingValues& settings = ProfileManager::instance().settings();

    QHBoxLayout* dialRowLayout = new QHBoxLayout();
    dialRowLayout->setAlignment(Qt::AlignHCenter);

    int dialSize = 110;

    // --- Rate ダイヤル ---
    QFrame* rateFrame = new QFrame();
    rateFrame->setFixedSize(dialSize, dialSize);
    ClickSafeDial* rateDial = new ClickSafeDial(rateFrame);
    rateDial->setFixedSize(dialSize, dialSize);
    rateDial->move(0, 0);
    rateDial->setRange(-100, 100);
    rateDial->setWrapping(false);  // 回転防止
    rateDial->setValue(static_cast<int>(settings.sapi.rate * 100));
    rateDial->update();  // 初期化バグ対策

    QLabel* rateLabel = new QLabel("Rate", rateFrame);
    rateLabel->setAlignment(Qt::AlignCenter);
    rateLabel->setGeometry(0, dialSize / 2 - 10, dialSize, 20);
    rateLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    dialRowLayout->addWidget(rateFrame);
    dialRowLayout->addSpacerItem(new QSpacerItem(40, 0, QSizePolicy::Fixed, QSizePolicy::Minimum));

    // --- Volume ダイヤル ---
    QFrame* volumeFrame = new QFrame();
    volumeFrame->setFixedSize(dialSize, dialSize);
    ClickSafeDial* volumeDial = new ClickSafeDial(volumeFrame);
    volumeDial->setFixedSize(dialSize, dialSize);
    volumeDial->move(0, 0);
    volumeDial->setRange(0, 200);
    volumeDial->setWrapping(false);  // 回転防止
    volumeDial->setValue(static_cast<int>(settings.sapi.volume * 100));
    volumeDial->update();  // 初期化バグ対策

    QLabel* volumeLabel = new QLabel("Volume", volumeFrame);
    volumeLabel->setAlignment(Qt::AlignCenter);
    volumeLabel->setGeometry(0, dialSize / 2 - 10, dialSize, 20);
    volumeLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    dialRowLayout->addWidget(volumeFrame);

    layout->addRow(dialRowLayout);

    // --- ジャンプ防止とリアルタイム反映 ---
	beforeSapiRate = rateDial->value();
	connect(rateDial, &QDial::valueChanged, tab, [this, rateDial, &settings](int v) {
		if (std::abs(v - beforeSapiRate) > 100) {
			QSignalBlocker blocker(rateDial);
			rateDial->setValue(beforeSapiRate);
			qDebug() << "SAPI Rate: large jump blocked:" << beforeSapiRate << "->" << v;
		} else {
			beforeSapiRate = v;
			settings.sapi.rate = static_cast<float>(v) / 100.0f;
			qDebug() << "SAPI Rate: updated to:" << settings.sapi.rate;
		}
	});

	beforeSapiVolume = volumeDial->value();

	connect(volumeDial, &QDial::valueChanged, tab, [this, volumeDial, &settings](int v) {
		if (std::abs(v - beforeSapiVolume) > 100) {
			QSignalBlocker blocker(volumeDial);
			volumeDial->setValue(beforeSapiVolume);
			qDebug() << "SAPI Volume: large jump blocked:" << beforeSapiVolume << "->" << v;
		} else {
			beforeSapiVolume = v;
			settings.sapi.volume = static_cast<float>(v) / 100.0f;
			qDebug() << "SAPI Volume: updated to:" << settings.sapi.volume;
		}
	});

    // その他のUI
//  layout->addRow(tr("声選択"), new QComboBox());
//  layout->addRow(tr("無音残"), new QSpinBox());

// --- 声選択 ---
	sapiVoiceCombo = new QComboBox();
	makeVoiceList(sapiVoiceCombo);
	int maxWidth = 0;
	QFontMetrics metrics(sapiVoiceCombo->font());
	for (int i = 0; i < sapiVoiceCombo->count(); ++i) {
		int width = metrics.horizontalAdvance(sapiVoiceCombo->itemText(i));
		maxWidth = qMax(maxWidth, width);
	}
	sapiVoiceCombo->view()->setMinimumWidth(maxWidth + 40);  // +40 は余白用
//	sapiVoiceCombo->addItem("デフォルト");  // 必要に応じて候補を追加
	int index = sapiVoiceCombo->findText(settings.sapi.voiceName);
	if (index < 0 ) index = 0;
		sapiVoiceCombo->setCurrentIndex(index);
	layout->addRow(tr("声選択"), sapiVoiceCombo);

// --- 無音残（ms単位など仮定） ---
	sapiSilentRemainSpin = new QSpinBox();
	sapiSilentRemainSpin->setRange(0, 5000);  // 範囲例: 0〜5秒
	sapiSilentRemainSpin->setValue(settings.sapi.muonZan);  // 保存値で初期化
	layout->addRow(tr("無音残"), sapiSilentRemainSpin);

	//    layout->addRow(tr("MeCabパス"), new QLineEdit());
    QPushButton* runPathLabel = new QPushButton(tr("voicevox4sapiパス…"));
    runPathLabel->setFlat(true);
    runPathLabel->setCursor(Qt::PointingHandCursor);
    runPathLabel->setToolTip(tr("クリックして voicevox4sapi を選択"));

	// パス入力欄
	sapiRunPathEdit = new QLineEdit(settings.sapi.voicevox4sapiRunPath);
	sapiRunPathEdit->setToolTip(sapiRunPathEdit->toolTip());
    layout->addRow(runPathLabel, sapiRunPathEdit);
	// ボタン押下でファイルダイアログを開く
    connect(runPathLabel, &QPushButton::clicked, this, [=]() {
        QString currentPath = sapiRunPathEdit->text();  // ← 最新のUI値を反映
        QString exePath = QFileDialog::getOpenFileName(
            tab,
            tr("voicevox4sapi を選択"),
            currentPath.isEmpty()
                ? ""
                : currentPath,
            tr("実行ファイル (*.exe);;すべてのファイル (*)")
        );
        if (!exePath.isEmpty()) {
            sapiRunPathEdit->setText(exePath);
        }
    });
	connect(sapiRunPathEdit, &QLineEdit::textChanged, sapiRunPathEdit,
			[&settings, this](const QString& text) {
        settings.sapi.voicevox4sapiRunPath = text;
		mecabPathEdit->setToolTip(text);
	});
 
    QLabel* modeLabel = new QLabel(tr("出力モード"));
    modeLabel->setToolTip(tr("SAPIに渡すデータ形式の指定です。\nVoiceVOX for SAPI で明示的に使う場合のみ設定が必要です。"));

// 出力モード
	sapiOutputModeCombo = new QComboBox();
	sapiOutputModeCombo->addItem("SSML", 0);
	sapiOutputModeCombo->addItem("PlainText", 1);
	sapiOutputModeCombo->setCurrentIndex(settings.sapi.outputMode);
	sapiOutputModeCombo->setToolTip(modeLabel->toolTip());
	layout->addRow(modeLabel, sapiOutputModeCombo);
	connect(sapiOutputModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), tab, [&settings](int index) {
        settings.sapi.outputMode = index;
    });

    return tab;

#else
QWidget* tab = new QWidget();
    QFormLayout* layout = new QFormLayout(tab);
    const SettingValues& settings = ProfileManager::instance().settings();

	QHBoxLayout* dialRowLayout = new QHBoxLayout();
	dialRowLayout->setAlignment(Qt::AlignHCenter);  // ★中央寄せ！

	int dialSize = 110;  // ← お好みで 100～120 の範囲で調整
// --- Rateダイヤル ---
	QFrame* rateFrame = new QFrame();
	rateFrame->setFixedSize(dialSize, dialSize);
	QDial* rateDial = new QDial(rateFrame);
	rateDial->setFixedSize(dialSize, dialSize);
	rateDial->move(0, 0);
	QLabel* rateLabel = new QLabel("Rate", rateFrame);
	rateLabel->setAlignment(Qt::AlignCenter);
	rateLabel->setGeometry(0, dialSize / 2 - 10, dialSize, 20);  // ラベル中央配置
	rateLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
	dialRowLayout->addWidget(rateFrame);
	dialRowLayout->addSpacerItem(new QSpacerItem(40, 0, QSizePolicy::Fixed, QSizePolicy::Minimum));

// --- Volumeダイヤル ---
	QFrame* volumeFrame = new QFrame();
	volumeFrame->setFixedSize(dialSize, dialSize);
	QDial* volumeDial = new QDial(volumeFrame);
	volumeDial->setFixedSize(dialSize, dialSize);
	volumeDial->move(0, 0);
	QLabel* volumeLabel = new QLabel("Volume", volumeFrame);
	volumeLabel->setAlignment(Qt::AlignCenter);
	volumeLabel->setGeometry(0, dialSize / 2 - 10, dialSize, 20);  // ラベル中央配置
	volumeLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
	dialRowLayout->addWidget(volumeFrame);

// 親レイアウトに追加
	layout->addRow(dialRowLayout);

	layout->addRow(tr("声選択"), new QComboBox());
    layout->addRow(tr("無音残"), new QSpinBox());

// ラベルと入力欄
	QLabel* runPathLabel = new QLabel(tr("VOICEVOXrun.exeパス"));
	runPathLabel->setToolTip(tr("VOICEVOX for sapiの音声使用時はこのパスを設定してください。\nVoiceVox coreをお使いの場合は不要です。"));

	QLineEdit* runPathEdit = new QLineEdit(settings.sapi.voicevox4sapiRunPath);
	runPathEdit->setToolTip(runPathLabel->toolTip());
	layout->addRow(runPathLabel, runPathEdit);

// 出力モード
	QLabel* modeLabel = new QLabel(tr("出力モード"));
	modeLabel->setToolTip(tr("SAPIに渡すデータ形式の指定です。\nVoiceVOX for SAPI で明示的に使う場合のみ設定が必要です。"));

	QComboBox* outputModeCombo = new QComboBox();
	outputModeCombo->addItem("SSML", 0);
	outputModeCombo->addItem("PlainText", 1);
	outputModeCombo->setCurrentIndex(settings.sapi.outputMode);
	outputModeCombo->setToolTip(modeLabel->toolTip());
	layout->addRow(modeLabel, outputModeCombo);
    return tab;
#endif
}

QWidget* SettingsDialog::createAqt10Tab() {
    QWidget* tab = new QWidget();

    return tab;
}

QWidget* SettingsDialog::createVoiceVoxTab() {
    SettingValues& settings = ProfileManager::instance().settings();
    QWidget* tab = new QWidget();
    QFormLayout* form = new QFormLayout(tab);

#if 1
#if 1

// dial(0-200)と実際の設定値(min〜max)を相互変換する。
// 速度/音量/無音は0.5〜2.0前後、ピッチは-0.15〜0.15など、パラメータごとに
// 意味のある範囲・中心値が異なるため、単純な「dial値/100」の共通式では
// ピッチのように0を中心にした対称範囲を持つ値を正しく表現できない
// （0を中心にできず、負の方向に振れない・初期位置が端に寄る等）。
// min/maxを引数として受け取り、初期反映・リアルタイム表示・確定処理の
// 3箇所全てで同じ換算式を使うことで、二重の変換ロジックが食い違う
// 不具合（以前のbindDialToProfile併用バグ）を防ぐ。
auto dialToValue = [](int v, float min, float max) -> float {
    return min + (v / 200.0f) * (max - min);
};
auto valueToDial = [](float value, float min, float max) -> int {
    return static_cast<int>(std::round(((value - min) / (max - min)) * 200.0f));
};

auto createLabeledDial = [&](const QString& labelText, ClickSafeDial*& dial, QLabel*& label,
                              float& settingValue, const QString& tooltipText, int& beforeValue,
                              float minValue, float maxValue) -> QWidget*
{
    const int dialSize = 100;

    // --- ダイヤルとフレーム ---
    QFrame* dialFrame = new QFrame();
    dialFrame->setFixedSize(dialSize, dialSize);

    dial = new ClickSafeDial(dialFrame);
    dial->setRange(0, 200);
    dial->setNotchesVisible(true);
    dial->setWrapping(false);
    dial->setFixedSize(dialSize, dialSize);
    dial->move(0, 0);
    dial->setToolTip(tooltipText);

    // --- 初期値反映 ---
    int initialValue = valueToDial(settingValue, minValue, maxValue);
    dial->blockSignals(true);
    dial->setValue(initialValue);
    dial->blockSignals(false);
    beforeValue = dial->value();  // 実際にセットされた値で整合を取る

    // --- 中央オーバーレイラベル ---
    QLabel* overlay = new QLabel(labelText, dialFrame);
    overlay->setAlignment(Qt::AlignCenter);
    overlay->setGeometry(0, dialSize / 2 - 10, dialSize, 20);
    overlay->setAttribute(Qt::WA_TransparentForMouseEvents);
    overlay->setStyleSheet(
        "QLabel { background: transparent; font-weight: bold; } "
        "QToolTip { color: black; background-color: white; border: 1px solid black; }");
    overlay->setToolTip(tooltipText);

    // ★ 下部の数値表示オーバーレイ（リアルタイム数値）
    QLabel* valueOverlay = new QLabel(dialFrame);
    valueOverlay->setAlignment(Qt::AlignCenter);
    valueOverlay->setGeometry(0, dialSize / 2 + 8, dialSize, 20);
    valueOverlay->setAttribute(Qt::WA_TransparentForMouseEvents);
    valueOverlay->setStyleSheet("QLabel { background: transparent; font-size: 10px; }");
    valueOverlay->setText(QString::number(settingValue, 'f', 2));  // 初期値

    // --- ダイヤル・フレームを縦配置 ---
    QVBoxLayout* layout = new QVBoxLayout();
    layout->setAlignment(Qt::AlignCenter);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(dialFrame);

    QWidget* container = new QWidget();
    container->setLayout(layout);

    // --- 値変化を即座に設定へ反映（リアルタイム） ---
    // ★ 以前はsliderReleased（ドラッグ終了）時のみ設定値へ確定する作りだったが、
    //   QDialはマウスホイールや矢印キーでも値を変更でき、その場合はsliderPressed/
    //   sliderReleasedが一切発火せずvalueChangedだけが飛ぶ。そのため、ホイール操作や
    //   キー操作でダイヤルの表示数値は変わって見えるのに、実際のsettingValueには
    //   一度も反映されない（設定ダイアログを開き直すと元の値に戻る／VoiceVoxにも
    //   反映されない）という不具合があった。valueChangedのたびに即時反映するよう修正。
    //   （pendingValueというローカル変数をラムダ参照キャプチャして後で読む古い実装は、
    //   createLabeledDial呼び出し時のスタックフレームに属するため、後から発火する
    //   スロットから読むとダングリング参照になる未定義動作でもあった）
    connect(dial, &QDial::valueChanged, container, [=, &settingValue]() mutable {
        settingValue = dialToValue(dial->value(), minValue, maxValue);
        valueOverlay->setText(QString::number(settingValue, 'f', 2));
    });

    // --- ドラッグ・クリック終了時：ダイヤルの再描画トリガーのみ ---
    connect(dial, &QDial::sliderReleased, container, [=, &beforeValue]() mutable {
        const int v = dial->value();
        beforeValue = v;
        qDebug() << labelText << "confirmed:" << dialToValue(v, minValue, maxValue);
        dial->blockSignals(true);
        dial->setValue(v == 0 ? 1 : 0);  // ダミー
        dial->setValue(v);               // 正しい値で再描画トリガー
        dial->blockSignals(false);
        dial->update();
        dial->repaint();
    });

    return container;
};
#else
	auto createLabeledDial = [&](const QString& labelText, ClickSafeDial*& dial, QLabel*& label, float& settingValue, const QString& tooltipText, int& beforeValue) -> QWidget* {
        const int dialSize = 100;

        // --- ダイヤルと中央ラベル ---
        QFrame* dialFrame = new QFrame();
        dialFrame->setFixedSize(dialSize, dialSize);

//        dial = new QDial(dialFrame);
		dial = new ClickSafeDial(dialFrame);
        dial->setRange(0, 200);
        dial->setNotchesVisible(true);
        dial->setWrapping(false);
        dial->setFixedSize(dialSize, dialSize);
        dial->move(0, 0);
        dial->setValue(static_cast<int>(settingValue * 100));
        dial->setToolTip(tooltipText);
		dial->update();  // 再描画を促す（ただしこれだけでは不完全）

        QLabel* overlay = new QLabel(labelText, dialFrame);
        overlay->setAlignment(Qt::AlignCenter);
        overlay->setGeometry(0, dialSize / 2 - 10, dialSize, 20);
        overlay->setAttribute(Qt::WA_TransparentForMouseEvents);
        overlay->setStyleSheet("QLabel { background: transparent; font-weight: bold; } QToolTip { color: black; background-color: white; border: 1px solid black; }");
        overlay->setToolTip(tooltipText);

        // --- 縦配置（中央揃え） ---
        QVBoxLayout* layout = new QVBoxLayout();
        layout->setAlignment(Qt::AlignCenter);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(dialFrame);

        QWidget* container = new QWidget();
        container->setLayout(layout);

        connect(dial, &QDial::valueChanged, container, [=, &settingValue, &beforeValue](int v) mutable {
            if (std::abs(v - beforeValue) > 100) {
                dial->setValue(beforeValue);
                qDebug() << labelText << "large jump blocked:" << beforeValue << "->" << v;
            } else {
                beforeValue = v;
                settingValue = v / 100.0f;
                qDebug() << labelText << "updated to:" << settingValue;
            }
        });

        return container;
    };
#endif
#else
    auto createLabeledDial = [&](const QString& overlayText, QDial*& dial, QLabel*& label, float& settingValue, const QString& tooltipText, int& beforeValue) -> QWidget* {
        const int dialSize = 80;
#if 1
	QFrame* frame = new QFrame();
	frame->setFixedSize(dialSize, dialSize);

	QVBoxLayout* frameLayout = new QVBoxLayout(frame);
	frameLayout->setContentsMargins(0, 0, 0, 0);
	frameLayout->setAlignment(Qt::AlignHCenter);  // 中央揃え

	dial = new QDial();
	dial->setRange(0, 200);
	dial->setNotchesVisible(true);
	dial->setWrapping(false);
	dial->setFixedSize(dialSize, dialSize);
	dial->setValue(static_cast<int>(settingValue * 100));
    dial->setToolTip(tooltipText);
	frameLayout->addWidget(dial);

// ラベルを dial の上に重ねる
	QLabel* overlay = new QLabel(overlayText, frame);
	overlay->setAlignment(Qt::AlignCenter);
	overlay->setGeometry(0, dialSize / 2 - 20, dialSize, 20);
	overlay->setAttribute(Qt::WA_TransparentForMouseEvents);
	overlay->setStyleSheet("QLabel { background: transparent; font-weight: bold; }");
	overlay->setToolTip(tooltipText);
#else
        QFrame* frame = new QFrame();
        frame->setFixedSize(dialSize, dialSize);

        dial = new QDial(frame);
        dial->setRange(0, 200);
        dial->setNotchesVisible(true);
        dial->setWrapping(false);
        dial->setFixedSize(dialSize, dialSize);
        dial->move(0, 0);
        dial->setValue(static_cast<int>(settingValue * 100));

        QLabel* overlay = new QLabel(overlayText, frame);
        overlay->setAlignment(Qt::AlignCenter);
        overlay->setGeometry(0, dialSize / 2 - 10, dialSize, 20);
        overlay->setAttribute(Qt::WA_TransparentForMouseEvents);
        overlay->setStyleSheet("QLabel { background: transparent; font-weight: bold; }");
        overlay->setToolTip(tooltipText);
#endif
        label = new QLabel(QString::number(settingValue, 'f', 2));
        label->setAlignment(Qt::AlignCenter);

        QVBoxLayout* layout = new QVBoxLayout();
        layout->addWidget(frame);
        layout->addWidget(label);

        QWidget* container = new QWidget();
        container->setLayout(layout);

        connect(dial, &QDial::valueChanged, container, [=, &settingValue, &beforeValue](int v) mutable {
            if (std::abs(v - beforeValue) > 100) {
                dial->setValue(beforeValue);
                qDebug() << overlayText << "large jump blocked:" << beforeValue << "->" << v;
            } else {
                beforeValue = v;
                float newValue = v / 100.0f;
                label->setText(QString::number(newValue, 'f', 2));
                settingValue = newValue;
                qDebug() << overlayText << "updated to:" << newValue;
            }
        });

        return container;
    };
#endif
    beforeSpeed = settings.vvox.speed;
    beforePitch = settings.vvox.pitch;
    beforeVolume = settings.vvox.volume;
    beforePause = settings.vvox.intonation;
    QHBoxLayout* dialRow1 = new QHBoxLayout();
    dialRow1->addWidget(createLabeledDial(tr("速度"), speedDial, speedLabel, settings.vvox.speed, tr("読み上げ速度倍率"), beforeSpeed, 0.5f, 1.5f));
    dialRow1->addWidget(createLabeledDial(tr("ピッチ"), pitchDial, pitchLabel, settings.vvox.pitch, tr("音の高さ調整"), beforePitch, -0.15f, 0.15f));

    QHBoxLayout* dialRow2 = new QHBoxLayout();
    dialRow2->addWidget(createLabeledDial(tr("音量"), volumeDial, volumeLabel, settings.vvox.volume, tr("出力ボリューム倍率"), beforeVolume, 0.5f, 2.0f));
    dialRow2->addWidget(createLabeledDial(tr("無音"), pauseDial, pauseLabel, settings.vvox.intonation, tr("句読点後の無音時間倍率"), beforePause, 0.5f, 2.0f));

    form->addRow(dialRow1);
    form->addRow(dialRow2);

    // ★ 以前はここでbindDialToProfile()も併用していたが、createLabeledDial側の
    //   sliderReleasedハンドラと前提が食い違う別スケール式で同じダイヤルの
    //   settingValueを上書きし合っていた。特にピッチ(-0.15〜0.15)では初期ダイヤル
    //   位置と数値表示が完全に矛盾する不具合の原因になっていたため、min/maxを
    //   createLabeledDial自体に渡す形で一本化し、bindDialToProfile()は廃止。

    // --- 話者ID ---
    speakerCombo = new QComboBox();
	VoicevoxmodelListRead(speakerCombo);
//    speakerCombo->addItem(tr("未選択"), 0);
//    speakerCombo->addItem("1: 四国めたん", 1);
//    speakerCombo->addItem("2: ずんだもん", 2);
    speakerCombo->setCurrentIndex(speakerCombo->findData(settings.vvox.speakerId));
    form->addRow(tr("音声選択"), speakerCombo);

    // --- VVM フォルダ（0.16.x）---
    {
        QHBoxLayout* vvmRow = new QHBoxLayout();
        vvmPathEdit = new QLineEdit(settings.vvox.vvmDir);
        vvmPathEdit->setPlaceholderText(tr("例: C:/path/to/vvm/"));
        QPushButton* vvmBrowse = new QPushButton(tr("参照..."));
        vvmRow->addWidget(vvmPathEdit);
        vvmRow->addWidget(vvmBrowse);
        form->addRow(tr("VVMフォルダ"), vvmRow);
        connect(vvmBrowse, &QPushButton::clicked, this, [this]() {
            QString path = QFileDialog::getExistingDirectory(
                this, tr("VVMフォルダを選択"), vvmPathEdit->text());
            if (!path.isEmpty()) {
                vvmPathEdit->setText(path);
                VoicevoxmodelListRead(speakerCombo, path);
            }
        });
        connect(vvmPathEdit, &QLineEdit::editingFinished, this, [this]() {
            VoicevoxmodelListRead(speakerCombo, vvmPathEdit->text().trimmed());
        });
    }

    // --- GPU使用 ---
// チェックボックス作成（ラベルは左側になる）
	useGpuCheck = new QCheckBox(tr("GPUを使用する  "));
	useGpuCheck->setLayoutDirection(Qt::RightToLeft);
	useGpuCheck->setChecked(settings.vvox.useGpu);

// ダミーの透明ウィジェット（幅ゼロでもいいが、あえて少し広めに）
	QWidget* dummy = new QWidget();
	dummy->setFixedWidth(1);  // or = new QLabel("");

	form->addRow("", new QLabel());  // スペーサー行（省略可）
	form->addRow(useGpuCheck, dummy);

return tab;
}
/*
	ini.setValue("vvox/corePath", s.vvox.corePath);
    ini.setValue("vvox/modelJsonPath", s.vvox.modelJsonPath);
    ini.setValue("vvox/speakerId", s.vvox.speakerId);
    ini.setValue("vvox/volume", s.vvox.volume);
    ini.setValue("vvox/speed", s.vvox.speed);
    ini.setValue("vvox/pitch", s.vvox.pitch);
    ini.setValue("vvox/intonation", s.vvox.intonation);
    ini.setValue("vvox/useGpu", s.vvox.useGpu);
*/

#if 0
// スロット関数（QDialの値が変わったときに呼ばれる）
void SettingsDialog::onDialValueChangedspeedDial(int value)
{
    int currentValue = speedDial->value();
    // 大きなジャンプ（最小→最大 or 最大→最小）を防ぐ
    qDebug() << "[Volume] currentValue:" << currentValue << "value:" << value;
    if (std::abs(value - beforspeed) > (200/2)) {
        speedDial->setValue(beforspeed);
        qDebug() << "[Volume] large jump blocked:" << currentValue << "->" << value;
    } else {
        beforspeed = value;
    }
    // ここに値に応じた処理を書く
    qDebug() << "Dial value changed:" << value;

    // 例: ラベルに表示する
//    volumeDial->setText(QString("現在値: %1").arg(value));
}

void SettingsDialog::onDialValueChangedpitchDial(int value)
{
    int currentValue = pitchDial->value();
    // 大きなジャンプ（最小→最大 or 最大→最小）を防ぐ
    qDebug() << "[Volume] currentValue:" << currentValue << "value:" << value;
    if (std::abs(value - beforpitch) > (200/2)) {
        pitchDial->setValue(beforpitch);
        qDebug() << "[Volume] large jump blocked:" << currentValue << "->" << value;
    } else {
        beforpitch = value;
    }
    // ここに値に応じた処理を書く
    qDebug() << "Dial value changed:" << value;

    // 例: ラベルに表示する
//    volumeDial->setText(QString("現在値: %1").arg(value));
}

void SettingsDialog::onDialValueChangedvolumeDial(int value)
{
    int currentValue = volumeDial->value();
    // 大きなジャンプ（最小→最大 or 最大→最小）を防ぐ
    qDebug() << "[Volume] currentValue:" << currentValue << "value:" << value;
    if (std::abs(value - beforvolume) > (200/2)) {
        volumeDial->setValue(beforvolume);
        qDebug() << "[Volume] large jump blocked:" << currentValue << "->" << value;
    } else {
        beforvolume = value;
    }
    // ここに値に応じた処理を書く
    qDebug() << "Dial value changed:" << value;

    // 例: ラベルに表示する
//    volumeDial->setText(QString("現在値: %1").arg(value));
}

void SettingsDialog::onDialValueChangedpauseDial(int value)
{
    int currentValue = pauseDial->value();
    // 大きなジャンプ（最小→最大 or 最大→最小）を防ぐ
    qDebug() << "[Volume] currentValue:" << currentValue << "value:" << value;
    if (std::abs(value - beforpause) > (200/2)) {
        pauseDial->setValue(beforpause);
        qDebug() << "[Volume] large jump blocked:" << currentValue << "->" << value;
    } else {
        beforpause = value;
    }
    // ここに値に応じた処理を書く
    qDebug() << "Dial value changed:" << value;

    // 例: ラベルに表示する
//    volumeDial->setText(QString("現在値: %1").arg(value));
}
#endif

QWidget* SettingsDialog::createFastTextTab()
{
    QWidget* tab = new QWidget;
    QFormLayout* formLayout = new QFormLayout(tab);

//    fasttextModelPathEdit = new QLineEdit;
//    formLayout->addRow(tr("モデルファイル"), fasttextModelPathEdit);
	QPushButton* fasttextModelLabel = new QPushButton("モデルファイル");
	QLineEdit* fasttextModelPathEdit = new QLineEdit;
	connect(fasttextModelLabel, &QPushButton::clicked, this, [=] {
		QString file = QFileDialog::getOpenFileName(this, "fasttext モデルファイルを選択", "", "*.bin");
		if (!file.isEmpty()) fasttextModelPathEdit->setText(file);
	});

//    fasttextLabelCsvEdit = new QLineEdit;
//    formLayout->addRow(tr("ラベル定義CSV"), fasttextLabelCsvEdit);
	QPushButton* fasttextCsvLabel = new QPushButton("ラベル定義CSV");
	QLineEdit* fasttextLabelCsvEdit = new QLineEdit;
	connect(fasttextCsvLabel, &QPushButton::clicked, this, [=] {
		QString file = QFileDialog::getOpenFileName(this, "ラベル定義CSVファイルを選択", "", "*.bin");
		if (!file.isEmpty()) fasttextLabelCsvEdit->setText(file);
	});

    fasttextThresholdSpin = new QSpinBox;
    fasttextThresholdSpin->setRange(0, 100);
    fasttextThresholdSpin->setValue(70);
    fasttextThresholdSpin->setEnabled(false);
    formLayout->addRow(tr("しきい値 (%)"), fasttextThresholdSpin);

    fasttextAutoCorrectionCheck = new QCheckBox(tr("自動補正を有効にする"));
    fasttextAutoCorrectionCheck->setChecked(false);
    fasttextAutoCorrectionCheck->setEnabled(false);
    formLayout->addRow(fasttextAutoCorrectionCheck);

    auto* fasttextDebugNote = new QLabel(tr(
        "※ 未デバッグ：このタブの設定項目は現在使用されていません。\n"
        "読み上げ内部で使用するfastText/BERT処理とは別の旧設定UIです。"));
    fasttextDebugNote->setWordWrap(true);
    fasttextDebugNote->setStyleSheet(QStringLiteral("color:#b06000; font-weight:bold;"));
    formLayout->addRow(fasttextDebugNote);

    return tab;
}

#if 0
QWidget* SettingsDialog::createLlamaTab()
{
	SettingValues& settings = ProfileManager::instance().settings();
    QWidget* tab = new QWidget;
    QFormLayout* formLayout = new QFormLayout(tab);

	QPushButton* llamaExeLabel = new QPushButton("実行ファイルパス");
	QLineEdit* llamaExePathEdit = new QLineEdit;
	connect(llamaExeLabel, &QPushButton::clicked, this, [=] {
		QString file = QFileDialog::getOpenFileName(this, "llama.cpp 実行ファイルを選択", "", "*.exe");
		if (!file.isEmpty()) llamaExePathEdit->setText(file);
	});
	llamaExePathEdit->setText( settings.llama.llamaExePath );
//    llamaExePathEdit = new QLineEdit;
//    formLayout->addRow(tr("実行ファイルパス"), llamaExePathEdit);

	QPushButton* llamaModelLabel = new QPushButton("モデルファイルパス");
	QLineEdit* llamaModelPathEdit = new QLineEdit;
	connect(llamaModelLabel, &QPushButton::clicked, this, [=] {
		QString file = QFileDialog::getOpenFileName(this, "モデルファイルパスを選択", "", "*.exe");
		if (!file.isEmpty()) llamaModelPathEdit->setText(file);
	});
	llamaModelPathEdit->setText( settings.llama.modelPath );
//    llamaModelPathEdit = new QLineEdit;
//    formLayout->addRow(tr("モデルファイルパス"), llamaModelPathEdit);

    llamaContextSpin = new QSpinBox;
    llamaContextSpin->setRange(1, 4096);
    llamaContextSpin->setValue(settings.llama.contextLength);
    formLayout->addRow(tr("文脈ウィンドウ長"), llamaContextSpin);

    llamaPredictSpin = new QSpinBox;
    llamaPredictSpin->setRange(1, 1024);
    llamaPredictSpin->setValue(settings.llama.predictTokens);
    formLayout->addRow(tr("予測トークン数"), llamaPredictSpin);

    llamaTemperatureEdit = new QLineEdit;
// QString::number で適度な精度で文字列化（例：小数点以下1桁～2桁）
	llamaTemperatureEdit->setText(QString::number(settings.llama.temperature, 'f', 2));
    formLayout->addRow(tr("温度"), llamaTemperatureEdit);

    llamaEnabledCheck = new QCheckBox(tr("llama.cpp を有効にする"));
	llamaEnabledCheck->setChecked(settings.llama.enabled);
    formLayout->addRow(llamaEnabledCheck);

    QLabel* llamaHintLabel = new QLabel(tr("※ メモリ不足のため使用できません"));
    llamaHintLabel->setVisible(false);
    formLayout->addRow(llamaHintLabel);

    QLabel* llamaHintLabel2 = new QLabel(tr("※ このタブの設定は次回起動に有効になります！"));
    formLayout->addRow(llamaHintLabel2);

    // ヒント表示をマウスホバーで
    llamaHintLabel->installEventFilter(this);
    return tab;
}
#endif

bool SettingsDialog::eventFilter(QObject* obj, QEvent* event)
{
    if (obj == llamaHintLabel && event->type() == QEvent::ToolTip) {
        QToolTip::showText(cursor().pos(), tr("空きメモリが不足しているため llama.cpp は使用できません"));
        return true;
    }
    return QDialog::eventFilter(obj, event);
}

QWidget* SettingsDialog::createDictTab() {
    QWidget* tab = new QWidget();
    QVBoxLayout* layout = new QVBoxLayout(tab);

    auto addPathRow = [&](const QString& labelText, QLineEdit*& edit,
                          bool isExe, const QString& tooltip) {
        QPushButton* btn = new QPushButton(labelText);
        btn->setFlat(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setToolTip(tooltip);
        edit = new QLineEdit();
        layout->addWidget(btn);
        layout->addWidget(edit);
        connect(edit, &QLineEdit::textChanged, edit, [=](const QString& t){ edit->setToolTip(t); });
        if (isExe) {
            connect(btn, &QPushButton::clicked, this, [=]() {
                QString path = QFileDialog::getOpenFileName(tab, labelText, edit->text(),
                                                            tr("実行ファイル (*.exe);;全ファイル (*.*)"));
                if (!path.isEmpty()) edit->setText(path);
            });
        } else {
            connect(btn, &QPushButton::clicked, this, [=]() {
                QString path = QFileDialog::getOpenFileName(tab, labelText, edit->text(),
                                                            tr("SQLiteデータベース (*.sqlite *.db);;全ファイル (*.*)"));
                if (!path.isEmpty()) edit->setText(path);
            });
        }
    };

    // 広辞苑グループ
    QLabel* kojienGroup = new QLabel(tr("【広辞苑】両方設定した時のみ検索を行います"));
    kojienGroup->setStyleSheet("font-weight: bold;");
    layout->addWidget(kojienGroup);
    addPathRow(tr("ebwinc.exe パス..."), kojienExeEdit, true,
               tr("EBWin4 の ebwinc.exe を選択してください"));
    // EB データはフォルダー選択
    {
        QPushButton* btn = new QPushButton(tr("EB データディレクトリ..."));
        btn->setFlat(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setToolTip(tr("広辞苑 EB データのフォルダーを選択してください"));
        kojienDataEdit = new QLineEdit();
        layout->addWidget(btn);
        layout->addWidget(kojienDataEdit);
        connect(kojienDataEdit, &QLineEdit::textChanged, kojienDataEdit,
                [=](const QString& t){ kojienDataEdit->setToolTip(t); });
        connect(btn, &QPushButton::clicked, this, [=]() {
            QString path = QFileDialog::getExistingDirectory(tab, tr("EB データディレクトリを選択"),
                                                             kojienDataEdit->text());
            if (!path.isEmpty()) kojienDataEdit->setText(path);
        });
    }
    layout->addSpacing(12);

    // JMdict グループ
    QLabel* jmdictGroup = new QLabel(tr("【JMdict】"));
    jmdictGroup->setStyleSheet("font-weight: bold;");
    layout->addWidget(jmdictGroup);
    jmdictEnabledCheck = new QCheckBox(tr("JMdict を使用する"));
    layout->addWidget(jmdictEnabledCheck);
    // JMdict パス行
    {
        QPushButton* btn = new QPushButton(tr("jmdict.sqlite パス..."));
        btn->setFlat(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setToolTip(tr("クリックして jmdict.sqlite を選択"));
        jmdictDbEdit = new QLineEdit();
        layout->addWidget(btn);
        layout->addWidget(jmdictDbEdit);
        connect(jmdictDbEdit, &QLineEdit::textChanged, jmdictDbEdit,
                [=](const QString& t){ jmdictDbEdit->setToolTip(t); });
        connect(btn, &QPushButton::clicked, this, [=]() {
            QString path = QFileDialog::getOpenFileName(this, tr("jmdict.sqlite を選択"),
                                                        jmdictDbEdit->text(),
                                                        tr("SQLite (*.sqlite *.db);;全ファイル (*.*)"));
            if (!path.isEmpty()) jmdictDbEdit->setText(path);
        });
    }

    layout->addSpacing(12);

    // 青空コーパス グループ
    QLabel* aozoraGroup = new QLabel(tr("【青空コーパス】"));
    aozoraGroup->setStyleSheet("font-weight: bold;");
    layout->addWidget(aozoraGroup);
    aozoraEnabledCheck = new QCheckBox(tr("青空コーパスを使用する"));
    layout->addWidget(aozoraEnabledCheck);
    addPathRow(tr("aozora_corpus.sqlite パス..."), aozoraDbEdit, false,
               tr("aozora_corpus.sqlite を選択してください"));

    layout->addSpacing(12);

    // Juman++ グループ
    QLabel* jumanGroup = new QLabel(tr("【Juman++】 ※ 別途インストールが必要です"));
    jumanGroup->setStyleSheet("font-weight: bold;");
    layout->addWidget(jumanGroup);
    jumanEnabledCheck = new QCheckBox(tr("Juman++ を使用する"));
    jumanEnabledCheck->setToolTip(tr(
        "Juman++ は任意です。無効でも読み上げできますが、読みや単語の区切り"
        "（分かち書き）の検証・補正に使用しているため、文章によっては誤読が増える場合があります。"));
    layout->addWidget(jumanEnabledCheck);
    // Juman++ exe パス（参照ボタン押下時にインストール案内を表示）
    {
        QPushButton* btn = new QPushButton(tr("jumanpp_v2.exe パス..."));
        btn->setFlat(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setToolTip(tr("クリックして jumanpp_v2.exe を選択（初回はインストール案内を表示します）"));
        jumanExeEdit = new QLineEdit();
        layout->addWidget(btn);
        layout->addWidget(jumanExeEdit);
        connect(jumanExeEdit, &QLineEdit::textChanged, jumanExeEdit,
                [=](const QString& t){ jumanExeEdit->setToolTip(t); });
        connect(btn, &QPushButton::clicked, this, [=]() {
            auto& settings = ProfileManager::instance().settings();
            if (!settings.jyuman.jumanDlGuideSeen) {
                const QString appDir = QCoreApplication::applicationDirPath();
                const QString installDir = QDir::toNativeSeparators(appDir + "/jumanpp");
                QDialog dlg(this);
                dlg.setWindowTitle(tr("Juman++ のインストール"));
                dlg.setMinimumWidth(520);
                QVBoxLayout* vl = new QVBoxLayout(&dlg);
                QLabel* info = new QLabel(tr(
                    "<b>Juman++</b> は京都大学が開発した形態素解析器です（Apache 2.0）。<br><br>"
                    "<b>【ダウンロード先】</b><br>"
                    "<a href='https://github.com/ku-nlp/jumanpp/releases'>"
                    "https://github.com/ku-nlp/jumanpp/releases</a><br><br>"
                    "公式配布はソース（<tt>.tar.xz</tt>、約300MB）のみで、Windows用のビルド済みバイナリは"
                    "配布されていません。<b>CMake等でご自身でビルドが必要です</b>。<br><br>"
                    "<b>【インストール先】</b><br>"
                    "ビルド後、生成された <tt>jumanpp_v2.exe</tt> と <tt>libexec/</tt> 一式を"
                    "以下のフォルダーに配置してください：<br>"
                    "<tt>%1</tt><br><br>"
                    "<b>【配置後のフォルダー構成例】</b><br>"
                    "<tt>%1\\jumanpp_v2.exe<br>"
                    "%1\\libexec\\jumandic.conf<br>"
                    "%1\\libexec\\（辞書ファイル群）</tt><br><br>"
                    "配置後にこのアプリを再起動すると自動で認識されます。"
                ).arg(installDir));
                info->setOpenExternalLinks(true);
                info->setWordWrap(true);
                vl->addWidget(info);
                {
                    QPushButton* copyBtn = new QPushButton(tr("URLをコピー"));
                    vl->addWidget(copyBtn);
                    const QString url = "https://github.com/ku-nlp/jumanpp/releases";
                    connect(copyBtn, &QPushButton::clicked, &dlg, [copyBtn, url]() {
                        QGuiApplication::clipboard()->setText(url);
                        copyBtn->setText(tr("コピーしました"));
                    });
                }
                QCheckBox* noMore = new QCheckBox(tr("次回から表示しない"));
                vl->addWidget(noMore);
                QDialogButtonBox* bb = new QDialogButtonBox(
                    QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
                connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
                connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
                vl->addWidget(bb);
                const int guideResult = dlg.exec();
                if (guideResult == QDialog::Accepted && noMore->isChecked()) {
                    settings.jyuman.jumanDlGuideSeen = true;
                    ProfileManager::instance().save();
                }
            }
            QString path = QFileDialog::getOpenFileName(this, tr("jumanpp_v2.exe を選択"),
                                                        jumanExeEdit->text(),
                                                        tr("実行ファイル (*.exe);;全ファイル (*.*)"));
            if (!path.isEmpty()) jumanExeEdit->setText(path);
        });
    }
    // オプション行（jumandic.conf 参照ボタン付き）
    {
        QLabel* optLabel = new QLabel(tr("起動オプション（--config= など）"));
        layout->addWidget(optLabel);

        QHBoxLayout* optRow = new QHBoxLayout();
        jumanOptionsEdit = new QLineEdit();
        optRow->addWidget(jumanOptionsEdit);

        QPushButton* confBtn = new QPushButton(tr("jumandic.conf ..."));
        confBtn->setToolTip(tr("jumandic.conf を選択して --config= に設定します"));
        optRow->addWidget(confBtn);
        layout->addLayout(optRow);

        connect(jumanOptionsEdit, &QLineEdit::textChanged, jumanOptionsEdit,
                [=](const QString& t){ jumanOptionsEdit->setToolTip(t); });

        connect(confBtn, &QPushButton::clicked, this, [=]() {
            // 現在の --config= から初期ディレクトリを推定
            QString current = jumanOptionsEdit->text();
            QString initDir;
            const QString prefix = "--config=";
            int idx = current.indexOf(prefix);
            if (idx >= 0)
                initDir = QFileInfo(current.mid(idx + prefix.length())).absolutePath();
            else if (!jumanExeEdit->text().isEmpty())
                initDir = QFileInfo(jumanExeEdit->text()).absolutePath();

            QString path = QFileDialog::getOpenFileName(
                this, tr("jumandic.conf を選択"), initDir,
                tr("設定ファイル (*.conf);;全てのファイル (*)"));
            if (!path.isEmpty())
                jumanOptionsEdit->setText("--config=" + QDir::toNativeSeparators(path));
        });
    }

    layout->addStretch();
    return tab;
}

void SettingsDialog::addSymbolReadingRow(const QString& symbol, const QString& reading)
{
    int row = symbolReadingTableWidget->rowCount();
    symbolReadingTableWidget->insertRow(row);
    QTableWidgetItem* symbolItem = new QTableWidgetItem(symbol);
    symbolItem->setFlags(symbolItem->flags() & ~Qt::ItemIsEditable);  // 記号自体は「追加」ダイアログ経由のみ（検証済み文字のみ通す）
    symbolReadingTableWidget->setItem(row, 0, symbolItem);
    symbolReadingTableWidget->setItem(row, 1, new QTableWidgetItem(reading));
}

QWidget* SettingsDialog::createMorphologyTestTab()
{
    QWidget* tab = new QWidget();
    QVBoxLayout* layout = new QVBoxLayout(tab);

    QLabel* description = new QLabel(tr(
        "開発中の形態素解析プログラムへ原文をUTF-8で標準入力し、"
        "標準出力をInfoWindowへ表示するための設定です。"));
    description->setWordWrap(true);
    layout->addWidget(description);

    morphologyTestEnabledCheck = new QCheckBox(tr("テスト用形態素解析プログラムを使用する"));
    layout->addWidget(morphologyTestEnabledCheck);

    QFormLayout* form = new QFormLayout();
    QWidget* exeRowWidget = new QWidget(tab);
    QHBoxLayout* exeRow = new QHBoxLayout(exeRowWidget);
    exeRow->setContentsMargins(0, 0, 0, 0);
    morphologyTestExeEdit = new QLineEdit(exeRowWidget);
    morphologyTestExeEdit->setPlaceholderText(tr("形態素解析プログラムの実行ファイル"));
    QPushButton* browseButton = new QPushButton(tr("参照..."), exeRowWidget);
    exeRow->addWidget(morphologyTestExeEdit, 1);
    exeRow->addWidget(browseButton);
    form->addRow(tr("実行ファイル:"), exeRowWidget);

    morphologyTestOptionsEdit = new QLineEdit(tab);
    morphologyTestOptionsEdit->setPlaceholderText(tr("例: --config config.json --mode C"));
    morphologyTestOptionsEdit->setToolTip(tr("空白を含む引数は引用符で囲んでください。"));
    form->addRow(tr("オプション:"), morphologyTestOptionsEdit);

    morphologyTestTimeoutSpin = new QSpinBox(tab);
    morphologyTestTimeoutSpin->setRange(100, 60000);
    morphologyTestTimeoutSpin->setSingleStep(500);
    morphologyTestTimeoutSpin->setSuffix(tr(" ms"));
    morphologyTestTimeoutSpin->setValue(5000);
    form->addRow(tr("タイムアウト:"), morphologyTestTimeoutSpin);
    layout->addLayout(form);

    QLabel* ioNote = new QLabel(tr(
        "入出力仕様: stdin=UTF-8原文、stdout=UTF-8解析結果。"
        "作業フォルダーは実行ファイルのあるフォルダーを使用します。"));
    ioNote->setWordWrap(true);
    layout->addWidget(ioNote);
    layout->addStretch();

    connect(browseButton, &QPushButton::clicked, this, [this]() {
        QString initialDir = morphologyTestExeEdit->text();
        if (!initialDir.isEmpty()) initialDir = QFileInfo(initialDir).absolutePath();
        QString path = QFileDialog::getOpenFileName(
            this, tr("形態素解析プログラムを選択"), initialDir,
#ifdef Q_OS_WIN
            tr("実行ファイル (*.exe);;すべてのファイル (*)"));
#else
            tr("すべてのファイル (*)"));
#endif
        if (!path.isEmpty()) morphologyTestExeEdit->setText(QDir::toNativeSeparators(path));
    });

    return tab;
}

QWidget* SettingsDialog::createOtherTab() {
    QWidget* tab = new QWidget();
    QVBoxLayout* layout = new QVBoxLayout(tab);

//    layout->addWidget(new QCheckBox(tr("テキスト背景色　黒")));
//    layout->addWidget(new QCheckBox(tr("モニター休止連動Pause")));
//    layout->addWidget(new QCheckBox(tr("記号読みSkip")));
    BackColorCheck = new QCheckBox(tr("テキスト背景色　黒"));
    layout->addWidget(BackColorCheck);
    displayPauseCheck = new QCheckBox(tr("モニター休止連動Pause"));
    layout->addWidget(displayPauseCheck);
    QLabel* symbolTableLabel = new QLabel(tr("記号読み設定（登録した記号のみ読み上げます。未登録の記号は無音／読点扱いになります）"));
    layout->addWidget(symbolTableLabel);

    symbolReadingTableWidget = new QTableWidget(0, 2);
    symbolReadingTableWidget->setHorizontalHeaderLabels({ tr("記号"), tr("読み") });
    symbolReadingTableWidget->horizontalHeader()->setStretchLastSection(true);
    symbolReadingTableWidget->setMaximumHeight(200);
    layout->addWidget(symbolReadingTableWidget);

    QHBoxLayout* symbolBtnRow = new QHBoxLayout();
    QPushButton* addSymbolBtn = new QPushButton(tr("追加"));
    QPushButton* removeSymbolBtn = new QPushButton(tr("削除"));
    symbolBtnRow->addWidget(addSymbolBtn);
    symbolBtnRow->addWidget(removeSymbolBtn);
    symbolBtnRow->addStretch();
    layout->addLayout(symbolBtnRow);

    connect(addSymbolBtn, &QPushButton::clicked, this, [=]() {
        bool ok = false;
        QString symbol = QInputDialog::getText(this, tr("記号を追加"),
            tr("記号（半角・全角記号1文字、またはゐ/ゑ等）"), QLineEdit::Normal, QString(), &ok);
        if (!ok || symbol.isEmpty())
            return;
        if (!isRegistrableSymbolChar(symbol)) {
            QMessageBox::warning(this, tr("登録できません"),
                tr("漢字・ひらがな・カタカナ・英数字は登録できません。記号（句読点・数式記号等）、\nまたはゐ/ゑ等の例外文字のみ登録可能です。"));
            return;
        }
        QString reading = QInputDialog::getText(this, tr("読みを入力"),
            tr("「%1」の読み").arg(symbol), QLineEdit::Normal, QString(), &ok);
        if (!ok || reading.isEmpty())
            return;
        addSymbolReadingRow(symbol, reading);
    });
    connect(removeSymbolBtn, &QPushButton::clicked, this, [=]() {
        int row = symbolReadingTableWidget->currentRow();
        if (row >= 0)
            symbolReadingTableWidget->removeRow(row);
    });
    showReadingLogCheck = new QCheckBox(tr("読み解析ログをInfoWindowに表示（MeCab分かち書き・DB補正・VoiceVoxカナ）"));
    showReadingLogCheck->setChecked(ProfileManager::instance().settings().other.showReadingLog);
    layout->addWidget(showReadingLogCheck);
    misreadPostProcessingCheck = new QCheckBox(tr("誤読学習用ポスト処理を実行する"));
    misreadPostProcessingCheck->setChecked(
        ProfileManager::instance().settings().other.misreadPostProcessingEnabled);
    misreadPostProcessingCheck->setToolTip(tr(
        "OFFにすると、読み上げ後の重い誤読峻別処理を省略します。\n"
        "MeCab・DB・BERT・VoiceVoxによる通常のリアルタイム読み補正と、手動の誤読レポートは継続します。"));
    layout->addWidget(misreadPostProcessingCheck);
    misreadAutoCollectionCheck = new QCheckBox(tr("登録済み誤読語彙の出現例を自動収集する"));
    misreadAutoCollectionCheck->setChecked(
        ProfileManager::instance().settings().other.misreadAutoCollectionEnabled);
    misreadAutoCollectionCheck->setToolTip(tr(
        "ONにすると、N-best学習DBへ登録済みの語彙が読み上げ中に再出現した際、\n"
        "前後文脈と現在読みを未確認FIFOへ保存します。初期値はOFFです。\n"
        "OFFにしても、すでに溜まっている未確認例は削除されません。"));
    layout->addWidget(misreadAutoCollectionCheck);

//    layout->addWidget(new QLabel(tr("インフォメーションウィンドウの行数制限（0：無制限）")));
//	infoLabel->setAlignment(Qt::AlignHCenter);
	QLabel* infoLabel = new QLabel(tr("インフォメーションウィンドウの行数制限（0：無制限）"));
	infoLabel->setAlignment(Qt::AlignHCenter);
    infoLabel->setToolTip(tr("その分メモリーが必要なので余り大きくしないでください"));
	layout->addWidget(infoLabel);
    infoLinesEdit = new QLineEdit();
	infoLinesEdit->setValidator(new QIntValidator(0, 100000, this));
    layout->addWidget(infoLinesEdit);
//	layout->addWidget(new QLineEdit("1000"));

    QPushButton* tempFolderLabel = new QPushButton(tr("テンポラリフォルダー..."));
    tempFolderLabel->setFlat(true);
    tempFolderLabel->setCursor(Qt::PointingHandCursor);
    tempFolderLabel->setToolTip(tr("音声処理や外部プログラムが使う一時ファイルの保存先です。\nRAMディスクを使用する場合は、そのフォルダーを指定できます。"));

    tempDirEdit = new QLineEdit();
    layout->addWidget(tempFolderLabel);
    layout->addWidget(tempDirEdit);
    connect(tempFolderLabel, &QPushButton::clicked, this, [=]() {
        QString path = QFileDialog::getExistingDirectory(tab, tr("テンポラリフォルダーを選択"), tempDirEdit->text());
        if (!path.isEmpty()) tempDirEdit->setText(path);
    });
	connect(tempDirEdit, &QLineEdit::textChanged, tempDirEdit, [=](const QString& text) {
		tempDirEdit->setToolTip(text);
	});

//    layout->addWidget(new QLabel(tr("editor path")));
//    layout->addWidget(new QLineEdit("notepad++.exe"));
    // --- editor path ---
    QPushButton* editorEditLabel = new QPushButton(tr("エディター設定..."));
    editorEditLabel->setFlat(true);
    editorEditLabel->setCursor(Qt::PointingHandCursor);
    editorEditLabel->setToolTip(tr("クリックして エディター を選択"));

//    systemDicEdit = new QLineEdit(mecab.systemDictionaryFolder);
    editorEdit = new QLineEdit();
    layout->addWidget(editorEditLabel);
    layout->addWidget( editorEdit);
    connect(editorEditLabel, &QPushButton::clicked, this, [=]() {
        QString path = QFileDialog::getOpenFileName(tab, tr("エディターを選択"), editorEdit->text(),
            tr("実行ファイル (*.exe);;すべてのファイル (*)"));
        if (!path.isEmpty()) editorEdit->setText(path);
    });
	connect(editorEdit, &QLineEdit::textChanged, editorEdit, [=](const QString& text) {
		editorEdit->setToolTip(text);
	});
    // --- エディター起動時のタグジャンプコマンド ---
    QLabel* TagjumpLabel = new QLabel(tr("エディター起動時のタグジャンプコマンド"));
    TagjumpLabel->setToolTip(tr("エディター起動オプションを設定"));

//    systemDicEdit = new QLineEdit(mecab.systemDictionaryFolder);
    TagjumpEdit = new QLineEdit();
    layout->addWidget(TagjumpLabel);
    layout->addWidget( TagjumpEdit);
	connect(editorEdit, &QLineEdit::textChanged, editorEdit, [=](const QString& text) {
		editorEdit->setToolTip(text);
	});
    return tab;
}

void SettingsDialog::onTtsSelectionChanged(const QString& selected)
{
    // 一旦すべて非表示にする
    tabWidget->setTabVisible(sapiTabIndex, false);
    tabWidget->setTabVisible(voicevoxTabIndex, false);

    if (selected == "SAPI 5.4") {
        tabWidget->setTabVisible(sapiTabIndex, true);
        tabWidget->setCurrentIndex(sapiTabIndex);
    } else if (selected == "VoiceVox core") {
        tabWidget->setTabVisible(voicevoxTabIndex, true);
        tabWidget->setCurrentIndex(voicevoxTabIndex);
    }
    // "aqtk" は TTS 選択に出てこないので無視
}

void SettingsDialog::accept()
{
    SettingValues& settings = ProfileManager::instance().settings();

    // --- TTS選択 ---
    int selectedTtsValue = ttsSelCombo->currentData().toInt();
    settings.ttsSelector = static_cast<TTSNAME>(selectedTtsValue);

    // --- MeCabパス ---
    settings.mecab.mecabPath = mecabPathEdit->text();
	settings.mecab.systemDictionaryFolder = systemDicEdit->text();
	settings.mecab.userDictionaryPath = userDicFullEdit->text();
	settings.mecab.userDictionaryCsvPath = userDicCsvEdit->text();
	settings.mecab.systemDictionaryBuildFolder = systemDicBuildEdit->text();
	settings.mecab.neologdCsvDir = neologdCsvDirEdit->text();
	settings.oper.novelSaveFolder = novelSaveFolderEdit->text();
	settings.oper.aiVocabularyNovelFolder = aiVocabularyNovelFolderEdit->text().trimmed();
    // --- 辞書パス ---
    settings.koujien.koujienExePath  = kojienExeEdit->text();
    settings.koujien.koujienDataPath = kojienDataEdit->text();
    settings.koujien.jmdictDbPath    = jmdictDbEdit->text();
    settings.koujien.jmdictEnabled   = jmdictEnabledCheck->isChecked();
    settings.koujien.aozoraDbPath    = aozoraDbEdit->text();
    settings.koujien.aozoraEnabled   = aozoraEnabledCheck->isChecked();
    settings.jyuman.jumanExePath     = jumanExeEdit->text();
    settings.jyuman.jumanOptions     = jumanOptionsEdit->text();
    settings.jyuman.jumanEnabled     = jumanEnabledCheck->isChecked();
    settings.morphologyTest.exePath  = morphologyTestExeEdit->text().trimmed();
    settings.morphologyTest.options  = morphologyTestOptionsEdit->text().trimmed();
    settings.morphologyTest.timeoutMs = morphologyTestTimeoutSpin->value();
    settings.morphologyTest.enabled  = morphologyTestEnabledCheck->isChecked();
    // --- other ---
    const QString requestedTempFolder = tempDirEdit->text().trimmed();
    settings.other.tempFolderPath = requestedTempFolder.isEmpty()
        ? QDir::cleanPath(QDir::tempPath() + "/qtMecabon2")
        : QDir::cleanPath(requestedTempFolder);
    QDir().mkpath(settings.other.tempFolderPath);
    settings.other.editorPath = editorEdit->text();
    settings.other.editorTagjumpCommand = TagjumpEdit->text();
	settings.other.selBackColorBlack = BackColorCheck->isChecked();
	settings.other.displayOutputOffThenPause = displayPauseCheck->isChecked();
	settings.other.misreadPostProcessingEnabled = misreadPostProcessingCheck->isChecked();
	settings.other.misreadAutoCollectionEnabled = misreadAutoCollectionCheck->isChecked();
	settings.other.symbolReadingTable.clear();
	for (int i = 0; i < symbolReadingTableWidget->rowCount(); ++i) {
		QTableWidgetItem* symbolItem  = symbolReadingTableWidget->item(i, 0);
		QTableWidgetItem* readingItem = symbolReadingTableWidget->item(i, 1);
		if (!symbolItem || !readingItem)
			continue;
		QString symbol  = symbolItem->text();
		QString reading = readingItem->text();
		if (symbol.isEmpty() || reading.isEmpty())
			continue;
		SymbolReadingEntry entry;
		entry.symbol  = symbol;
		entry.reading = reading;
		settings.other.symbolReadingTable.append(entry);
	}
    if (showReadingLogCheck) settings.other.showReadingLog = showReadingLogCheck->isChecked();
	QString lines = infoLinesEdit->text();
	bool ok = false;
	int value = lines.toInt(&ok);  // toInt(&ok) も可
	if (ok) {
		settings.other.infoWinLines = value;
	}
    // --- voicevox ---
//    settings.vvox.speed = speedDial->value() / 100.0;	// リアルタイム更新に
//    settings.vvox.pitch = pitchDial->value() / 100.0;
//    settings.vvox.volume = volumeDial->value() / 100.0;
//    settings.vvox.intonation = pauseDial->value() / 100.0;
    settings.vvox.speakerId = speakerCombo->currentData().toInt();
    settings.vvox.useGpu = useGpuCheck->isChecked();
    if (vvmPathEdit) settings.vvox.vvmDir = vvmPathEdit->text().trimmed();
    // --- SAPI関連のセーブ処理 ---
    settings.sapi.rate = settings.sapi.rate;  // 値は valueChanged で更新済み（明示書いても可）
    settings.sapi.volume = settings.sapi.volume;

    // UI部品から取得する必要があるもの（例：QLineEdit, QComboBoxなど）
    if (sapiRunPathEdit) {
        settings.sapi.voicevox4sapiRunPath = sapiRunPathEdit->text();
    }

    if (sapiOutputModeCombo) {
        settings.sapi.outputMode = sapiOutputModeCombo->currentIndex();
    }

	if (sapiVoiceCombo)
		settings.sapi.voiceName = sapiVoiceCombo->currentText();

    if (sapiSilentRemainSpin)
        settings.sapi.muonZan = sapiSilentRemainSpin->value();
#if 0
//		llama 設定
    if (llamaExePathEdit) {
        settings.llama.llamaExePath = llamaExePathEdit->text();
    }
    if (llamaModelPathEdit) {
			settings.llama.modelPath = llamaModelPathEdit->text().trimmed();
	}
		QString modelPath = settings.llama.modelPath.trimmed();

		QFileInfo modelInfo(modelPath);
		if (modelInfo.exists() && modelInfo.isFile() && modelPath.endsWith(".gguf", Qt::CaseInsensitive)) {
			settings.llama.modelPath = llamaModelPathEdit->text();
		} else {
			// ファイルが存在しない、またはフォルダ指定 → フォルダ内から .gguf を探す
			QString dirPath;

			if (modelInfo.isDir()) {
				dirPath = modelPath;
			} else {
				// 拡張子無し or 不正なファイル → 親フォルダから探索
				dirPath = modelInfo.absolutePath();
			}

			QDir dir(dirPath);
			QStringList filters;
			filters << "*.gguf";
			QFileInfoList ggufFiles = dir.entryInfoList(filters, QDir::Files | QDir::Readable, QDir::Name);

			if (!ggufFiles.isEmpty()) {
				QString foundModel = ggufFiles.first().absoluteFilePath();
				settings.llama.modelPath = foundModel;
				qDebug() << "[SettingsDialog] modelPath updated to:" << foundModel;
			} else {
				qWarning() << "[SettingsDialog] No .gguf model found in:" << dirPath;
			}
		}
//        settings.llama.modelPath = llamaModelPathEdit->text();
    settings.llama.contextLength = llamaContextSpin->text().toInt();
    settings.llama.predictTokens = llamaPredictSpin->text().toInt();
    settings.llama.temperature = llamaTemperatureEdit->text().toFloat();
	settings.llama.enabled = llamaEnabledCheck->isChecked();
#endif
//    ramDirEdit->setText(settings.other.infoWinLines);
/*
    int infoWinLines = 1000;
    QString ramDiskPath;
    QString editorPath;
    QString editorTagjumpCommand;
	QLineEdit* infoLinesEdit = NULL;
	QLineEdit* ramDirEdit = NULL;
	QLineEdit* editorEdit = NULL;
	QLineEdit* TagjumpEdit = NULL;
    QCheckBox* BackColorCheck = NULL;
    QCheckBox* displayPauseCheck = NULL;
    QCheckBox* symbolSkipCheck = NULL;
*/
    // --- その他のUI項目もここに追加していく ---
    // 例:
    // settings.sapi.volume = sapiVolumeDial->value();

    // --- 定型文 ---
    if (teikeibunEnabledCheck)
        settings.teikeibun.enabled = teikeibunEnabledCheck->isChecked();
    if (teikeibunPhraseList) {
        settings.teikeibun.phrases.clear();
        for (int i = 0; i < teikeibunPhraseList->count(); ++i)
            settings.teikeibun.phrases << teikeibunPhraseList->item(i)->text();
    }
    if (teikeibunBellWavEdit)
        settings.teikeibun.bellWavPath = teikeibunBellWavEdit->text();
    if (teikeibunBellVolumeSpin)
        settings.teikeibun.bellVolume = teikeibunBellVolumeSpin->value();
    if (teikeibunBellFadeInSpin)
        settings.teikeibun.bellFadeInMs = teikeibunBellFadeInSpin->value();
    if (teikeibunPhraseVolumeSpin)
        settings.teikeibun.phraseVolume = teikeibunPhraseVolumeSpin->value();
    if (teikeibunAudioDeviceCombo) {
        // userData に実デバイスID文字列を格納している
        const int idx = teikeibunAudioDeviceCombo->currentIndex();
        settings.teikeibun.audioDevice =
            teikeibunAudioDeviceCombo->itemData(idx).toString();
    }

    // Claude API
    if (claudeApiKeyEdit)      settings.claude.apiKey  = claudeApiKeyEdit->text().trimmed();
    // 未デバッグのため、旧INIを含めClaude APIは無効固定。
    settings.claude.enabled = false;
    if (claudeApiModelEdit) {
        QString m = claudeApiModelEdit->text().trimmed();
        settings.claude.model = m.isEmpty() ? "claude-haiku-4-5-20251001" : m;
    }

    // 設定を保存（オプション：必要に応じて）
    ProfileManager::instance().save();

    // 親クラスのacceptを呼び出してダイアログを閉じる
    QDialog::accept();
}

QWidget* SettingsDialog::createClaudeApiTab()
{
    auto* tab = new QWidget;
    auto* layout = new QFormLayout(tab);
    layout->setContentsMargins(12, 12, 12, 8);
    layout->setSpacing(8);

    claudeApiEnabledCheck = new QCheckBox(tr("Claude API を有効にする（語彙確認ダイアログで読み候補を表示）"));
    claudeApiEnabledCheck->setChecked(false);
    claudeApiEnabledCheck->setEnabled(false);
    claudeApiEnabledCheck->setToolTip(tr("未デバッグのため現在は使用できません"));
    layout->addRow(claudeApiEnabledCheck);

    auto* claudeDebugNote = new QLabel(tr("※ 未デバッグ：Claude API機能は現在使用できません"));
    claudeDebugNote->setWordWrap(true);
    claudeDebugNote->setStyleSheet(QStringLiteral("color:#b06000; font-weight:bold;"));
    layout->addRow(claudeDebugNote);

    claudeApiKeyEdit = new QLineEdit;
    claudeApiKeyEdit->setEchoMode(QLineEdit::Password);
    claudeApiKeyEdit->setPlaceholderText("sk-ant-api03-...");
    // TODO: 誤読自動検出機能（章単位バッチLLM問い合わせ）を実装したら再度有効化する
    claudeApiKeyEdit->setEnabled(false);
    layout->addRow(tr("API キー:"), claudeApiKeyEdit);

    claudeApiModelEdit = new QLineEdit;
    claudeApiModelEdit->setPlaceholderText("claude-haiku-4-5-20251001");
    // TODO: 誤読自動検出機能（章単位バッチLLM問い合わせ）を実装したら再度有効化する
    claudeApiModelEdit->setEnabled(false);
    layout->addRow(tr("モデル:"), claudeApiModelEdit);

    layout->addRow(new QLabel(tr("※ API キーは INI ファイルに平文で保存されます")));
    layout->addRow(new QLabel(tr("※ 漢字を含む語彙を選択したとき Anthropic API に問い合わせます")));

    // --- 課金メーター ---
    auto* costRow = new QHBoxLayout;
    claudeApiCostLabel = new QLabel;
    claudeApiCostLabel->setStyleSheet("font-weight: bold;");
    auto updateCostLabel = [this](double totalUsd) {
        claudeApiCostLabel->setText(tr("累計課金額（推定）: $%1").arg(totalUsd, 0, 'f', 4));
    };
    updateCostLabel(ApiCostTracker::instance().totalUsd());
    connect(&ApiCostTracker::instance(), &ApiCostTracker::totalUpdated, claudeApiCostLabel,
            [updateCostLabel](double totalUsd, double /*lastCallUsd*/) { updateCostLabel(totalUsd); });
    costRow->addWidget(claudeApiCostLabel);
    auto* costResetBtn = new QPushButton(tr("リセット"));
    connect(costResetBtn, &QPushButton::clicked, this, [this]() {
        if (QMessageBox::question(this, tr("確認"), tr("累計課金額をリセットしますか？"))
            == QMessageBox::Yes) {
            ApiCostTracker::instance().resetTotal();
        }
    });
    costRow->addWidget(costResetBtn);
    costRow->addStretch();
    layout->addRow(tr("API使用料:"), costRow);
    layout->addRow(new QLabel(tr("※ トークン数から料金表を用いて概算したものです。実際の請求額と誤差が生じる場合があります")));

    return tab;
}

QWidget* SettingsDialog::createTeikeibunTab()
{
    const auto& s = ProfileManager::instance().settings().teikeibun;

    auto* tab = new QWidget;
    auto* mainLayout = new QVBoxLayout(tab);
    mainLayout->setContentsMargins(8, 8, 8, 8);
    mainLayout->setSpacing(8);

    // 有効チェック
    teikeibunEnabledCheck = new QCheckBox(tr("定型文機能を有効にする（メインウィンドウにボタンを表示）"));
    teikeibunEnabledCheck->setChecked(s.enabled);
    mainLayout->addWidget(teikeibunEnabledCheck);

    // --- 定型文リスト ---
    auto* listGroup = new QGroupBox(tr("定型文リスト"));
    auto* listLayout = new QVBoxLayout(listGroup);

    teikeibunPhraseList = new QListWidget;
    teikeibunPhraseList->addItems(s.phrases);
    teikeibunPhraseList->setMinimumHeight(180);
    listLayout->addWidget(teikeibunPhraseList);

    // 操作ボタン行
    auto* btnRow = new QHBoxLayout;
    auto* addBtn    = new QPushButton(tr("追加"));
    auto* editBtn   = new QPushButton(tr("編集"));
    auto* deleteBtn = new QPushButton(tr("削除"));
    auto* upBtn     = new QPushButton(tr("↑"));
    auto* downBtn   = new QPushButton(tr("↓"));
    btnRow->addWidget(addBtn);
    btnRow->addWidget(editBtn);
    btnRow->addWidget(deleteBtn);
    btnRow->addStretch();
    btnRow->addWidget(upBtn);
    btnRow->addWidget(downBtn);
    listLayout->addLayout(btnRow);

    connect(addBtn, &QPushButton::clicked, this, [this]() {
        bool ok = false;
        QString text = QInputDialog::getText(this, tr("定型文を追加"), tr("フレーズ:"),
                                             QLineEdit::Normal, QString(), &ok);
        if (ok && !text.isEmpty())
            teikeibunPhraseList->addItem(text);
    });
    connect(editBtn, &QPushButton::clicked, this, [this]() {
        auto* item = teikeibunPhraseList->currentItem();
        if (!item) return;
        bool ok = false;
        QString text = QInputDialog::getText(this, tr("定型文を編集"), tr("フレーズ:"),
                                             QLineEdit::Normal, item->text(), &ok);
        if (ok && !text.isEmpty())
            item->setText(text);
    });
    connect(deleteBtn, &QPushButton::clicked, this, [this]() {
        int row = teikeibunPhraseList->currentRow();
        if (row >= 0)
            delete teikeibunPhraseList->takeItem(row);
    });
    connect(upBtn, &QPushButton::clicked, this, [this]() {
        int row = teikeibunPhraseList->currentRow();
        if (row > 0) {
            auto* item = teikeibunPhraseList->takeItem(row);
            teikeibunPhraseList->insertItem(row - 1, item);
            teikeibunPhraseList->setCurrentRow(row - 1);
        }
    });
    connect(downBtn, &QPushButton::clicked, this, [this]() {
        int row = teikeibunPhraseList->currentRow();
        if (row >= 0 && row < teikeibunPhraseList->count() - 1) {
            auto* item = teikeibunPhraseList->takeItem(row);
            teikeibunPhraseList->insertItem(row + 1, item);
            teikeibunPhraseList->setCurrentRow(row + 1);
        }
    });

    mainLayout->addWidget(listGroup);

    // --- 音声設定 ---
    auto* audioGroup = new QGroupBox(tr("音声設定"));
    auto* audioForm  = new QFormLayout(audioGroup);

    // ベルWAVパス
    auto* bellRow   = new QHBoxLayout;
    teikeibunBellWavEdit = new QLineEdit(s.bellWavPath);
    auto* bellBrowse = new QPushButton(tr("参照..."));
    bellRow->addWidget(teikeibunBellWavEdit);
    bellRow->addWidget(bellBrowse);
    audioForm->addRow(tr("ベルWAVファイル"), bellRow);
    connect(bellBrowse, &QPushButton::clicked, this, [this]() {
        QString file = QFileDialog::getOpenFileName(this, tr("ベルWAVファイルを選択"),
                                                    teikeibunBellWavEdit->text(),
                                                    tr("WAVファイル (*.wav);;全ファイル (*.*)"));
        if (!file.isEmpty())
            teikeibunBellWavEdit->setText(file);
    });

    // ベル音量
    teikeibunBellVolumeSpin = new QSpinBox;
    teikeibunBellVolumeSpin->setRange(0, 100);
    teikeibunBellVolumeSpin->setValue(s.bellVolume);
    teikeibunBellVolumeSpin->setSuffix(" %");
    audioForm->addRow(tr("ベル音量"), teikeibunBellVolumeSpin);

    // ベルフェードイン
    teikeibunBellFadeInSpin = new QSpinBox;
    teikeibunBellFadeInSpin->setRange(0, 5000);
    teikeibunBellFadeInSpin->setValue(s.bellFadeInMs);
    teikeibunBellFadeInSpin->setSuffix(" ms");
    audioForm->addRow(tr("ベルフェードイン"), teikeibunBellFadeInSpin);

    // フレーズ音量
    teikeibunPhraseVolumeSpin = new QSpinBox;
    teikeibunPhraseVolumeSpin->setRange(0, 100);
    teikeibunPhraseVolumeSpin->setValue(s.phraseVolume);
    teikeibunPhraseVolumeSpin->setSuffix(" %");
    audioForm->addRow(tr("フレーズ音量"), teikeibunPhraseVolumeSpin);

    // 音声デバイス（コンボボックスで列挙）
    teikeibunAudioDeviceCombo = new QComboBox;
    // 先頭: デフォルトデバイス
    teikeibunAudioDeviceCombo->addItem(tr("（デフォルト）"), QString());
    // システムの出力デバイスを列挙
    const QList<QAudioDevice> devices = QMediaDevices::audioOutputs();
    for (const QAudioDevice& dev : devices) {
        if (dev.mode() != QAudioDevice::Output) continue;  // 出力デバイスのみ
        teikeibunAudioDeviceCombo->addItem(dev.description(), QString::fromLatin1(dev.id()));
    }
    // 保存済み値を選択（空ならデフォルト=0）
    if (s.audioDevice.isEmpty()) {
        teikeibunAudioDeviceCombo->setCurrentIndex(0);
    } else {
        int found = -1;
        for (int i = 1; i < teikeibunAudioDeviceCombo->count(); ++i) {
            if (teikeibunAudioDeviceCombo->itemData(i).toString() == s.audioDevice) {
                found = i;
                break;
            }
        }
        teikeibunAudioDeviceCombo->setCurrentIndex(found >= 0 ? found : 0);
    }
    audioForm->addRow(tr("音声デバイス"), teikeibunAudioDeviceCombo);

    mainLayout->addWidget(audioGroup);
    mainLayout->addStretch();

    return tab;
}
