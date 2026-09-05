
// WakatiCorrectionWidget.cpp - 実装ファイル

#if 1

#include "WakatiCorrectionWidget.h"
#include "VocabularyDB.h"
#include "analysisthread.h"
#include "ForceConfirmManager.h"

#include <QSet>
#include <QDebug>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QToolButton>
#include <QMessageBox>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QFileInfo>
#include <QProcess>
#include <functional>
#include "profilemanager.h"
#include "ClaudeReadingClient.h"
#include "MecabDllWrapper.h"
#include <QFile>
#include <QTextStream>
#include <QStringConverter>
#include <QDate>
#include <QGuiApplication>
#include <QClipboard>
// miniz.c は CMakeLists.txt でコンパイル済み。宣言のみ取得する
#define MINIZ_HEADER_FILE_ONLY
extern "C" {
#include "miniz.c"
}
#undef MINIZ_HEADER_FILE_ONLY

// InfoWindow.cpp で定義されているフリー関数（seed CSV辞書検索）
QStringList searchCsvDictionaries(const QString& word, std::function<void(const QString&)> log = {});

#include "InfoWindow.h"

#include "Jumanpp.h"
#include <QtConcurrent/QtConcurrent>

WakatiCorrectionWidget::WakatiCorrectionWidget(QWidget* parent)
    : QWidget(parent),
      vocabDb_(ProfileManager::vocabDbPath()),
      jmdictDb_(ProfileManager::instance().settings().koujien.jmdictDbPath),
      aozoraDb_(ProfileManager::instance().settings().koujien.aozoraDbPath),
      confirmDb_(ProfileManager::confirmDbPath()) {
    setupUi();
    confirmDb_.createTables();
    if (!vocabDb_.createTable())
        qWarning() << "[VocabularyDb] createTable failed:" << ProfileManager::vocabDbPath();

    // リスト選択シグナル接続（クリックとキーボードナビの両方に対応）
    connect(wordListView_, &QListView::clicked,
            this, &WakatiCorrectionWidget::onWordSelected);
    connect(wordListView_->selectionModel(), &QItemSelectionModel::currentChanged,
            this, &WakatiCorrectionWidget::onWordSelected);

    // 5秒ごとに DB をポーリングしてリスト更新
    refreshTimer_ = new QTimer(this);
    connect(refreshTimer_, &QTimer::timeout, this, [this]() {
        refreshWordList();
        if (tabWidget_ && tabWidget_->currentIndex() == 1)
            refreshConfirmedList();  // 確定済みタブが表示中のときだけ更新
    });
    refreshTimer_->start(5000);
    refreshWordList();      // 初回即時
    refreshConfirmedList(); // Tab1 初回ロード

    // Claude API クライアント初期化
    claudeClient_ = new ClaudeReadingClient(this);
    connect(claudeClient_, &ClaudeReadingClient::readingReady,
            this, &WakatiCorrectionWidget::onClaudeReadingReady);
    connect(claudeClient_, &ClaudeReadingClient::errorOccurred,
            this, [](const QString& err) {
                qWarning() << "[Claude]" << err;
            });
}

void WakatiCorrectionWidget::setupUi() {
    setWindowTitle("未知語・誤読確認ダイヤログ");

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(4, 4, 4, 4);

    // ★ タブウィジェット
    tabWidget_ = new QTabWidget(this);
    mainLayout->addWidget(tabWidget_);

    // ─── Tab0: 未確定 ─────────────────────────────────────────────
    auto* tab0 = new QWidget;
    auto* tab0Layout = new QHBoxLayout(tab0);
    tab0Layout->setContentsMargins(2, 2, 2, 2);
    auto* splitter = new QSplitter(tab0);
    splitter->setOrientation(Qt::Horizontal);
    tab0Layout->addWidget(splitter);
    tabWidget_->addTab(tab0, "未確定");

    // 左：検索ボックス + 語彙一覧
    auto* leftWidget = new QWidget;
    auto* leftLayout = new QVBoxLayout(leftWidget);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(2);

    wordSearchEdit_ = new QLineEdit;
    wordSearchEdit_->setPlaceholderText("検索...");
    wordSearchEdit_->setClearButtonEnabled(true);
    leftLayout->addWidget(wordSearchEdit_);

    wordListView_ = new QListView;
    wordListModel_ = new QStandardItemModel(this);
    wordListProxy_ = new QSortFilterProxyModel(this);
    wordListProxy_->setSourceModel(wordListModel_);
    wordListProxy_->setFilterCaseSensitivity(Qt::CaseInsensitive);
    wordListProxy_->setFilterKeyColumn(0);
    wordListProxy_->setSortCaseSensitivity(Qt::CaseInsensitive);
    wordListView_->setModel(wordListProxy_);
    wordListView_->setContextMenuPolicy(Qt::CustomContextMenu);
    wordListView_->installEventFilter(this);  // Left/Right でトークンナビ
    connect(wordListView_, &QListView::customContextMenuRequested,
            this, &WakatiCorrectionWidget::onVocabContextMenu);
    connect(wordSearchEdit_, &QLineEdit::textChanged, this, [this](const QString& text) {
        wordListProxy_->setFilterFixedString(text);
    });
    leftLayout->addWidget(wordListView_);
    splitter->addWidget(leftWidget);

    // 右側全体
    auto* rightWidget = new QWidget;
    auto* rightLayout = new QVBoxLayout(rightWidget);
    splitter->addWidget(rightWidget);

    // スプリッター初期比率: 左150 / 右550
    splitter->setSizes({150, 550});

    // ─── Tab1: 確定済み ───────────────────────────────────────────
    auto* tab1 = new QWidget;
    setupConfirmedTab(tab1);
    tabWidget_->addTab(tab1, "確定済み");

    // 【誤読候補】/【未知語】バッジ + ファイル名:行番号ジャンプボタン
    auto* badgeRow = new QHBoxLayout;
    sourceLabel_ = new QLabel;
    sourceLabel_->setAlignment(Qt::AlignLeft);
    QFont badgeFont = sourceLabel_->font();
    badgeFont.setBold(true);
    sourceLabel_->setFont(badgeFont);
    badgeRow->addWidget(sourceLabel_);

    locationButton_ = new QPushButton;
    locationButton_->setFlat(true);
    locationButton_->setStyleSheet(
        "color: #0055cc; text-decoration: underline; font-size: 9pt; padding: 0 4px;");
    locationButton_->setCursor(Qt::PointingHandCursor);
    locationButton_->setVisible(false);
    connect(locationButton_, &QPushButton::clicked, this, [this]() {
        int lineNum = currentWord_.idoriginalSentence;
        if (lineNum <= 0) return;
        emit requestScrollToLine(lineNum);
        // 外部エディタへの tagジャンプ
        // currentFilePath_ が未設定なら ProfileManager のグローバル値を使う
        const QString filePath = !currentFilePath_.isEmpty()
            ? currentFilePath_
            : ProfileManager::instance().GetCurrentFilePath();
        if (filePath.isEmpty()) return;
        const auto& sv = ProfileManager::instance().settings();
        const QString editorPath  = sv.other.editorPath;
        const QString cmdTemplate = sv.other.editorTagjumpCommand;
        if (editorPath.isEmpty() || cmdTemplate.isEmpty()) return;
        QString cmd = cmdTemplate;
        cmd.replace("%l", QString::number(lineNum + 1));
        cmd.replace("%f", QString("\"%1\"").arg(filePath));  // スペース対策で引用符
        QStringList args = QProcess::splitCommand(cmd);
        qDebug() << "[TagJump]" << editorPath << args;
        QProcess::startDetached(editorPath, args);
    });
    badgeRow->addWidget(locationButton_);
    badgeRow->addStretch();
    rightLayout->addLayout(badgeRow);

    originalText_ = new QTextBrowser;
    originalText_->installEventFilter(this);  // 左右キー/ホイールをトークンナビに使う
    // リスト選択中も Left/Right でトークンナビできるよう同じフィルターを登録
    // （↑↓はリスト本来のナビに任せるので Right/Left のみ横取り）
    rightLayout->addWidget(originalText_);

    // 各辞書行: ラベル(固定幅) + FlowLayout入りウィジェット（折り返し対応）
    auto makeReadingRow = [&](QLabel*& label, const QString& labelText,
                               QWidget*& content, FlowLayout*& layout) {
        auto* row = new QHBoxLayout;
        label = new QLabel(labelText);
        label->setFixedWidth(58);
        label->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        row->addWidget(label);
        content = new QWidget;
        layout  = new FlowLayout(content, 0, 4, 2);
        content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        row->addWidget(content);
        rightLayout->addLayout(row);
    };

    makeReadingRow(mecabLabel_,    "MeCab:",    mecabAreaContent_,    mecabLayout_);
    makeReadingRow(voicevoxLabel_, "VoiceVox:", voicevoxAreaContent_, voicevoxLayout_);
    makeReadingRow(jumanLabel_,    "Juman++:",  jumanAreaContent_,    jumanLayout_);
    makeReadingRow(kojienLabel_,   "広辞苑:",   kojienAreaContent_,   kojienLayout_);
    makeReadingRow(jmdictLabel_,   "JMdict:",   jmdictAreaContent_,   jmdictLayout_);
    makeReadingRow(aozoraLabel_,   "青空:",     aozoraAreaContent_,   aozoraLayout_);
    // Claude 行: ラベルをクリックボタンにして、押したときだけ問い合わせ
    {
        auto* claudeRow = new QHBoxLayout;
        claudeLabel_ = new QPushButton("Claude:");
        claudeLabel_->setFixedWidth(58);
        claudeLabel_->setFlat(true);
        claudeLabel_->setCursor(Qt::PointingHandCursor);
        claudeLabel_->setStyleSheet("text-align: left; padding: 0 2px;");
        claudeLabel_->setToolTip("クリックして Claude API に読みを問い合わせる");
        claudeRow->addWidget(claudeLabel_);
        claudeAreaContent_ = new QWidget;
        claudeLayout_ = new FlowLayout(claudeAreaContent_, 0, 4, 2);
        claudeAreaContent_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        claudeRow->addWidget(claudeAreaContent_);
        rightLayout->addLayout(claudeRow);
    }
    claudeLabel_->setVisible(false);
    claudeAreaContent_->setVisible(false);

    connect(claudeLabel_, &QPushButton::clicked, this, [this]() {
        const auto& cs = ProfileManager::instance().settings().claude;
        if (!cs.enabled || cs.apiKey.isEmpty() || currentDisplaySurface_.isEmpty()) return;
        QString ctx = currentExample_.split(u' ', Qt::SkipEmptyParts).join("");
        if (ctx.isEmpty()) ctx = currentDisplaySurface_;
        claudeLabel_->setEnabled(false);
        claudeLabel_->setText("Claude…");
        claudeClient_->queryReading(currentDisplaySurface_, ctx, cs.apiKey, cs.model);
    });

    correctedEdit_ = new QLineEdit;
    rightLayout->addWidget(correctedEdit_);

    commentEdit_ = new QLineEdit;
    commentEdit_->setPlaceholderText("コメント（任意・例: 前置語彙が漢字なら等） 確定時にクリップボードへコピーされます");
    rightLayout->addWidget(commentEdit_);

    auto* buttonRow = new QHBoxLayout;
    updateButton_ = new QPushButton("✔ 確定");
    skipButton_ = new QPushButton("🔄 保留");
    ignoreButton_ = new QPushButton("❌ 無視");

    connect(updateButton_, &QPushButton::clicked, this, &WakatiCorrectionWidget::onUpdateClicked);
    connect(skipButton_, &QPushButton::clicked, this, &WakatiCorrectionWidget::onSkipClicked);
    connect(ignoreButton_, &QPushButton::clicked, this, &WakatiCorrectionWidget::onIgnoreClicked);

    buttonRow->addWidget(updateButton_);
    buttonRow->addWidget(skipButton_);
    buttonRow->addWidget(ignoreButton_);
    rightLayout->addLayout(buttonRow);
}

// ─── Tab1: 確定済み実装 ──────────────────────────────────────────

void WakatiCorrectionWidget::setupConfirmedTab(QWidget* tab)
{
    auto* layout = new QHBoxLayout(tab);
    layout->setContentsMargins(2, 2, 2, 2);

    auto* splitter = new QSplitter(tab);
    splitter->setOrientation(Qt::Horizontal);
    layout->addWidget(splitter);

    // 左: 検索ボックス + 確定済み語彙一覧
    auto* confirmedLeftWidget = new QWidget;
    auto* confirmedLeftLayout = new QVBoxLayout(confirmedLeftWidget);
    confirmedLeftLayout->setContentsMargins(0, 0, 0, 0);
    confirmedLeftLayout->setSpacing(2);

    confirmedSearchEdit_ = new QLineEdit;
    confirmedSearchEdit_->setPlaceholderText("検索...");
    confirmedSearchEdit_->setClearButtonEnabled(true);
    confirmedLeftLayout->addWidget(confirmedSearchEdit_);

    confirmedListView_  = new QListView;
    confirmedListModel_ = new QStandardItemModel(this);
    confirmedListProxy_ = new QSortFilterProxyModel(this);
    confirmedListProxy_->setSourceModel(confirmedListModel_);
    confirmedListProxy_->setFilterCaseSensitivity(Qt::CaseInsensitive);
    confirmedListProxy_->setFilterKeyColumn(0);
    confirmedListView_->setModel(confirmedListProxy_);
    connect(confirmedListView_, &QListView::clicked,
            this, &WakatiCorrectionWidget::onConfirmedWordSelected);
    connect(confirmedSearchEdit_, &QLineEdit::textChanged, this, [this](const QString& text) {
        confirmedListProxy_->setFilterFixedString(text);
    });
    confirmedLeftLayout->addWidget(confirmedListView_);
    splitter->addWidget(confirmedLeftWidget);

    // 右: 編集パネル
    auto* rightWidget = new QWidget;
    auto* rightLayout = new QVBoxLayout(rightWidget);
    splitter->addWidget(rightWidget);
    splitter->setSizes({180, 400});

    confirmedSurfaceLabel_ = new QLabel("（語彙を選択してください）");
    confirmedSurfaceLabel_->setAlignment(Qt::AlignLeft);
    QFont f = confirmedSurfaceLabel_->font();
    f.setBold(true);
    f.setPointSize(f.pointSize() + 2);
    confirmedSurfaceLabel_->setFont(f);
    rightLayout->addWidget(confirmedSurfaceLabel_);

    rightLayout->addWidget(new QLabel("読み（カタカナ）:"));
    confirmedReadingEdit_ = new QLineEdit;
    rightLayout->addWidget(confirmedReadingEdit_);

    confirmedUpdateButton_ = new QPushButton("✔ 更新");
    connect(confirmedUpdateButton_, &QPushButton::clicked,
            this, &WakatiCorrectionWidget::onConfirmedUpdateClicked);
    rightLayout->addWidget(confirmedUpdateButton_);

    confirmedRevertButton_ = new QPushButton("↩ 未確定に戻す");
    confirmedRevertButton_->setStyleSheet("color: #993300;");
    connect(confirmedRevertButton_, &QPushButton::clicked,
            this, &WakatiCorrectionWidget::onConfirmedRevertClicked);
    rightLayout->addWidget(confirmedRevertButton_);
    rightLayout->addStretch();
}

void WakatiCorrectionWidget::refreshConfirmedList()
{
    if (!confirmedListModel_) return;
    int selectedRow = confirmedListView_->currentIndex().row();

    // confirmDb_ の確定済み（status=1）エントリを表示する
    // vocabDb_.getAll() は TTS エンジン全体の語彙を返すため、ここでは使わない
    QVector<UnconfirmedWord> confirmed = confirmDb_.getConfirmedWords();
    confirmedListModel_->clear();
    for (const UnconfirmedWord& w : confirmed) {
        QString label = w.originalWord + "  [" + w.correctedReading + "]";
        QStandardItem* item = new QStandardItem(label);
        item->setData(w.id,              Qt::UserRole);
        item->setData(w.originalWord,    Qt::UserRole + 1);
        item->setData(w.correctedReading, Qt::UserRole + 2);
        confirmedListModel_->appendRow(item);
    }
    // 行を復元
    if (selectedRow >= 0 && selectedRow < confirmedListProxy_->rowCount())
        confirmedListView_->setCurrentIndex(confirmedListProxy_->index(selectedRow, 0));

    tabWidget_->setTabText(1, tr("確認済み (%1)").arg(confirmedListModel_->rowCount()));
}

void WakatiCorrectionWidget::onConfirmedWordSelected(const QModelIndex& index)
{
    if (!index.isValid()) return;
    QModelIndex srcIndex = confirmedListProxy_ ? confirmedListProxy_->mapToSource(index) : index;
    QStandardItem* item = confirmedListModel_->itemFromIndex(srcIndex);
    if (!item) return;

    // UserRole=id, +1=originalWord, +2=correctedReading（refreshConfirmedList と対応）
    confirmedCurrentId_        = item->data(Qt::UserRole).toInt();
    confirmedCurrent_.surface  = item->data(Qt::UserRole + 1).toString();
    confirmedCurrent_.reading  = item->data(Qt::UserRole + 2).toString();
    confirmedCurrent_.okurigana = QString();
    confirmedCurrent_.pos      = QString();
    confirmedCurrent_.prev_pos = QString();
    confirmedCurrent_.next_pos = QString();

    confirmedSurfaceLabel_->setText(confirmedCurrent_.surface);
    confirmedReadingEdit_->setText(confirmedCurrent_.reading);
}

void WakatiCorrectionWidget::onConfirmedUpdateClicked()
{
    if (confirmedCurrent_.surface.isEmpty()) return;
    const QString newReading = confirmedReadingEdit_->text().trimmed();
    if (newReading.isEmpty()) return;

    confirmedCurrent_.reading = newReading;
    if (!vocabDb_.insertOrReplace(confirmedCurrent_))
        qWarning() << "[確定済み更新失敗]" << confirmedCurrent_.surface;
    else
        qDebug() << "[確定済み更新]" << confirmedCurrent_.surface << "->" << newReading;
    refreshConfirmedList();
}

void WakatiCorrectionWidget::onConfirmedRevertClicked()
{
    if (confirmedCurrentId_ < 0 || confirmedCurrent_.surface.isEmpty()) return;

    // status を 0（未確定）に戻し、correctedReading をクリアして未確定リストに復帰させる
    confirmDb_.updateStatus(confirmedCurrentId_, 0);
    confirmDb_.clearCorrectedReading(confirmedCurrentId_);

    confirmedCurrentId_ = -1;
    confirmedCurrent_ = Vocabulary{};
    confirmedSurfaceLabel_->setText("（語彙を選択してください）");
    confirmedReadingEdit_->clear();

    refreshConfirmedList();
    refreshWordList();
}

// ────────────────────────────────────────────────────────────────

// corpus ファイルを corpus.YYYYMMDD.zip（日次1回）に zip 圧縮バックアップする
static void backupCorpusFile(const QString& corpusFilePath)
{
    if (!QFile::exists(corpusFilePath)) return;
    const QString dateStr = QDate::currentDate().toString("yyyyMMdd");
    const QString zipPath = QString("%1.%2.zip").arg(corpusFilePath, dateStr);
    if (QFile::exists(zipPath)) return;  // 今日分は作成済み

    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));
    if (!mz_zip_writer_init_file(&zip, zipPath.toLocal8Bit().constData(), 0)) {
        qWarning() << "[Corpus] zip init failed:" << zipPath;
        return;
    }
    // zip 内エントリ名は "corpus"（パスなし）
    if (!mz_zip_writer_add_file(&zip, "corpus",
                                 corpusFilePath.toLocal8Bit().constData(),
                                 nullptr, 0, MZ_BEST_SPEED)) {
        qWarning() << "[Corpus] zip add failed:" << corpusFilePath;
        mz_zip_writer_end(&zip);
        QFile::remove(zipPath);
        return;
    }
    mz_zip_writer_finalize_archive(&zip);
    mz_zip_writer_end(&zip);
    qDebug() << "[Corpus] zip backup:" << zipPath;
}

// 確認した語彙の前後にトークンがある場合のみコーパスに追記する
// 追記前に corpus をバックアップする
// MeCab を再解析し、対象語彙の読み(field[7])と発音(field[8])を確定読みで置き換える
// N-best 分かち書き候補を取得する（ワーカースレッドで実行）
QVector<WakatiCorrectionWidget::NBestCandidate> runNBestAnalysis(const QString& rawText, int N)
{
    QVector<WakatiCorrectionWidget::NBestCandidate> result;
    auto& wrapper = MecabDllWrapper::instance();
    if (!wrapper.load("libmecab64.dll")) return result;
    mecab_model_t* model = wrapper.getSharedModel();
    if (!model) return result;
    mecab_t* tagger = wrapper.createTagger(model);
    mecab_lattice_t* lattice = wrapper.createLattice(model);
    if (!tagger || !lattice) {
        if (lattice) wrapper.destroyLattice(lattice);
        if (tagger) wrapper.destroyTagger(tagger);
        return result;
    }

    QByteArray utf8 = rawText.toUtf8();
    wrapper.setSentence(lattice, utf8.constData());
    wrapper.latticeSetRequestType(lattice, MECAB_NBEST);
    wrapper.parseLattice(tagger, lattice);

    for (int n = 0; n < N; ++n) {
        WakatiCorrectionWidget::NBestCandidate cand;
        // MeCabのN-best探索ではEOSノードのcost(node->cost)はA*探索用のalpha値の使い回しで、
        // 2位以降の候補では正しく再計算されない既知の仕様（TODO扱い）。
        // そのため各ノードのwcost + transition_cost(接続コスト)を手動で積算してトータルコストを求める。
        long totalCost = 0;
        unsigned short prevRcAttr = 0;
        bool hasPrev = false;
        const mecab_node_t* node = wrapper.getBosNode(lattice);
        for (; node; node = node->next) {
            if (node->stat == MECAB_EOS_NODE) continue;
            if (node->stat == MECAB_BOS_NODE) { prevRcAttr = node->rcAttr; hasPrev = true; continue; }
            if (hasPrev) {
                totalCost += wrapper.transitionCost(model, prevRcAttr, node->lcAttr);
            }
            totalCost += node->wcost;
            prevRcAttr = node->rcAttr;
            hasPrev = true;
            cand.surfaces << QString::fromUtf8(node->surface, node->length);
            cand.features << QString::fromUtf8(node->feature);
            cand.unknownFlags << (node->stat == MECAB_UNK_NODE);
            cand.posids << static_cast<int>(node->posid);
        }
        cand.cost = totalCost;
        if (!cand.surfaces.isEmpty()) {
            cand.display = cand.surfaces.join("/");
            result.append(cand);
        }
        if (!wrapper.latticeNext(lattice)) break;
    }

    wrapper.destroyLattice(lattice);
    wrapper.destroyTagger(tagger);
    return result;
}

// N-best 選択候補からコーパスを直接追記（MeCab再解析不要）
static bool appendNBestCandidateToCorpus(
    const WakatiCorrectionWidget::NBestCandidate& cand,
    const QString& targetSurface,
    const QString& confirmedReading,
    const QString& corpusFilePath)
{
    // 対象語彙が前後2トークン以上あるか確認
    bool hasContext = false;
    int targetIdx = -1;
    for (int i = 0; i < cand.surfaces.size(); ++i) {
        if (cand.surfaces[i] == targetSurface && i >= 2 && i + 2 < cand.surfaces.size()) {
            hasContext = true;
            targetIdx = i;
            break;
        }
    }
    if (!hasContext) {
        qDebug() << "[Corpus/NBest] skipped (no context):" << targetSurface;
        return false;
    }

    // feature の読み・発音フィールドを確定読みで置き換え
    QStringList features = cand.features;
    QStringList fields = features[targetIdx].split(u',');
    if (fields.size() > 8 && !confirmedReading.isEmpty()) {
        fields[7] = confirmedReading;
        fields[8] = confirmedReading;
        features[targetIdx] = fields.join(u',');
    }

    backupCorpusFile(corpusFilePath);
    QFile file(corpusFilePath);
    if (!file.open(QIODevice::Append | QIODevice::Text)) return false;
    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    for (int i = 0; i < cand.surfaces.size(); ++i)
        out << cand.surfaces[i] << '\t' << features[i] << '\n';
    out << "EOS\n";
    qDebug() << "[Corpus/NBest] appended:" << targetSurface << "->" << confirmedReading
             << "candidate:" << cand.display;
    return true;
}

static bool appendToCorpusIfContextSufficient(
    const QString& rawText,
    const QString& targetSurface,
    const QString& confirmedReading,   // 確定読み（カタカナ）
    const QString& corpusFilePath)
{
    auto& wrapper = MecabDllWrapper::instance();
    if (!wrapper.load("libmecab64.dll")) return false;
    mecab_model_t* model = wrapper.getSharedModel();
    if (!model) return false;
    mecab_t* tagger = wrapper.createTagger(model);
    mecab_lattice_t* lattice = wrapper.createLattice(model);
    if (!tagger || !lattice) {
        if (lattice) wrapper.destroyLattice(lattice);
        if (tagger) wrapper.destroyTagger(tagger);
        return false;
    }

    QByteArray utf8 = rawText.toUtf8();
    wrapper.setSentence(lattice, utf8.constData());
    wrapper.parseLattice(tagger, lattice);

    struct Token { QString surface; QString feature; };
    QVector<Token> tokens;
    const mecab_node_t* node = wrapper.getBosNode(lattice);
    for (; node; node = node->next) {
        if (node->stat == MECAB_BOS_NODE || node->stat == MECAB_EOS_NODE) continue;
        Token t;
        t.surface = QString::fromUtf8(node->surface, node->length);
        t.feature = QString::fromUtf8(node->feature);
        tokens.append(t);
    }
    wrapper.destroyLattice(lattice);
    wrapper.destroyTagger(tagger);

    // 対象語彙が前後にトークンを持つか確認
    bool hasContext = false;
    for (int i = 0; i < tokens.size(); ++i) {
        if (tokens[i].surface == targetSurface && i >= 2 && i + 2 < tokens.size()) {
            hasContext = true;
            // 対象トークンの feature の読み(field[7])と発音(field[8])を確定読みで置き換え
            QStringList fields = tokens[i].feature.split(u',');
            if (fields.size() > 8 && !confirmedReading.isEmpty()) {
                fields[7] = confirmedReading;
                fields[8] = confirmedReading;  // 発音も同じにする（長音変換は省略）
                tokens[i].feature = fields.join(u',');
            }
        }
    }
    if (!hasContext) {
        qDebug() << "[Corpus] skipped (no context):" << targetSurface;
        return false;
    }

    // 追記前にバックアップ
    backupCorpusFile(corpusFilePath);

    QFile file(corpusFilePath);
    if (!file.open(QIODevice::Append | QIODevice::Text)) return false;
    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    for (const Token& t : tokens)
        out << t.surface << '\t' << t.feature << '\n';
    out << "EOS\n";
    qDebug() << "[Corpus] appended:" << targetSurface << "->" << confirmedReading << "in:" << rawText;
    return true;
}

void WakatiCorrectionWidget::onUpdateClicked() {
    const QString corrected = correctedEdit_->text().trimmed();
    if (corrected.isEmpty()) {
        QMessageBox::warning(this, "警告", "修正読みが空です。入力してください。");
        return;
    }

    // AIレビュー用: 読みログと同じ書式でクリップボードにコピー（DB登録とは独立、貼り付けて渡す運用）
    // ★ infoウィンドウのログは maximumBlockCount（既定1000行）で古いブロックが消えるため、
    // 確認ウィジェットを開いた時点で対象語彙のログが残っている保証がない（再生からの経過行数次第）。
    // そのためログには依存せず、パネル表示と同じ「その場で解析し直した」結果
    // （populateReadings に渡された直近の各ソース候補＝lastMecabList_等）を報告に使う。
    {
        const QString rawText = currentExample_.split(u' ', Qt::SkipEmptyParts).join("");
        const QString header = QStringLiteral("【読み】") + (rawText.isEmpty() ? currentWord_.originalWord : rawText);

        QString clip = header + "\n";
        // lastReadingsSurface_ が対象語彙と一致する場合のみ使用（万一ズレていたら空リスト＝欄省略）
        const bool freshMatch = (lastReadingsSurface_ == currentWord_.originalWord);
        const QStringList& mecabL    = freshMatch ? lastMecabList_    : QStringList{};
        const QStringList& jumanL    = freshMatch ? lastJumanList_    : QStringList{};
        const QStringList& vvoxL     = freshMatch ? lastVoicevoxList_ : QStringList{};
        const QStringList& kojienL   = freshMatch ? lastKojienList_   : QStringList{};
        const QStringList& jmdictL   = freshMatch ? lastJmdictList_   : QStringList{};
        const QStringList& aozoraL   = freshMatch ? lastAozoraList_   : QStringList{};

        if (!mecabL.isEmpty())
            clip += QString("  MeCab:    %1\n").arg(mecabL.join('/'));
        else if (!currentWord_.mecabReading.isEmpty())
            clip += QString("  MeCab:    %1\n").arg(currentWord_.mecabReading);
        if (!jumanL.isEmpty())
            clip += QString("  Juman++:  %1\n").arg(jumanL.join('/'));
        else if (!currentWord_.jyumanReading.isEmpty())
            clip += QString("  Juman++:  %1\n").arg(currentWord_.jyumanReading);
        if (!vvoxL.isEmpty())
            clip += QString("  VoiceVox: %1\n").arg(vvoxL.join('/'));
        else if (!currentWord_.voicevoxReading.isEmpty())
            clip += QString("  VoiceVox: %1\n").arg(currentWord_.voicevoxReading);
        if (!kojienL.isEmpty())
            clip += QString("  広辞苑:   %1\n").arg(kojienL.join('/'));
        if (!jmdictL.isEmpty())
            clip += QString("  JMdict:   %1\n").arg(jmdictL.join('/'));
        if (!aozoraL.isEmpty())
            clip += QString("  青空文庫: %1\n").arg(aozoraL.join('/'));

        clip += QString("対象語彙: %1 → %2\n").arg(currentWord_.originalWord, corrected);
        const QString comment = commentEdit_ ? commentEdit_->text().trimmed() : QString();
        if (!comment.isEmpty())
            clip += QString("コメント: %1\n").arg(comment);
        QGuiApplication::clipboard()->setText(clip);
    }

    // トークンナビが有効な場合は選択中出現箇所を対象にする
    if (currentOccurrenceIndex_ >= 0 && currentOccurrenceIndex_ < occurrenceIndices_.size()) {
        int tokIdx = occurrenceIndices_[currentOccurrenceIndex_];
        const TokenInfo& tok = tokens_[tokIdx];
        // ★ VocabularyDb への直接書き込みは廃止（スコアリングが弱く誤爆リスクがあるため）。
        // 正しい修正方法（ContextReadingDb/辞書CSV/コーパス）の判断はクリップボードコピー経由でAIに委ねる。
        qDebug() << "確定(出現" << (currentOccurrenceIndex_ + 1) << "/"
                 << occurrenceIndices_.size() << "):" << tok.surface << "→" << corrected;
        // 次の出現箇所へ自動移動
        if (currentOccurrenceIndex_ + 1 < occurrenceIndices_.size()) {
            navigateToken(+1);
        } else {
            // 全出現箇所確定 → DB更新 + リスト更新
            confirmDb_.updateCorrectedReading(currentWord_.id, corrected);
            ForceConfirmManager::instance().incrementCount(tok.surface, corrected);
            // コーパス追記（N-best選択済みなら選択候補を使用、未選択はMeCab再解析）
            {
                const QString seedDir = ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder + "/seed";
                const QString corpusPath = ProfileManager::myCorpusPath(seedDir);
                if (selectedNBestIndex_ >= 0 && selectedNBestIndex_ < nbestCandidates_.size()) {
                    appendNBestCandidateToCorpus(nbestCandidates_[selectedNBestIndex_], tok.surface, corrected, corpusPath);
                } else {
                    const QString rawText = currentExample_.split(u' ', Qt::SkipEmptyParts).join("");
                    if (!rawText.isEmpty())
                        appendToCorpusIfContextSufficient(rawText, tok.surface, corrected, corpusPath);
                }
            }
            refreshWordList();
        }
    } else {
        // 旧モード（文章単位）
        // ★ VocabularyDb への直接書き込みは廃止（スコアリングが弱く誤爆リスクがあるため）。
        // 正しい修正方法（ContextReadingDb/辞書CSV/コーパス）の判断はクリップボードコピー経由でAIに委ねる。
        currentWord_.correctedReading = corrected;
        confirmDb_.updateCorrectedReading(currentWord_.id, corrected);
        ForceConfirmManager::instance().incrementCount(currentWord_.originalWord, corrected);
        qDebug() << "確定: " << currentWord_.originalWord << "→" << corrected;
        // コーパス追記（N-best選択済みなら選択候補を使用、未選択はMeCab再解析）
        {
            const QString seedDir = ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder + "/seed";
            const QString corpusPath = ProfileManager::myCorpusPath(seedDir);
            if (selectedNBestIndex_ >= 0 && selectedNBestIndex_ < nbestCandidates_.size()) {
                appendNBestCandidateToCorpus(nbestCandidates_[selectedNBestIndex_], currentWord_.originalWord, corrected, corpusPath);
            } else {
                const QString rawText = currentExample_.split(u' ', Qt::SkipEmptyParts).join("");
                if (!rawText.isEmpty())
                    appendToCorpusIfContextSufficient(rawText, currentWord_.originalWord, corrected, corpusPath);
            }
        }
        refreshWordList();
    }
}

void WakatiCorrectionWidget::onSkipClicked() {
    qDebug() << "保留: " << currentWord_.originalWord;
    // TODO: 次の語彙に進む処理
}

void WakatiCorrectionWidget::onIgnoreClicked() {
    qDebug() << "無視: " << currentWord_.originalWord;
    confirmDb_.updateStatus(currentWord_.id, 2);  // 2 = 無視
    refreshWordList();
}



QToolButton* WakatiCorrectionWidget::createReadingButton(const QString& label, const QString& tooltip) {
    // ひらがな→カタカナ変換（広辞苑・JMdict はひらがなで返す）
    QString kana = label;
    for (QChar& ch : kana) {
        ushort u = ch.unicode();
        if (u >= 0x3041 && u <= 0x3096)
            ch = QChar(u + 0x60);
    }
    QToolButton* btn = new QToolButton;
    btn->setText(kana);
    if (!tooltip.isEmpty()) {
        // 各行120文字でカット、最大5行
        QStringList tipLines = tooltip.split('\n');
        for (QString& l : tipLines)
            if (l.length() > 120) l = l.left(117) + "…";
        if (tipLines.size() > 5) {
            tipLines = tipLines.mid(0, 5);
            tipLines << "…";
        }
        btn->setToolTip(tipLines.join('\n'));
        btn->setToolTipDuration(10000);
    }
    connect(btn, &QToolButton::clicked, this, [this, kana]() {
        correctedEdit_->setText(kana);
        onUpdateClicked();
    });
    return btn;
}

static QString posidToName(int posid) {
    static const char* names[] = {
        "その他,間投",                   // 0
        "フィラー",                       // 1
        "感動詞",                         // 2
        "記号,αbet",                     // 3
        "記号,一般",                      // 4
        "記号,括弧開",                    // 5
        "記号,括弧閉",                    // 6
        "記号,句点",                      // 7
        "記号,空白",                      // 8
        "記号,読点",                      // 9
        "形容詞,自立",                    // 10
        "形容詞,接尾",                    // 11
        "形容詞,非自立",                  // 12
        "助詞,格助詞,一般",               // 13
        "助詞,格助詞,引用",               // 14
        "助詞,格助詞,連語",               // 15
        "助詞,係助詞",                    // 16
        "助詞,終助詞",                    // 17
        "助詞,接続助詞",                  // 18
        "助詞,特殊",                      // 19
        "助詞,副詞化",                    // 20
        "助詞,副助詞",                    // 21
        "助詞,副助詞/並立/終助詞",        // 22
        "助詞,並立助詞",                  // 23
        "助詞,連体化",                    // 24
        "助動詞",                         // 25
        "接続詞",                         // 26
        "接頭詞,形容詞接続",              // 27
        "接頭詞,数接続",                  // 28
        "接頭詞,動詞接続",                // 29
        "接頭詞,名詞接続",                // 30
        "動詞,自立",                      // 31
        "動詞,接尾",                      // 32
        "動詞,非自立",                    // 33
        "副詞,一般",                      // 34
        "副詞,助詞類接続",                // 35
        "名詞,サ変接続",                  // 36
        "名詞,ナイ形容詞語幹",            // 37
        "名詞,一般",                      // 38
        "名詞,引用文字列",                // 39
        "名詞,形容動詞語幹",              // 40
        "名詞,固有名詞,一般",             // 41
        "名詞,固有名詞,人名,一般",        // 42
        "名詞,固有名詞,人名,姓",          // 43
        "名詞,固有名詞,人名,名",          // 44
        "名詞,固有名詞,組織",             // 45
        "名詞,固有名詞,地域,一般",        // 46
        "名詞,固有名詞,地域,国",          // 47
        "名詞,数",                        // 48
        "名詞,接続詞的",                  // 49
        "名詞,接尾,サ変接続",             // 50
        "名詞,接尾,一般",                 // 51
        "名詞,接尾,形容動詞語幹",         // 52
        "名詞,接尾,助数詞",               // 53
        "名詞,接尾,助動詞語幹",           // 54
        "名詞,接尾,人名",                 // 55
        "名詞,接尾,地域",                 // 56
        "名詞,接尾,特殊",                 // 57
        "名詞,接尾,副詞可能",             // 58
        "名詞,代名詞,一般",               // 59
        "名詞,代名詞,縮約",               // 60
        "名詞,動詞非自立的",              // 61
        "名詞,特殊,助動詞語幹",           // 62
        "名詞,非自立,一般",               // 63
        "名詞,非自立,形容動詞語幹",       // 64
        "名詞,非自立,助動詞語幹",         // 65
        "名詞,非自立,副詞可能",           // 66
        "名詞,副詞可能",                  // 67
        "連体詞",                         // 68
    };
    constexpr int count = static_cast<int>(sizeof(names)/sizeof(names[0]));
    if (posid >= 0 && posid < count)
        return QString::fromUtf8(names[posid]);
    return QString::number(posid);
}

void WakatiCorrectionWidget::populateReadings(const QString& surface,
                                              const QStringList& mecab, const QStringList& voicevox,
                                              const QStringList& juman, const QStringList& kojien,
                                              const QStringList& jmdict, const QStringList& aozora,
                                              const QMap<QString, QStringList>& kojienExamplesMap,
                                              bool updateInfoWindow) {
    // AIレビュー用クリップボードコピー(onUpdateClicked)がその場の解析結果を参照できるよう保持
    // （jmdict/aozora は引数が空なら関数内でDB自動引きするため、確定リストは末尾で上書き保存する）
    lastReadingsSurface_ = surface;
    lastMecabList_    = mecab;
    lastVoicevoxList_ = voicevox;
    lastJumanList_    = juman;
    lastKojienList_   = kojien;

    // ボタン再構築ヘルパー: シグナル処理中に削除すると UB になるため deleteLater を使う
    auto clearLayout = [](QLayout* layout) {
        QLayoutItem* item;
        while ((item = layout->takeAt(0)) != nullptr) {
            if (QWidget* w = item->widget()) w->deleteLater();
            delete item;
        }
    };

    // MeCab: ボタン再構築
    clearLayout(mecabLayout_);
    for (const QString& yomi : mecab)
        mecabLayout_->addWidget(createReadingButton(yomi));

    // VoiceVox: ボタン再構築
    clearLayout(voicevoxLayout_);
    for (const QString& yomi : voicevox)
        voicevoxLayout_->addWidget(createReadingButton(yomi));

    // Juman++: ボタン再構築
    clearLayout(jumanLayout_);
    for (const QString& yomi : juman)
        jumanLayout_->addWidget(createReadingButton(yomi));

    // 広辞苑候補の再構築
    clearLayout(kojienLayout_);
    // 広辞苑ボタン: 読みごとの文例をツールチップに
    for (const QString& yomi : kojien) {
        QString tip = kojienExamplesMap.value(yomi).join("\n");
        kojienLayout_->addWidget(createReadingButton(yomi, tip));
    }
    kojienLabel_->setVisible(!kojien.isEmpty());
    kojienAreaContent_->setVisible(!kojien.isEmpty());

    // JMdict候補の再構築
    clearLayout(jmdictLayout_);
    // 引数未指定なら表示語から自動引き
    const QStringList jmdictCandidates = jmdict.isEmpty()
        ? jmdictDb_.lookupReadings(surface)
        : jmdict;
    jmdictLabel_->setVisible(!jmdictCandidates.isEmpty());
    jmdictAreaContent_->setVisible(!jmdictCandidates.isEmpty());
    for (const QString& yomi : jmdictCandidates)
        jmdictLayout_->addWidget(createReadingButton(yomi));

    // 青空文庫コーパス: 再構築
    clearLayout(aozoraLayout_);
    const QStringList aozoraCandidates = aozora.isEmpty()
        ? aozoraDb_.lookupReadings(surface)
        : aozora;
    // JMdict / MeCab と重複する読みは除外（既に表示済み）
    QStringList aozoraUniq;
    for (const QString& y : aozoraCandidates) {
        if (!mecab.contains(y) && !jmdictCandidates.contains(y))
            aozoraUniq << y;
    }
    aozoraLabel_->setVisible(!aozoraUniq.isEmpty());
    aozoraAreaContent_->setVisible(!aozoraUniq.isEmpty());
    // 青空文例（読みごとにツールチップ設定）
    const QList<AozoraEntry> aozoraEntryList = aozoraDb_.lookup(surface);
    QMap<QString, QString> aozoraExMap;
    for (const AozoraEntry& e : aozoraEntryList)
        aozoraExMap[e.reading] = e.example;
    for (const QString& yomi : aozoraUniq)
        aozoraLayout_->addWidget(createReadingButton(yomi, aozoraExMap.value(yomi)));

    lastJmdictList_ = jmdictCandidates;
    lastAozoraList_ = aozoraUniq;

    // Claude 行: 前回の結果をクリアしてボタンをリセット
    clearLayout(claudeLayout_);
    currentDisplaySurface_ = surface;
    {
        const auto& cs = ProfileManager::instance().settings().claude;
        const bool claudeReady = cs.enabled && !cs.apiKey.isEmpty();
        claudeLabel_->setVisible(claudeReady);
        claudeAreaContent_->setVisible(false);  // 結果はまだない
        if (claudeReady) {
            claudeLabel_->setText("Claude:");
            claudeLabel_->setEnabled(true);
        }
    }

    // 全読み情報まとめをテキストエディットに出力
    QStringList lines;
    // 原文（分かち書きスペースを除去して表示）
    if (!currentExample_.isEmpty()) {
        QString rawText = currentExample_.split(' ', Qt::SkipEmptyParts).join("");
        lines << "原文: " + rawText;
    }
    lines << "語彙: " + surface;
    if (!mecab.isEmpty())             lines << "MeCab:    " + mecab.join(" / ");
    if (!voicevox.isEmpty())          lines << "VoiceVox: " + voicevox.join(" / ");
    if (!juman.isEmpty())             lines << "Juman++:  " + juman.join(" / ");
    if (!kojien.isEmpty())            lines << "広辞苑:   " + kojien.join(" / ");
    if (!jmdictCandidates.isEmpty())  lines << "JMdict:   " + jmdictCandidates.join(" / ");
    if (!aozoraCandidates.isEmpty())  lines << "青空:     " + aozoraCandidates.join(" / ");
    const QString aozoraEx = aozoraEntryList.isEmpty() ? QString() : aozoraEntryList.first().example;
    if (!aozoraEx.isEmpty())          lines << "青空文例: " + aozoraEx;
    // 広辞苑文例を末尾に追加（重複除去してマップ全体から収集）
    {
        QStringList allKojienEx;
        QSet<QString> kojienExSeen;
        for (const QStringList& exList : kojienExamplesMap)
            for (const QString& ex : exList)
                if (!kojienExSeen.contains(ex)) { kojienExSeen.insert(ex); allKojienEx << ex; }
        if (!allKojienEx.isEmpty()) {
            lines << "\n【広辞苑 文例・慣用句】";
            for (const QString& ex : allKojienEx)
                lines << "  " + ex;
        }
    }
    if (updateInfoWindow) {
        if (InfoWindow* info = infoWindow_) {
            info->appendText("");
            for (const QString& line : lines)
                info->appendText(line);
        }
    }
}

void WakatiCorrectionWidget::onClaudeReadingReady(const QString& surface, const QString& reading) {
    // 表示が切り替わった後の遅延応答は無視
    if (surface != currentDisplaySurface_) return;

    auto clearLayout = [](QLayout* layout) {
        QLayoutItem* item;
        while ((item = layout->takeAt(0)) != nullptr) {
            if (QWidget* w = item->widget()) w->deleteLater();
            delete item;
        }
    };
    clearLayout(claudeLayout_);
    claudeLayout_->addWidget(createReadingButton(reading));
    claudeLabel_->setText("Claude:");
    claudeLabel_->setEnabled(true);
    claudeAreaContent_->setVisible(true);
}


void WakatiCorrectionWidget::refreshWordList() {
    // 更新前の選択行番号・IDを記憶
    int selectedId  = currentWord_.id;
    int prevRow     = wordListView_->currentIndex().row();  // 消えたとき次行を選ぶ基準
    int prevCount   = wordListModel_->rowCount();

    QVector<UnconfirmedWord> words = confirmDb_.getUnconfirmedWords();
    wordListModel_->clear();
    int restoreRow = -1;
    for (const UnconfirmedWord& w : words) {
        QString label = w.originalWord;
        if (!w.correctedReading.isEmpty())
            label += " [" + w.correctedReading + "]";
        else
            label += " (未確定)";
        QStandardItem* item = new QStandardItem(label);
        item->setData(w.id,                 Qt::UserRole);
        item->setData(w.originalWord,       Qt::UserRole + 1);
        item->setData(w.correctedReading,   Qt::UserRole + 2);
        item->setData(w.readingsJson,       Qt::UserRole + 3);
        item->setData(w.idoriginalSentence, Qt::UserRole + 4);  // lineNumber
        wordListModel_->appendRow(item);
        if (w.id == selectedId)
            restoreRow = wordListModel_->rowCount() - 1;
    }

    if (restoreRow >= 0) {
        // 選択IDが残っている → 復元（右ペイン再描画なし）
        QModelIndex srcIdx = wordListModel_->index(restoreRow, 0);
        QModelIndex proxyIdx = wordListProxy_->mapFromSource(srcIdx);
        QSignalBlocker blocker(wordListView_->selectionModel());
        wordListView_->setCurrentIndex(proxyIdx);
    } else if (wordListProxy_->rowCount() > 0) {
        // 選択IDが消えた（更新・無視後）→ 元の行か末尾の次の行を選択して右ペイン更新
        int nextRow = qMin(prevRow, wordListProxy_->rowCount() - 1);
        QModelIndex proxyIdx = wordListProxy_->index(nextRow, 0);
        {
            QSignalBlocker viewBlocker(wordListView_);
            QSignalBlocker selBlocker(wordListView_->selectionModel());
            wordListView_->setCurrentIndex(proxyIdx);
        }
        onWordSelected(proxyIdx);  // 右ペインも更新（一度だけ）
    }

    // 新規エントリ追加を検出 → 非表示なら表示（表示中はフォーカスを奪わない）
    int newCount = wordListModel_->rowCount();
    if (newCount > prevCount && !isVisible()) {
        show();
        raise();
        activateWindow();
    }
    tabWidget_->setTabText(0, tr("未確定 (%1)").arg(newCount));

    // 確定済みタブも更新（確定語彙が増えた可能性）
    refreshConfirmedList();
}

void WakatiCorrectionWidget::onWordSelected(const QModelIndex& index) {
    if (!index.isValid()) return;
    if (!wordListModel_) return;

    // 再入防止: Juman++ の QProcess::waitForFinished() がイベントループを回す間に
    // タイマーや clicked シグナルが届いて Phase1 が Phase2 を上書きするのを防ぐ
    if (isInOnWordSelected_) {
        pendingWordIndex_ = index;  // 完了後に処理する
        return;
    }
    isInOnWordSelected_ = true;
    pendingWordIndex_ = QModelIndex();

    QModelIndex srcIndex = wordListProxy_ ? wordListProxy_->mapToSource(index) : index;
    QStandardItem* item = wordListModel_->itemFromIndex(srcIndex);
    if (!item) { isInOnWordSelected_ = false; return; }

    currentWord_.id                 = item->data(Qt::UserRole).toInt();
    currentWord_.originalWord       = item->data(Qt::UserRole + 1).toString();
    currentWord_.correctedReading   = item->data(Qt::UserRole + 2).toString();
    currentWord_.readingsJson       = item->data(Qt::UserRole + 3).toString();
    currentWord_.idoriginalSentence = item->data(Qt::UserRole + 4).toInt();
    if (currentWord_.idoriginalSentence > 0)
        emit requestScrollToLine(currentWord_.idoriginalSentence);

    // JSON パース → 読み候補取得
    QStringList mecabList, jmdictReadings;
    QString source, example, voicevoxReading, jumanppReading;
    QJsonObject json;
    bool hasTokens = false;
    if (!currentWord_.readingsJson.isEmpty()) {
        json = QJsonDocument::fromJson(currentWord_.readingsJson.toUtf8()).object();
        source         = json["source"].toString();
        example        = json["example"].toString();
        voicevoxReading = json["voicevox"].toString();
        // jumanpp は配列形式（旧データとの互換でstring型も受け付ける）
        if (json["jumanpp"].isArray()) {
            QJsonArray ja = json["jumanpp"].toArray();
            QStringList jlist;
            for (const QJsonValue& v : ja) jlist << v.toString();
            jumanppReading = jlist.join("/");
        } else {
            jumanppReading = json["jumanpp"].toString();
        }
        // 登録時のファイルパスがあれば優先して使う（誤読候補のtagジャンプ用）
        const QString storedPath = json["filePath"].toString();
        if (!storedPath.isEmpty())
            currentFilePath_ = storedPath;
        QString mecabReading = json["mecab"].toString();
        if (!mecabReading.isEmpty() && mecabReading != "×")
            mecabList << mecabReading;
        for (const QJsonValue& v : json["jmdict"].toArray())
            jmdictReadings << v.toString();
        hasTokens = json.contains("tokens");
    } else {
        // 旧レコード（readingsJson未設定）: JMdict を直接引く
        jmdictReadings = jmdictDb_.lookupReadings(currentWord_.originalWord);
    }
    // AIレビュー用クリップボードコピー（onUpdateClicked）向けに読みを保存
    currentWord_.mecabReading    = mecabList.join("/");
    currentWord_.voicevoxReading = voicevoxReading;
    currentWord_.jyumanReading   = jumanppReading;

    currentPosid_     = json["posid"].toInt(0);
    currentPrevPosid_ = json["prevPosid"].toInt(0);
    currentNextPosid_ = json["nextPosid"].toInt(0);

    // ソースバッジをラベルとして上部に表示
    QString badge = (source == "mismatch")  ? "【誤読候補】"
                  : (source == "confirmed") ? "【確定語彙】"
                                            : "【未知語】";
    QString color = (source == "mismatch")  ? "#CC6600"
                  : (source == "confirmed") ? "#006600"
                                            : "#CC0000";
    sourceLabel_->setText(badge);
    sourceLabel_->setStyleSheet(QString("color: %1;").arg(color));

    // ファイル名:行番号 ジャンプボタン更新
    int lineNum = currentWord_.idoriginalSentence;
    if (lineNum > 0) {
        QString locText = currentFilePath_.isEmpty()
            ? QString("行%1").arg(lineNum)
            : QFileInfo(currentFilePath_).fileName() + ":" + QString::number(lineNum);
        locationButton_->setText(locText);
        locationButton_->setVisible(true);
    } else {
        locationButton_->setVisible(false);
    }

    // 原文エリア: 語彙ハイライト + 原文（バッジは上のsourceLabelで表示済み）
    currentExample_ = example;
    QString displayWord = QString("<span style='background-color:%1;color:white;font-weight:bold;'>%2</span>")
                              .arg(color, currentWord_.originalWord.toHtmlEscaped());
    QString bodyHtml;
    if (!example.isEmpty()) {
        // 分かち書き形式から原文を再構成（スペース除去）
        QString rawText = example.split(' ', Qt::SkipEmptyParts).join("");
        // 原文中の語彙部分を強調表示
        QString escaped = rawText.toHtmlEscaped();
        QString wordEscaped = currentWord_.originalWord.toHtmlEscaped();
        escaped.replace(wordEscaped, displayWord);
        bodyHtml = QString("<p>%1</p>").arg(escaped);
    } else {
        bodyHtml = QString("<p>%1</p>").arg(displayWord);
    }
    // トークンがある場合は loadTokens → updateTokenHighlight で表示するので、ない場合のみここで設定
    if (!hasTokens) {
        // 非トークン時: POS情報を originalText_ 下部に直接追記
        QStringList posInfo;
        if (currentPosid_ > 0)     posInfo << "品詞:" + posidToName(currentPosid_);
        if (currentPrevPosid_ > 0) posInfo << "前:" + posidToName(currentPrevPosid_);
        if (currentNextPosid_ > 0) posInfo << "後:" + posidToName(currentNextPosid_);
        if (!posInfo.isEmpty())
            bodyHtml += QString("<p style='color:#666666;font-size:8pt;margin:2px 0;'>%1</p>")
                            .arg(posInfo.join("　").toHtmlEscaped());
        originalText_->setHtml(bodyHtml);
    }

    correctedEdit_->setText(currentWord_.correctedReading);
    if (commentEdit_) commentEdit_->clear();
    QStringList voicevoxList, jumanppList;
    if (!voicevoxReading.isEmpty()) voicevoxList << voicevoxReading;
    if (!jumanppReading.isEmpty())  jumanppList = jumanppReading.split('/', Qt::SkipEmptyParts);

    // 広辞苑読みを取得（exeパスとデータパスが両方設定済みの時のみ）
    QStringList kojienList, kojienExamples;
    QMap<QString, QStringList> kojienExamplesMap;
    if (ProfileManager::instance().settings().koujien.isKojienEnabled()) {
        QString kojienYomi;
        if (dictionaryContains(currentWord_.originalWord, kojienYomi, &kojienExamples, &kojienExamplesMap) > 0) {
            for (const QString& y : kojienYomi.split('/', Qt::SkipEmptyParts))
                kojienList << y.trimmed();
        } else {
            // 活用形の場合、tokens JSON から原形を探してフォールバック検索
            QString baseForm;
            for (const QJsonValue& v : json["tokens"].toArray()) {
                const QJsonObject t = v.toObject();
                if (t["surface"].toString() == currentWord_.originalWord) {
                    baseForm = t["base"].toString();
                    break;
                }
            }
            if (!baseForm.isEmpty()) {
                if (dictionaryContains(baseForm, kojienYomi, &kojienExamples, &kojienExamplesMap) > 0) {
                    for (const QString& y : kojienYomi.split('/', Qt::SkipEmptyParts))
                        kojienList << y.trimmed();
                }
            }
        }
    }
    // JMdict/Aozora をキャッシュ（showTokenReadings のフォールバック用）
    cachedDictSurface_ = currentWord_.originalWord;
    cachedJmdict_      = jmdictReadings;
    cachedAozora_      = aozoraDb_.lookupReadings(currentWord_.originalWord);
    populateReadings(currentWord_.originalWord, mecabList, voicevoxList, jumanppList, kojienList, jmdictReadings, cachedAozora_, kojienExamplesMap);

    // トークン配列ロード（populateReadings の後に行い、表示が確定してから上書き）
    if (hasTokens) {
        // jumanppCache_ をここでリセットし、保存済み読みを事前投入する
        // → showTokenReadings がライブ Juman++ 実行をスキップし、文脈込みで正しい保存読みを使う
        jumanppCache_.clear();
        if (!jumanppList.isEmpty())
            jumanppCache_.insert(currentWord_.originalWord, jumanppList);

        loadTokens(json);  // json にはトップレベル全体（tokens + voicevoxKana）を渡す
    } else {
        // トークンなしエントリ → 前のトークン状態をクリアして矢印キーがリストナビに落ちるようにする
        tokens_.clear();
        occurrenceIndices_.clear();
        currentOccurrenceIndex_ = -1;
    }

    // N-best 分かち書き候補を非同期で取得
    nbestCandidates_.clear();
    selectedNBestIndex_ = -1;
    if (!currentExample_.isEmpty()) {
        const QString rawText = currentExample_.split(u' ', Qt::SkipEmptyParts).join("");
        startNBestAnalysis(rawText);
    }

    isInOnWordSelected_ = false;


    // 再入中にペンディングされた別語彙選択があれば次イベントループで処理
    if (pendingWordIndex_.isValid())
        QTimer::singleShot(0, this, [this, idx = pendingWordIndex_]() { onWordSelected(idx); });
}

void WakatiCorrectionWidget::onVocabContextMenu(const QPoint& pos)
{
    QModelIndex idx = wordListView_->indexAt(pos);
    if (!idx.isValid()) return;

    QString surface = idx.data(Qt::UserRole + 1).toString();
    if (surface.isEmpty()) return;

    int wordId = idx.data(Qt::UserRole).toInt();

    QMenu menu;
    QAction* searchAction = menu.addAction(QString("MeCab辞書検索: %1").arg(surface));
    connect(searchAction, &QAction::triggered, this, [this, surface]() {
        InfoWindow* info = infoWindow_;
        if (!info) return;
        info->appendText(QString("\n【辞書検索】%1：").arg(surface));
        QStringList results = searchCsvDictionaries(surface);
        if (results.isEmpty()) {
            info->appendText(QString("（%1 は辞書に見つかりませんでした）").arg(surface));
        } else {
            for (const QString& line : results)
                info->appendText(line);
        }
        info->appendText(QString("【辞書検索】%1：終了").arg(surface));
        info->show();
        info->raise();
    });

    menu.addSeparator();
    QAction* deleteAction = menu.addAction(QString("削除: %1").arg(surface));
    connect(deleteAction, &QAction::triggered, this, [this, wordId, surface]() {
        auto ans = QMessageBox::question(this, "削除確認",
            QString("「%1」をリストから削除しますか？\n（語彙DBの登録内容は変わりません）").arg(surface));
        if (ans != QMessageBox::Yes) return;
        if (!confirmDb_.deleteWord(wordId))
            QMessageBox::warning(this, "エラー", "削除に失敗しました。");
        refreshWordList();
    });

    menu.exec(wordListView_->viewport()->mapToGlobal(pos));
}

bool WakatiCorrectionWidget::eventFilter(QObject* obj, QEvent* event)
{
    if (obj == originalText_ || obj == wordListView_) {
        if (event->type() == QEvent::KeyPress) {
            QKeyEvent* ke = static_cast<QKeyEvent*>(event);
            // Left/Right は常にトークン出現ナビのみ（境界でもリストに落とさない）
            // リスト間移動は Up/Down で行う
            if (ke->key() == Qt::Key_Left || ke->key() == Qt::Key_Right) {
                if (!isNavigatingToken_) {    // 再入防止: IME/レイアウト更新で再度ここに来ても無視
                    isNavigatingToken_ = true;
                    navigateToken(ke->key() == Qt::Key_Left ? -1 : +1, /*allowListNav=*/false);
                    isNavigatingToken_ = false;
                }
                return true;
            }
        }
    }
    if (obj == originalText_ && event->type() == QEvent::Wheel) {
        QWheelEvent* we = static_cast<QWheelEvent*>(event);
        int delta = (we->angleDelta().y() > 0) ? -1 : 1;
        navigateToken(delta);
        return true;
    }
    return QWidget::eventFilter(obj, event);
}

void WakatiCorrectionWidget::closeEvent(QCloseEvent* event) {
    if (appShuttingDown_) {
        if (refreshTimer_) refreshTimer_->stop();
        event->accept();  // 完全に閉じていい
    } else {
        this->hide();     // 非表示にするだけ
        event->ignore();  // close をキャンセル
    }
}

void WakatiCorrectionWidget::setMecabBuildActive(bool active)
{
    // MeCab 依存の操作ボタン・入力欄を一括で有効/無効切替
    const bool enable = !active;
    if (updateButton_)        updateButton_->setEnabled(enable);
    if (skipButton_)          skipButton_->setEnabled(enable);
    if (ignoreButton_)        ignoreButton_->setEnabled(enable);
    if (correctedEdit_)       correctedEdit_->setEnabled(enable);
    if (mecabAreaContent_)    mecabAreaContent_->setEnabled(enable);
    if (voicevoxAreaContent_) voicevoxAreaContent_->setEnabled(enable);
    if (jumanAreaContent_)    jumanAreaContent_->setEnabled(enable);
    if (kojienAreaContent_)   kojienAreaContent_->setEnabled(enable);
    if (jmdictAreaContent_)   jmdictAreaContent_->setEnabled(enable);
    if (aozoraAreaContent_)   aozoraAreaContent_->setEnabled(enable);
    if (claudeLabel_)         claudeLabel_->setEnabled(enable);
    if (claudeAreaContent_)   claudeAreaContent_->setEnabled(enable);
    if (active) {
        if (sourceLabel_) {
            sourceLabel_->setText("⚙ 辞書ビルド中...");
            sourceLabel_->setStyleSheet("color: #0055cc; font-weight: bold;");
        }
        if (locationButton_) locationButton_->setVisible(false);
    }
    // active=false 時は次の onWordSelected() で自動的に元の表示に戻る
}

void WakatiCorrectionWidget::closeForAppShutdown()
{
    appShuttingDown_ = true;
    // タイマーを先に止める（破棄中に refreshWordList が呼ばれ DB アクセスでクラッシュするのを防ぐ）
    if (refreshTimer_) {
        refreshTimer_->stop();
        disconnect(refreshTimer_, nullptr, this, nullptr);
    }
    // selectionModel のシグナルも切断（QString dangling参照クラッシュ防止）
    if (wordListView_ && wordListView_->selectionModel())
        disconnect(wordListView_->selectionModel(), nullptr, this, nullptr);
    this->close();
}

// ── トークンナビ実装 ─────────────────────────────────────────

void WakatiCorrectionWidget::loadTokens(const QJsonObject& topJson)
{
    const QJsonArray arr = topJson["tokens"].toArray();

    // VoiceVox per-token アライメント用: mecabカナ長で分割
    QString vvoxCompact = topJson["voicevoxKana"].toString();
    vvoxCompact.remove(u' ');  // モーラ区切りスペースを除去
    vvoxCompact.remove(u'_');  // アクセント境界マーカーを除去
    int vvoxPos = 0;

    tokens_.clear();
    occurrenceIndices_.clear();
    // jumanppCache_ は呼び出し元 onWordSelected でリセット済み（保存済み読みを事前投入している）
    for (int i = 0; i < arr.size(); ++i) {
        QJsonObject o = arr[i].toObject();
        TokenInfo t;
        t.surface  = o["surface"].toString();
        t.mecab    = o["mecab"].toString();
        t.baseForm = o["base"].toString();   // 原形（活用形のみ存在、辞書検索フォールバック用）
        t.isKanji  = o["kanji"].toBool();
        t.posid    = o["posid"].toInt(0);

        // VoiceVox: JSON に保存済みならそれを使い、なければ mecabカナ長でアライメント
        if (o.contains("vvox")) {
            t.vvox = o["vvox"].toString();
        } else if (!vvoxCompact.isEmpty() && !t.mecab.isEmpty()) {
            // ンテク(、)・ンテウト(。)は VoiceVox で「、」で表されるが直前に「ッ」等が付く場合もある
            // → 最大2文字先まで「、」を探して消費する（見つからなければ消費しない）
            if (t.mecab == "ンテク" || t.mecab == "ンテウト") {
                for (int lookahead = 0; lookahead <= 2; ++lookahead) {
                    if (vvoxPos + lookahead < vvoxCompact.length()
                        && vvoxCompact[vvoxPos + lookahead] == QChar(u'、')) {
                        vvoxPos = vvoxPos + lookahead + 1;
                        break;
                    }
                }
                // t.vvox は不設定（句読点に読みは不要）
            } else {
                int len = t.mecab.length();
                if (vvoxPos + len <= vvoxCompact.length()) {
                    t.vvox = vvoxCompact.mid(vvoxPos, len);
                    vvoxPos += len;
                }
            }
        } else {
            vvoxPos += t.mecab.length();  // 空でも長さ分進める
        }

        tokens_.append(t);
        if (t.surface == currentWord_.originalWord)
            occurrenceIndices_.append(i);
    }
    // exact match が空の場合、trimmed で再試行（登録時のスペース混入対策）
    if (occurrenceIndices_.isEmpty()) {
        const QString trimmed = currentWord_.originalWord.trimmed();
        for (int i = 0; i < tokens_.size(); ++i)
            if (tokens_[i].surface.trimmed() == trimmed)
                occurrenceIndices_.append(i);
    }
    // それでも見つからない場合は全漢字トークンをナビ対象にする（ただし読みは上書きしない）
    const bool exactFound = !occurrenceIndices_.isEmpty();
    if (!exactFound) {
        for (int i = 0; i < tokens_.size(); ++i)
            if (tokens_[i].isKanji)
                occurrenceIndices_.append(i);
    }
    currentOccurrenceIndex_ = occurrenceIndices_.isEmpty() ? -1 : 0;
    updateTokenHighlight();
    // 対象語彙が正しく見つかった場合のみ読みパネルを上書きする
    // （フォールバック時は onWordSelected の populateReadings 結果を保持）
    if (exactFound && currentOccurrenceIndex_ >= 0) showTokenReadings();
}

void WakatiCorrectionWidget::navigateToken(int delta, bool allowListNav)
{
    if (!occurrenceIndices_.isEmpty()) {
        int newIdx = currentOccurrenceIndex_ + delta;
        if (newIdx >= 0 && newIdx < occurrenceIndices_.size()) {
            currentOccurrenceIndex_ = newIdx;
            updateTokenHighlight();
            showTokenReadings();
            return;
        }
        // 範囲外 → リストの前後項目へフォールスルー（許可時のみ）
    }
    if (!allowListNav) return;
    // リスト項目間ナビ: 同じ文章の前後語彙や別エントリへ移動
    int row = wordListView_->currentIndex().row();
    int newRow = qBound(0, row + delta, wordListModel_->rowCount() - 1);
    if (newRow == row) return;
    QModelIndex idx = wordListModel_->index(newRow, 0);
    // view と selectionModel 両方をブロックして onWordSelected の二重呼び出しを防ぐ
    {
        QSignalBlocker viewBlocker(wordListView_);
        QSignalBlocker selBlocker(wordListView_->selectionModel());
        wordListView_->setCurrentIndex(idx);
    }  // ここでブロック解除してから手動呼び出し
    onWordSelected(idx);
}

void WakatiCorrectionWidget::updateTokenHighlight()
{
    if (tokens_.isEmpty()) return;
    if (!originalText_) return;

    int highlightTokIdx = (currentOccurrenceIndex_ >= 0 && currentOccurrenceIndex_ < occurrenceIndices_.size())
                          ? occurrenceIndices_[currentOccurrenceIndex_] : -1;

    const int total = occurrenceIndices_.size();
    QString html;
    for (int i = 0; i < tokens_.size(); ++i) {
        QString esc = tokens_[i].surface.toHtmlEscaped();
        if (i == highlightTokIdx) {
            // 現在の出現箇所: オレンジ背景で明確に強調
            html += QString("<span style='background-color:#e07000;color:white;font-weight:bold;'>%1</span>").arg(esc);
            // 複数出現なら現在位置インジケータを直後に表示
            if (total > 1)
                html += QString("<sup style='color:#e07000;font-size:8pt;'>%1/%2</sup>")
                            .arg(currentOccurrenceIndex_ + 1).arg(total);
        } else if (occurrenceIndices_.contains(i)) {
            // 他の出現箇所: 下線のみ（背景なし）
            html += QString("<span style='color:#0055cc;text-decoration:underline;'>%1</span>").arg(esc);
        } else {
            html += esc;
        }
    }
    QString fullHtml = QString("<p>%1</p>").arg(html);
    // POS情報を下部に追記（currentPosid_ 等は onWordSelected/showTokenReadings で更新済み）
    QStringList posInfo;
    if (currentPosid_ > 0)     posInfo << "品詞:" + posidToName(currentPosid_);
    if (currentPrevPosid_ > 0) posInfo << "前:" + posidToName(currentPrevPosid_);
    if (currentNextPosid_ > 0) posInfo << "後:" + posidToName(currentNextPosid_);
    if (!posInfo.isEmpty())
        fullHtml += QString("<p style='color:#666666;font-size:8pt;margin:2px 0;'>%1</p>")
                        .arg(posInfo.join("　").toHtmlEscaped());
    originalText_->setHtml(fullHtml);
}

void WakatiCorrectionWidget::showTokenReadings()
{
    if (currentOccurrenceIndex_ < 0 || currentOccurrenceIndex_ >= occurrenceIndices_.size()) return;
    int tokIdx = occurrenceIndices_[currentOccurrenceIndex_];
    if (tokIdx < 0 || tokIdx >= tokens_.size()) return;
    const TokenInfo& tok = tokens_[tokIdx];
    if (tok.surface.isEmpty()) return;

    // MeCab読み（"×" は未知語プレースホルダーなので表示しない）
    QStringList mecabList;
    if (!tok.mecab.isEmpty() && tok.mecab != "×") mecabList << tok.mecab;

    // JMdict（DBから引けなければ onWordSelected キャッシュを使用）
    QStringList jmdictList = jmdictDb_.lookupReadings(tok.surface);
    if (jmdictList.isEmpty() && tok.surface == cachedDictSurface_)
        jmdictList = cachedJmdict_;

    // 広辞苑（exeパスとデータパスが両方設定済みの時のみ）
    QStringList kojienList, kojienExamples;
    QMap<QString, QStringList> kojienExamplesMap;
    if (ProfileManager::instance().settings().koujien.isKojienEnabled()) {
        QString kojienYomi;
        if (dictionaryContains(tok.surface, kojienYomi, &kojienExamples, &kojienExamplesMap) > 0) {
            for (const QString& y : kojienYomi.split('/', Qt::SkipEmptyParts))
                kojienList << y.trimmed();
        } else if (!tok.baseForm.isEmpty()) {
            if (dictionaryContains(tok.baseForm, kojienYomi, &kojienExamples, &kojienExamplesMap) > 0) {
                for (const QString& y : kojienYomi.split('/', Qt::SkipEmptyParts))
                    kojienList << y.trimmed();
            }
        }
    }

    QStringList vvoxList;
    if (!tok.vvox.isEmpty() && tok.vvox != tok.mecab)
        vvoxList << tok.vvox;  // MeCabと同じなら重複表示しない

    // Juman++ 読み: キャッシュ確認 → なければライブルックアップ（無効時はスキップ）
    QStringList jumanList;
    if (ProfileManager::instance().settings().jyuman.isJumanEnabled()) {
        if (jumanppCache_.contains(tok.surface)) {
            jumanList = jumanppCache_.value(tok.surface);
        } else {
            QMap<QString, QStringList> jmap = getJumanppTokenMap(tok.surface);
            jumanList = jmap.value(tok.surface);
            jumanppCache_.insert(tok.surface, jumanList);
        }
    }

    // Aozora（DBから引けなければ onWordSelected キャッシュを使用）
    QStringList aozoraList = aozoraDb_.lookupReadings(tok.surface);
    if (aozoraList.isEmpty() && tok.surface == cachedDictSurface_)
        aozoraList = cachedAozora_;
    populateReadings(tok.surface, mecabList, vvoxList, jumanList, kojienList, jmdictList, aozoraList, kojienExamplesMap, /*updateInfoWindow=*/false);
    correctedEdit_->setText(tok.mecab);  // 現在のMeCab読みを初期値にセット

    // 品詞情報をトークン文脈で更新 → updateTokenHighlight が originalText_ に反映する
    currentPosid_     = tok.posid;
    currentPrevPosid_ = (tokIdx > 0) ? tokens_[tokIdx - 1].posid : 0;
    currentNextPosid_ = (tokIdx + 1 < tokens_.size()) ? tokens_[tokIdx + 1].posid : 0;
    updateTokenHighlight();
}


#if 0

#include "wakaticorrectionwidget.h"
#include "ConfirmRequestDb.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QDesktopServices>
#include <QUrl>
#include <QFile>
#include <QTextStream>
#include <QMessageBox>
#include <QRegularExpression>
#include <QCloseEvent>

// --- CorpusEditDialog 実装 ---
CorpusEditDialog::CorpusEditDialog(QWidget* parent)
    : QDialog(parent) {
    setWindowTitle("MeCabコーパス編集");
    resize(600, 400);
    QVBoxLayout* layout = new QVBoxLayout(this);

    edit_ = new QTextEdit(this);
    layout->addWidget(edit_);

    QHBoxLayout* btnLayout = new QHBoxLayout();
    saveButton_ = new QPushButton("保存", this);
    cancelButton_ = new QPushButton("キャンセル", this);
    btnLayout->addWidget(saveButton_);
    btnLayout->addWidget(cancelButton_);
    layout->addLayout(btnLayout);

    connect(saveButton_, &QPushButton::clicked, this, &CorpusEditDialog::onSaveClicked);
    connect(cancelButton_, &QPushButton::clicked, this, &CorpusEditDialog::onCancelClicked);
}

void CorpusEditDialog::setText(const QString& text) {
    edit_->setPlainText(text);
}

QString CorpusEditDialog::editedText() const {
    return edit_->toPlainText();
}

void CorpusEditDialog::onSaveClicked() {
    accept();
}

void CorpusEditDialog::onCancelClicked() {
    reject();
}

// --- KojienResultDialog 実装 ---
KojienResultDialog::KojienResultDialog(QWidget* parent)
    : QDialog(parent) {
    setWindowTitle("広辞苑検索結果");
    resize(500, 400);
    QVBoxLayout* layout = new QVBoxLayout(this);
    textBrowser_ = new QTextBrowser(this);
    layout->addWidget(textBrowser_);

    closeButton_ = new QPushButton("閉じる", this);
    layout->addWidget(closeButton_);
    connect(closeButton_, &QPushButton::clicked, this, &KojienResultDialog::close);
}

void KojienResultDialog::setText(const QString& kojienOutputText) {
    textBrowser_->setPlainText(kojienOutputText);
}

void KojienResultDialog::onReadingClicked() {
    // HTMLリンク等から読みを反映する処理を入れる場合に使う
}

// --- WakatiCorrectionWidget 実装（主要部のみ） ---
// WakatiCorrectionWidget.cpp - 実装ファイル

#include "wakaticorrectionwidget.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QDesktopServices>
#include <QUrl>
#include <QFile>
#include <QTextStream>
#include <QMessageBox>
#include <QFileInfo>

// --- CorpusEditDialog ...（既存のまま省略） ---
// --- KojienResultDialog ...（既存のまま省略） ---

WakatiCorrectionWidget::WakatiCorrectionWidget(VocabDb *db, QWidget* parent)
    : QWidget(parent), db_(db) {
    setupUI();
    setupTabWidgets();
    loadCurrentTabEntries();  // 現在のタブのデータを読み込み
}

void WakatiCorrectionWidget::setupUI() {
    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    tabWidget_ = new QTabWidget(this);
    mainLayout->addWidget(tabWidget_);

    sentenceListEdit_ = new QTextEdit(this);
    sentenceListEdit_->setReadOnly(true);

    fileLineLabel_ = new QLabel("0: file.txt", this);  // 行：ファイル名 表示
    mecabReadingEdit_ = new QTextEdit(this);
    jumanReadingEdit_ = new QTextEdit(this);
    kojienReadingEdit_ = new QTextEdit(this);
    mecabReadingEdit_->setReadOnly(true);
    jumanReadingEdit_->setReadOnly(true);
    kojienReadingEdit_->setReadOnly(true);

    correctedReadingEdit_ = new QLineEdit(this);

    registerButton_ = new QPushButton("登録", this);
    postponeButton_ = new QPushButton("保留", this);

    QGridLayout* grid = new QGridLayout();
    grid->addWidget(new QLabel("行：ファイル名"), 0, 0); grid->addWidget(fileLineLabel_, 0, 1);
    grid->addWidget(new QLabel("MeCab読み"), 1, 0); grid->addWidget(mecabReadingEdit_, 1, 1);
    grid->addWidget(new QLabel("Juman++読み"), 2, 0); grid->addWidget(jumanReadingEdit_, 2, 1);
    grid->addWidget(new QLabel("広辞苑候補"), 3, 0); grid->addWidget(kojienReadingEdit_, 3, 1);
    grid->addWidget(new QLabel("修正読み"), 4, 0); grid->addWidget(correctedReadingEdit_, 4, 1);
    grid->addWidget(registerButton_, 5, 0);
    grid->addWidget(postponeButton_, 5, 1);

    mainLayout->addWidget(sentenceListEdit_);
    mainLayout->addLayout(grid);
}

void WakatiCorrectionWidget::setupTabWidgets() {
    diffTab_ = new QWidget(this);
    sameTab_ = new QWidget(this);
    unknownTab_ = new QWidget(this);

    tabWidget_->addTab(diffTab_, "読みが違う");
    tabWidget_->addTab(sameTab_, "読みは同じ");
    tabWidget_->addTab(unknownTab_, "未登録語彙");

    connect(tabWidget_, &QTabWidget::currentChanged, this, &WakatiCorrectionWidget::onTabChanged);
}

void WakatiCorrectionWidget::loadCurrentTabEntries() {
//    if (!db_) return;
	auto db_ = new ConfirmRequestDb();
    entries_.clear();
    sentenceEntries_.clear();

    int offset = 0;
    int limit = 100;
    int currentTab = tabWidget_->currentIndex();

    QVector<UnconfirmedLine> lines;
	int mask = 0;
	int value = 0;

	switch (currentTab) {
		case 0:  // 読みが違う
			mask = STATUS_KANA_MISMATCH;
			value = STATUS_KANA_MISMATCH;
			break;
		case 1:  // 読み一致
			mask = STATUS_KANA_MATCH;
			value = STATUS_KANA_MATCH;
			break;
		case 2:  // 未登録語彙
			mask = STATUS_UNKNOWN_MECAB;
			value = STATUS_UNKNOWN_MECAB;
			break;
		default:
			break;
	}

	QVector<UnconfirmedLine> lines = db_->fetchLinesByStatus(mask, value, limit, offset);

    for (const auto& line : lines) {
         // 行に漢字が含まれていない場合はスキップ（記号・英数・ひらがなのみ）
        if (!line.originalText.contains(QRegularExpression("[一-龯々〆ヵヶ]"))) {
            continue;
        }
        bool match = (line.mecabReading == line.voicevoxReading) && 
             (line.jyumanReading.isEmpty() || line.mecabReading == line.jyumanReading);

        bool shouldInclude = false;
        AiAnalysisEntry::SourceType type;

        if (currentTab == 0 && !match) {
            shouldInclude = true;
            type = AiAnalysisEntry::KanaMismatch;
        } else if (currentTab == 1 && match) {
            shouldInclude = true;
            type = AiAnalysisEntry::KanaMatch;
        } else if (currentTab == 2 && line.mecabReading.isEmpty()) {
            shouldInclude = true;
            type = AiAnalysisEntry::UnknownByMecab;
        }
		else
		{	continue;
        }
        if (shouldInclude) {
            AiAnalysisEntry entry;
            entry.originalText = line.originalText;
            entry.mecabKana = line.mecabReading;
            entry.openjtalkKana = line.voicevoxReading;
            entry.correctedKana = line.voicevoxReading;
            entry.lineNumber = line.lineNumber;
            entry.sourceType = type;
            entries_.append(entry);
        }
    }

    if (entries_.isEmpty()) {
        sentenceListEdit_->setPlainText("（処理対象のエントリーがありません）");
        return;
    }

    for (const auto& entry : entries_) {
        SentenceEntry se;
        se.surfaceWakati = entry.originalText;
        se.lineNumber = entry.lineNumber;
        se.fileName = "";
        sentenceEntries_.append(se);
    }

    QStringList linesOut;
    for (const auto& se : sentenceEntries_) {
        linesOut << se.surfaceWakati;
    }
    sentenceListEdit_->setPlainText(linesOut.join("\n"));
}

QString WakatiCorrectionWidget::removeSpaces(const QString& input) {
    QString result;
    for (const QChar& ch : input) {
        if (ch != QChar(' ') && ch != QChar(0x3000)) {  // 半角・全角スペースを除外
            result.append(ch);
        }
    }
    return result;
}

void WakatiCorrectionWidget::onRegisterClicked() {
    if (!db_) return;
    int currentRow = sentenceListEdit_->textCursor().blockNumber();
    if (currentRow < 0 || currentRow >= entries_.size()) return;

    AiAnalysisEntry entry = entries_[currentRow];
    QString reading = correctedReadingEdit_->text().trimmed();
    if (reading.isEmpty()) return;

    // 正規表現の代わりに手動スペース除去で vocabulary 更新
    QString normalized = removeSpaces(entry.originalText);
    db_->updateReading(normalized, reading, "manual");

    QMessageBox::information(this, "登録完了", "語彙を vocabulary に登録しました。");

    loadCurrentTabEntries(); // 再読み込み
}

#endif

// ---- N-best 関連は下に定義（#if 0ブロック外） ----

#if 0
void WakatiCorrectionWidget::loadCurrentTabEntries() {
    if (!db_) return;

    entries_.clear();
    sentenceEntries_.clear();

    int offset = 0; // TODO: UIやカーソルから開始位置指定が可能にする
	int limit = 100; // 一度に読み込む件数
	int currentTab = tabWidget_->currentIndex();

	QVector<UnconfirmedLine> lines;
	if (currentTab == 0 || currentTab == 1) {
		lines = db_->fetchUnconfirmedLines(limit, offset);
    } else if (currentTab == 2) {
        // 未登録語彙だけを別の方法で取得する必要がある場合はこちらに変更
        lines = db_->fetchUnconfirmedLines(limit, offset); // 仮実装：専用関数に差し替え可
    }

    for (const auto& line : lines) {
        bool match = (line.mecabReading == line.voicevoxReading);

        if (currentTab == 0 && !match) {
            AiAnalysisEntry entry;
            entry.originalText = line.originalText;
            entry.mecabKana = line.mecabReading;
            entry.openjtalkKana = line.voicevoxReading;
            entry.correctedKana = line.voicevoxReading;
            entry.lineNumber = line.lineNumber;
            entry.sourceType = AiAnalysisEntry::KanaMismatch;
            entries_.append(entry);
        }
        else if (currentTab == 1 && match) {
            AiAnalysisEntry entry;
            entry.originalText = line.originalText;
            entry.mecabKana = line.mecabReading;
            entry.openjtalkKana = line.voicevoxReading;
            entry.correctedKana = line.voicevoxReading;
            entry.lineNumber = line.lineNumber;
            entry.sourceType = AiAnalysisEntry::KanaMatch;
            entries_.append(entry);
        }
        else if (currentTab == 2 && line.mecabReading.isEmpty()) {
            AiAnalysisEntry entry;
            entry.originalText = line.originalText;
            entry.openjtalkKana = line.voicevoxReading;
            entry.correctedKana = line.voicevoxReading;
            entry.lineNumber = line.lineNumber;
            entry.sourceType = AiAnalysisEntry::UnknownByMecab;
            entries_.append(entry);
        }
    }

    const QVector<AiAnalysisEntry>* selectedEntries = &entries_;

    if (entries_.isEmpty()) {
        sentenceListEdit_->setPlainText("（処理対象のエントリーがありません）");
        return;
    }

    for (const auto& entry : *selectedEntries) {
        SentenceEntry se;
        se.surfaceWakati = entry.originalText;
        se.lineNumber = entry.lineNumber;
        se.fileName = "";
        sentenceEntries_.append(se);
    }

    QStringList linesOut;
    for (const auto& se : sentenceEntries_) {
        linesOut << se.surfaceWakati;
    }
    sentenceListEdit_->setPlainText(linesOut.join("\n"));
}


QString WakatiCorrectionWidget::generatedMecabCorpusTextForCurrentEntry() const {
    QStringList surfaces = sentenceEntries_[currentSentenceIndex_].surfaceWakati.split(' ', Qt::SkipEmptyParts);
    QStringList kanas = currentEntry_.correctedKana.split(QRegularExpression(QStringLiteral("[\\s　]")), Qt::SkipEmptyParts);
    QStringList lines;

    if (surfaces.size() != kanas.size()) {
        lines << "# ERROR: 表層形と読み数不一致";
        return lines.join("\n");
    }

    for (int i = 0; i < surfaces.size(); ++i) {
        lines << QString("%1\t名詞,一般,*,*,*,*,%2,%3,%3,*,*,*,*")
                    .arg(surfaces[i]).arg(surfaces[i]).arg(kanas[i]);
    }
    lines << "EOS";
    return lines.join("\n");
}


void WakatiCorrectionWidget::onEditCorpusClicked() {
    CorpusEditDialog dialog(this);
    dialog.setText(generatedMecabCorpusTextForCurrentEntry());
    if (dialog.exec() == QDialog::Accepted) {
        QString corrected = dialog.editedText();
        QFile file("wakati_correct_mecab.txt");
        if (file.open(QIODevice::Append | QIODevice::Text)) {
            QTextStream out(&file);
            out << corrected.trimmed() << "\n";
        }
    }
}


void WakatiCorrectionWidget::onShowKojienFullClicked() {
    KojienResultDialog dialog(this);
    dialog.setText(fullKojienText_);
    dialog.exec();
}


void WakatiCorrectionWidget::closeEvent(QCloseEvent* event) {
    if (appShuttingDown_) {
        event->accept();  // 完全に閉じていい
    } else {
        this->hide();     // 非表示にするだけ
        event->ignore();  // close をキャンセル
    }
}


void WakatiCorrectionWidget::closeForAppShutdown()
{	appShuttingDown_ = true;
	this->close();
}

//void WakatiCorrectionWidget::onRegisterClicked() {}
void WakatiCorrectionWidget::onPostponeClicked() {}
void WakatiCorrectionWidget::onMecabReadingClicked() {}
void WakatiCorrectionWidget::onJumanReadingClicked() {}
void WakatiCorrectionWidget::onKojienReadingClicked() {}
void WakatiCorrectionWidget::onLineNumberClicked() {}
void WakatiCorrectionWidget::onLeftKey() {}
void WakatiCorrectionWidget::onRightKey() {}
void WakatiCorrectionWidget::onTabChanged(int) {
    loadCurrentTabEntries();  // タブ切り替えで再読み込み
}
//WakatiCorrectionWidget::onEditCorpusClicked(){}

//void WakatiCorrectionWidget::onShowKojienFullClicked(){}

#endif

void WakatiCorrectionWidget::startNBestAnalysis(const QString& rawText)
{
    if (nbestWatcher_) {
        nbestWatcher_->disconnect();
        nbestWatcher_->deleteLater();
        nbestWatcher_ = nullptr;
    }
    nbestWatcher_ = new QFutureWatcher<QVector<NBestCandidate>>(this);
    connect(nbestWatcher_, &QFutureWatcher<QVector<NBestCandidate>>::finished,
            this, &WakatiCorrectionWidget::onNBestFinished);
    nbestWatcher_->setFuture(QtConcurrent::run(runNBestAnalysis, rawText, 5));
}

void WakatiCorrectionWidget::onNBestFinished()
{
    if (!nbestWatcher_) return;
    nbestCandidates_ = nbestWatcher_->result();
    nbestWatcher_->deleteLater();
    nbestWatcher_ = nullptr;
    showNBestCandidates();
}

void WakatiCorrectionWidget::showNBestCandidates()
{
    if (nbestCandidates_.isEmpty()) return;

    QString html = originalText_->toHtml();
    QString section = QStringLiteral("<hr style='margin:4px 0;'/>"
                      "<p style='color:#555;margin:2px 0;'>▼ 分かち書き候補（クリックして選択）</p>");
    for (int i = 0; i < nbestCandidates_.size(); ++i) {
        const QString color = (i == selectedNBestIndex_) ? "#0055cc" : "#333333";
        const QString bg    = (i == selectedNBestIndex_) ? "#ddeeff" : "transparent";
        section += QString("<p style='margin:1px 0;background:%1;'>"
                           "<a href='nbest:%2' style='color:%3;text-decoration:none;'>%4: %5</a></p>")
                       .arg(bg).arg(i).arg(color)
                       .arg(i + 1)
                       .arg(QString("%1 (cost:%2)").arg(nbestCandidates_[i].display.toHtmlEscaped()).arg(nbestCandidates_[i].cost));
    }
    html.replace("</body>", section + "</body>");
    originalText_->setHtml(html);

    connect(originalText_, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
        if (url.scheme() == "nbest") {
            selectNBestCandidate(url.path().toInt());
        }
    }, Qt::UniqueConnection);
}

void WakatiCorrectionWidget::selectNBestCandidate(int index)
{
    if (index < 0 || index >= nbestCandidates_.size()) return;
    selectedNBestIndex_ = index;
    showNBestCandidates();
    qDebug() << "[NBest] selected candidate" << index << ":" << nbestCandidates_[index].display;
}

#endif
