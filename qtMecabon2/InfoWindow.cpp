#if 1
#include "MainWindow.h"
#include "InfoWindow.h"
#include "AccentAdjustDialog.h"
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QLabel>
#include <QFont>
#include "VoiceVoxCoreWrapper.h"
#include "DictWindow.h"
#include "profilemanager.h"
#include "JMdictDb.h"
#include "MecabDllWrapper.h"
#include "Jumanpp.h"
#include "Globals.h"
#include "PlayState.h"
#include "analysisthread.h"
#include "WindowedTextEditor.h"
#include "TextCanvas.h"
#include <QLockFile>
#include <QKeyEvent>
#include <QMessageBox>
#include <QApplication>
#include <QTimer>
#include <QMenu>
#include <QRegularExpression>
#include <QTextBlock>
#include <QFile>
#include <QTextStream>
#include <QDir>
#include <QStringList>
#include <QFileInfo>
#include <QDateTime>
#include <QProcess>
#include <QProcessEnvironment>
#include <QtConcurrent>
#include "WakatiCorrectionWidget.h"
#include "KanaConverter.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTextCharFormat>
#include <QColor>
#include <QShortcut>
#include <QInputDialog>
#include <QFileDialog>
#include "SharedCorrectionDb.h"
#include <QLineEdit>
#include <functional>
#include <atomic>
#include "ApiCostTracker.h"

//extern MecabDllWrapper g_mecab;  // グローバルにインスタンスがある前提（必要に応じて変更）
//const QString rebuildFlagPath = "/build_failed.flag";

extern bool execProcessQt(const QString& processPath,
                   const QStringList& arguments,
                   const QString& execFolder,
                   int* exitCode = nullptr,
                   QString* output = nullptr,
                   std::function<void(const QString&)> logFn = nullptr,
                   const std::atomic<bool>* abortFlag = nullptr);

InfoWindow::InfoWindow(MainWindow* mainWindow)
    : QMainWindow(nullptr), mainWindow_(mainWindow)
{   const SettingValues& settings = ProfileManager::instance().settings();

    QWidget* central = new QWidget(this);  // ← QMainWindow の中央ウィジェット
    this->setCentralWidget(central);       // ここに設定

    infoEdit_ = new QPlainTextEdit();
    infoEdit_->setReadOnly(false);
    infoEdit_->setMaximumBlockCount(settings.other.infoWinLines);  // 0=無制限（QPlainTextEditの仕様と一致）
    infoEdit_->installEventFilter(this);  // Pause中のKey_Up/Down履歴ナビをTextCanvasへ委譲するため
	int fontSize = settings.oper.editorFontSize;
	QFont font = infoEdit_->font();
	font.setPointSize(fontSize);
	infoEdit_->setFont(font);

    buildLogEdit_ = new BuildLogEdit();
    buildLogEdit_->setReadOnly(true);
	buildLogEdit_->setFont(font);  // BuildLogEdit が QPlainTextEdit なら同様に

    stackedLayout_ = new QStackedLayout();
    stackedLayout_->addWidget(infoEdit_);
    stackedLayout_->addWidget(buildLogEdit_);

    // 常設（トグル表示）検索バー：Ctrl+F で表示/非表示を切り替え、消えっぱなしにしない
    searchBarWidget_ = new QWidget(central);
    QHBoxLayout* searchLayout = new QHBoxLayout(searchBarWidget_);
    searchLayout->setContentsMargins(2, 2, 2, 2);
    searchComboBox_ = new QComboBox(searchBarWidget_);
    searchComboBox_->setEditable(true);
    searchComboBox_->setInsertPolicy(QComboBox::NoInsert);  // 履歴追加は手動管理（重複防止のため）
    searchComboBox_->lineEdit()->setPlaceholderText(tr("検索...（Enter/↓:次へ ↑:前へ Esc:閉じる）"));
    searchComboBox_->addItem(QStringLiteral("【読み】"));  // 起動時のデフォルト履歴
    searchComboBox_->setCurrentText(QString());
    searchLayout->addWidget(searchComboBox_, 1);

    QToolButton* searchUpButton = new QToolButton(searchBarWidget_);
    searchUpButton->setText(QStringLiteral("↑"));
    searchUpButton->setToolTip(tr("前を検索"));
    searchLayout->addWidget(searchUpButton);

    QToolButton* searchDownButton = new QToolButton(searchBarWidget_);
    searchDownButton->setText(QStringLiteral("↓"));
    searchDownButton->setToolTip(tr("次を検索"));
    searchLayout->addWidget(searchDownButton);

    QToolButton* searchCloseButton = new QToolButton(searchBarWidget_);
    searchCloseButton->setText("×");
    searchLayout->addWidget(searchCloseButton);
    searchBarWidget_->hide();

    connect(searchComboBox_, &QComboBox::currentTextChanged, this, [this](const QString& t) {
        lastSearchQuery_ = t;
    });
    // 注意：QLineEdit::returnPressed に直接繋ぐと、QComboBox 内部の _q_returnPressed が
    // NoInsert ポリシー時に currentIndex を -1 にリセットして入力文字列と履歴が消えてしまう。
    // ショートカットで Enter を先取りして内部ハンドラに渡さないようにする。
    auto onSearchEnter = [this]() {
        const QString text = searchComboBox_->currentText();
        addSearchHistory(text);
        findNext(text, true);
    };
    QShortcut* searchEnterSc = new QShortcut(QKeySequence(Qt::Key_Return), searchComboBox_);
    searchEnterSc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(searchEnterSc, &QShortcut::activated, this, onSearchEnter);
    QShortcut* searchEnterSc2 = new QShortcut(QKeySequence(Qt::Key_Enter), searchComboBox_);
    searchEnterSc2->setContext(Qt::WidgetWithChildrenShortcut);
    connect(searchEnterSc2, &QShortcut::activated, this, onSearchEnter);
    connect(searchUpButton, &QToolButton::clicked, this, [this]() {
        const QString text = searchComboBox_->currentText();
        addSearchHistory(text);
        findNext(text, false);
    });
    connect(searchDownButton, &QToolButton::clicked, this, [this]() {
        const QString text = searchComboBox_->currentText();
        addSearchHistory(text);
        findNext(text, true);
    });
    connect(searchCloseButton, &QToolButton::clicked, this, [this]() {
        searchBarWidget_->hide();
        infoEdit_->setFocus();
    });
    QShortcut* closeSearchSc = new QShortcut(QKeySequence(Qt::Key_Escape), searchBarWidget_);
    closeSearchSc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(closeSearchSc, &QShortcut::activated, searchCloseButton, &QToolButton::click);

    QVBoxLayout* mainLayout = new QVBoxLayout(central);
    // 検索バーはウインドウ下部の浮動ボタン（辞書/A+/A-/本文、bottom-28〜bottom-4）と
    // 重なって誤操作（検索のつもりでフォントサイズ変更）していたため、上部に配置する
    mainLayout->addWidget(searchBarWidget_);
    mainLayout->addLayout(stackedLayout_);
    // 下マージンは、右下に浮かぶ辞書/A+/A-/本文ボタンとテキストが重ならないよう確保
    mainLayout->setContentsMargins(4, 4, 4, 32);
    mainLayout->setSpacing(2);

    central->setLayout(mainLayout);  // ← ここでレイアウトを設定


    switchToInfoEdit(); // デフォルト

    dictToggleButton = new QToolButton(this);
    dictToggleButton->setText("辞書");
    dictToggleButton->setToolTip("辞書ウインドウの表示/非表示");
    dictToggleButton->resize(48, 24);
    dictToggleButton->move(width() - 52, height() - 28);
    dictToggleButton->hide();

	fontSizeUpButton = new QToolButton(this);
	fontSizeUpButton->setText("A+");
    fontSizeUpButton->setFixedSize(48, 24);
	fontSizeUpButton->setToolTip("フォント拡大");
    fontSizeUpButton->hide();

	fontSizeDownButton = new QToolButton(this);
	fontSizeDownButton->setText("A−");
    fontSizeDownButton->setFixedSize(48, 24);
	fontSizeDownButton->setToolTip("フォント縮小");
    fontSizeDownButton->hide();

	showMainButton = new QToolButton(this);
	showMainButton->setText("本文");
	showMainButton->setFixedSize(48, 24);
	showMainButton->setToolTip("メイン画面を表示");
	showMainButton->hide();

    hoverTimer = new QTimer(this);
    hoverTimer->setSingleShot(true);
    connect(hoverTimer, &QTimer::timeout, this, [=]() {
		QWidget* current = stackedLayout_->currentWidget();

		if (current == infoEdit_) {
			dictToggleButton->setText("辞書");
		} else if (current == buildLogEdit_) {
			dictToggleButton->setText("情報");
		}
		dictToggleButton->show();
        fontSizeUpButton->show();
        fontSizeDownButton->show();
		showMainButton->show();
    });

    hideTimer = new QTimer(this);
    hideTimer->setSingleShot(true);
    connect(hideTimer, &QTimer::timeout, this, [=]() {
        dictToggleButton->hide();
        fontSizeUpButton->hide();
        fontSizeDownButton->hide();
		showMainButton->hide();
    });

    connect(dictToggleButton, &QToolButton::clicked, this, [=]() {
		if (stackedLayout_->currentWidget() == infoEdit_) {
			// ビルドログ画面に切り替え
			switchToBuildLog();
		} else {
			// 通常の情報表示に戻す
			switchToInfoEdit();
		}
    });
	infoEdit_->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(infoEdit_, &QTextEdit::customContextMenuRequested, this, &InfoWindow::onTextContextMenuRequested);

	// 検索（Ctrl+F / F3 / Shift+F3）：ウィンドウ全体で有効（フォーカス位置に関わらずトグル可能に）
	{
		QShortcut* findSc = new QShortcut(QKeySequence::Find, this);
		findSc->setContext(Qt::WindowShortcut);
		connect(findSc, &QShortcut::activated, this, &InfoWindow::onFindRequested);

		QShortcut* findNextSc = new QShortcut(QKeySequence(Qt::Key_F3), this);
		findNextSc->setContext(Qt::WindowShortcut);
		connect(findNextSc, &QShortcut::activated, this, [this]() { findNext(lastSearchQuery_, true); });

		QShortcut* findPrevSc = new QShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F3), this);
		findPrevSc->setContext(Qt::WindowShortcut);
		connect(findPrevSc, &QShortcut::activated, this, [this]() { findNext(lastSearchQuery_, false); });
	}

//	fontSizeUpButton->setFixedSize(24, 24);
//	fontSizeDownButton->setFixedSize(24, 24);

	fontSizeUpButton->raise();
	fontSizeDownButton->raise();
	showMainButton->raise();

	connect(fontSizeUpButton, &QToolButton::clicked, this, [=]() {
		adjustFontSize(+1);
	});
	connect(fontSizeDownButton, &QToolButton::clicked, this, [=]() {
		adjustFontSize(-1);
	});
	connect(showMainButton, &QToolButton::clicked, this, [=]() {
		if (mainWindow_) {
			if (mainWindow_->isMinimized())
				mainWindow_->setWindowState(mainWindow_->windowState() & ~Qt::WindowMinimized);
			mainWindow_->show();
			mainWindow_->raise();
			mainWindow_->activateWindow();
		}
	});

	connect(buildLogEdit_, &BuildLogEdit::requestBuildDictionary,
			this, &InfoWindow::onDictBuildTriggered);
	connect(buildLogEdit_, &BuildLogEdit::requestShowInfoLog,
			this, &InfoWindow::switchToInfoEdit);
	connect(&PlayStateManager::instance(), &PlayStateManager::playStateChanged,
			this, [this](PlayState s) {
				if (s == PlayState::Play)
					switchToInfoEdit();
			});

    messageTimer = new QTimer(this);
    connect(messageTimer, &QTimer::timeout, this, &InfoWindow::onMessageTimerTick);
    messageTimer->setInterval(100);
	startTimer(100);  // 100msごとにチェック

	const QString workDir = ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder;
	const QString seedDir = workDir + "\\seed";
	if (QFile::exists(seedDir + rebuildFlagPath)) {
		qDebug() << "辞書再ビルドフラグが存在します:" << rebuildFlagPath;
		onDictBuildTriggered();
	}

	applyWindowTitle(QString::fromUtf8("インフォメーション"));

	// APIコスト累計が更新されるたびにタイトル末尾を更新
	connect(&ApiCostTracker::instance(), &ApiCostTracker::totalUpdated, this,
	        [this](double /*total*/, double /*lastCall*/) { applyWindowTitle(baseWindowTitle_); });
}

void InfoWindow::applyInfoWinLinesLimit()
{
    infoEdit_->setMaximumBlockCount(ProfileManager::instance().settings().other.infoWinLines);
}

void InfoWindow::appendText(const QString& text) {
	appendInfoLogLine(text);
    {
    // 安全のため毎回カーソルを末尾に（必要ならここ）
		QTextCursor cursor = infoEdit_->textCursor();
		cursor.movePosition(QTextCursor::End);
		infoEdit_->setTextCursor(cursor);  // ← ここで明示的に末尾にしてから追記
        QMutexLocker locker(&messageMutex);
//        pendingMessages.append(text);
        infoEdit_->appendPlainText(text);
    }

	if (!messageTimer->isActive()) {
		messageTimer->start();
	} else {
		messageTimer->stop();   // ← 明示的に一度止めて
		messageTimer->start();  // ← 確実に新しい tick を出させる
	}
}

QString InfoWindow::defaultInfoLogPath() const
{
	const SettingValues& settings = ProfileManager::instance().settings();
	QString baseDir = settings.mecab.systemDictionaryBuildFolder;
	if (baseDir.isEmpty())
		baseDir = QCoreApplication::applicationDirPath();
	QDir logDir(baseDir + QStringLiteral("/logs"));
	return logDir.filePath(QStringLiteral("InfoLog_%1.txt")
		.arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
}

bool InfoWindow::openInfoLogFile(const QString& path)
{
	QMutexLocker locker(&infoLogFileMutex_);
	if (path.isEmpty()) return false;
	if (infoLogFile_.isOpen() &&
		QFileInfo(infoLogFile_.fileName()).absoluteFilePath() == QFileInfo(path).absoluteFilePath())
		return true;
	if (infoLogFile_.isOpen()) infoLogFile_.close();
	QFileInfo fi(path);
	if (!QDir().mkpath(fi.absolutePath())) return false;
	infoLogFile_.setFileName(path);
	return infoLogFile_.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
}

void InfoWindow::closeInfoLogFile()
{
	QMutexLocker locker(&infoLogFileMutex_);
	if (infoLogFile_.isOpen()) infoLogFile_.close();
}

void InfoWindow::appendInfoLogLine(const QString& text)
{
	const OtherSetting& other = ProfileManager::instance().settings().other;
	if (!other.infoLogFileEnabled || other.infoLogFilePath.isEmpty()) return;
	if (!openInfoLogFile(other.infoLogFilePath)) return;
	QMutexLocker locker(&infoLogFileMutex_);
	QTextStream out(&infoLogFile_);
	out.setEncoding(QStringConverter::Utf8);
	out << text << '\n';
	out.flush();
}

void InfoWindow::ensureHomographSurfaces()
{
    if (!m_homographSurfaces.isEmpty()) return;
    const QString dbPath = ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder
                         + "/seed/corpus_freq.db";
    QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "homograph_info_conn");
    db.setDatabaseName(dbPath);
    if (!db.open()) return;
    QSqlQuery q("SELECT DISTINCT surface FROM homograph_freq "
                "GROUP BY surface HAVING COUNT(*) >= 2", db);
    while (q.next())
        m_homographSurfaces.insert(q.value(0).toString());
    db.close();
    QSqlDatabase::removeDatabase("homograph_info_conn");
}

void InfoWindow::appendReadingLogLine(const QString& line)
{
    // [未知語] 行は赤太字で目立たせる
    if (line.startsWith("[未知語]")) {
		appendInfoLogLine(line);
        QTextCursor cursor = infoEdit_->textCursor();
        cursor.movePosition(QTextCursor::End);
        cursor.insertText("\n");

        QTextCharFormat boldRedFmt;
        boldRedFmt.setForeground(QColor("#CC0000"));
        boldRedFmt.setFontWeight(QFont::Bold);
        cursor.insertText(line, boldRedFmt);

        infoEdit_->setTextCursor(cursor);
        return;
    }

    // 【読み】行のみ同形異音語を色付け、他の行は通常出力
    if (!line.startsWith("【読み】")) {
        appendText(line);
        return;
    }
    ensureHomographSurfaces();
	appendInfoLogLine(line);

    // カーソルを末尾に移動
    QTextCursor cursor = infoEdit_->textCursor();
    cursor.movePosition(QTextCursor::End);

    // 改行を挿入（appendPlainText 相当）
    cursor.insertText("\n");

    // 「【読み】」プレフィックスを通常色で挿入
    const QString prefix = "【読み】";
    QTextCharFormat normalFmt;
    cursor.insertText(prefix, normalFmt);

    // 残りをスペース区切りで分割して各トークンを判定
    const QString body = line.mid(prefix.length());
    const QStringList tokens = body.split(' ');
    QTextCharFormat highlightFmt;
    highlightFmt.setForeground(QColor("#FF6600"));  // オレンジ

    for (int i = 0; i < tokens.size(); ++i) {
        if (i > 0) cursor.insertText(" ", normalFmt);
        if (m_homographSurfaces.contains(tokens[i]))
            cursor.insertText(tokens[i], highlightFmt);
        else
            cursor.insertText(tokens[i], normalFmt);
    }

    infoEdit_->setTextCursor(cursor);

    // 通常読み上げで確定した原文も外部形態素解析テストへ渡す。
    // 【読み】の本文はMeCabの分かち書き用スペースを含むため、元の文へ戻してから
    // FIFOへ投入する（外部プロセスをチャンクごとに同時起動しない）。
    if (ProfileManager::instance().settings().morphologyTest.isEnabled()) {
        QString morphologyText = body;
        morphologyText.remove(u' ');
        morphologyText.remove(QChar(0x3000));
        morphologyText = morphologyText.trimmed();
        if (!morphologyText.isEmpty())
            enqueueMorphologyTest(morphologyText);
    }
}

void InfoWindow::updateLastLine(const QString& text)
{
    QTextCursor cursor = infoEdit_->textCursor();  // 修正点
    cursor.movePosition(QTextCursor::End);
    cursor.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
    cursor.insertText(text);
}

void InfoWindow::clearText() {
    infoEdit_->clear();
}


void InfoWindow::onMessageTimerTick() {
    QStringList toAppend;
    {
        QMutexLocker locker(&messageMutex);
        int maxPerTick = 5;
        for (int i = 0; i < maxPerTick && !pendingMessages.isEmpty(); ++i)
            toAppend.append(pendingMessages.takeFirst());
        // stop() は削除
    }

    for (const QString& msg : toAppend)
        infoEdit_->appendPlainText(msg);

    // あとで再処理すべきか判断
    if (toAppend.isEmpty()) {
        messageTimer->stop();  // 完全に空なら止める（ここなら安全）
    }
}

void InfoWindow::showEvent(QShowEvent* event) {
	static bool firstTime = true;
	SettingValues& settings = ProfileManager::instance().settings();

    QWidget::showEvent(event);

#if 0
    if (!DictWindow_) {
        DictWindow_ = new DictWindow();
        connect(infoEdit_, &QPlainTextEdit::cursorPositionChanged, this, [this]() {
            QString selectedWord = infoEdit_->textCursor().selectedText();
            DictWindow_->showEntryFor(selectedWord);
        });
        DictWindow_->setWindowFlags(Qt::Window | Qt::Tool);
        DictWindow_->setAttribute(Qt::WA_DontShowOnScreen, true);
        DictWindow_->show();
        DictWindow_->hide();
    }
#endif

    QPoint infoTopLeft = this->frameGeometry().topLeft();
    QSize infoSize = this->size();
    if (!mainWindow_) return;

    int top = this->frameGeometry().bottom() + 40;
    int bottom = mainWindow_->frameGeometry().bottom();
    int dictHeight = bottom - top;

#if 0
    DictWindow_->resize(infoSize.width(), dictHeight);
    DictWindow_->move(infoTopLeft.x(), top);

    DictWindow_->setAttribute(Qt::WA_DontShowOnScreen, false);
    DictWindow_->show();
#endif

    if (firstTime) {
        firstTime = false;

        // ← この中で辞書更新フラグをチェック
        if (settings.oper.needDictIndexRetry) {
            int ret = QMessageBox::question(this,
                tr("辞書の最終更新"),
                tr("前回失敗した辞書の最終更新を今すぐ再実行しますか？"));

            if (ret == QMessageBox::Yes) {
                runDictIndexFinal();
            }
        }
    }
}

void InfoWindow::closeEvent(QCloseEvent* event) {
#if 0
    if (DictWindow_) {
        DictWindow_->close();
        delete DictWindow_;
        DictWindow_ = nullptr;
    }
#endif
    QWidget::closeEvent(event);
}

void InfoWindow::appendMecabLine(const QString& line) {
    QString word = line.section('\t', 0, 0);  // 行頭の語彙を取得（スペース区切り）
    if (word.isEmpty()) return;

    // InfoWindowの全文に既に語彙が含まれていればスキップ
    if (infoEdit_->toPlainText().contains(word)) {
        qDebug() << "[InfoWindow] skip duplicate unknown word:" << word;
        return;
    }
	QTextCursor cursor = infoEdit_->textCursor();
	QTextCharFormat normalFormat;
	normalFormat.setForeground(infoTextColor_);
	normalFormat.setBackground(infoBackgroundColor_);

	QTextCharFormat highlightFormat = normalFormat;
	highlightFormat.setBackground(QColor(Qt::yellow).lighter(160));
	highlightFormat.setForeground(QColor(Qt::black));	// 黄背景では文字色を黒固定（白文字だと見えない）

	QRegularExpression kanjiRegex("[一-龯]");		// 漢字が含まれていたら色を変える 
	bool hasKanji = kanjiRegex.match(word).hasMatch();

	// この関数は先読み解析（MecabParserThread）から非同期に呼ばれるため、
	// 【読み】ブロック（再生に同期した別経路のログ）の途中に割り込んで挿入されることがある。
	// 前後を空行で区切り、専用ラベルを付けて「無関係な先読み未知語ログ」だと一目で分かるようにする。
	cursor.movePosition(QTextCursor::End);
	infoEdit_->setTextCursor(cursor);
	cursor.setCharFormat(normalFormat);
	cursor.insertText("\n");
	cursor.setCharFormat(hasKanji ? highlightFormat : normalFormat);
	cursor.insertText(QStringLiteral("[先読み・未知語] ") + line + "\n");
	// フォーマットを通常に戻す（残留防止）
	cursor.setCharFormat(normalFormat);
	cursor.insertText("\n");
	infoEdit_->setTextCursor(cursor);
    QMutexLocker locker(&messageMutex);
//	cursor.insertText(line + "\n");

//    appendText(line);  // 重複していなければ追記
}

void InfoWindow::enterEvent(QEnterEvent* event) {
    hoverTimer->start(2000);
    QMainWindow::enterEvent(event);
}

void InfoWindow::leaveEvent(QEvent* event) {
    hoverTimer->stop();
    hideTimer->start(1500);
    QWidget::leaveEvent(event);
}

void InfoWindow::resizeEvent(QResizeEvent* event) {
    SettingValues& settings = ProfileManager::instance().settings();
    settings.oper.infoWindowWidth = width();
    settings.oper.infoWindowHeight = height();
    const int margin = 8;
    const int buttonSpacing = 10;

    int right = width() - margin;
    int bottom = height() - margin;

//    dictToggleButton->move(width() - 52, height() - 28);
    dictToggleButton->move(right - 52, bottom - 28);
    fontSizeUpButton->move(right - 52 - 48 - buttonSpacing, bottom - 28);
    fontSizeDownButton->move(right - 52 - 48 * 2 - buttonSpacing * 2, bottom - 28);
    showMainButton->move(right - 52 - 48 * 3 - buttonSpacing * 3, bottom - 28);
//    if (buildLogEdit_->isVisible())
        buildLogEdit_->setGeometry(this->rect());
    QMainWindow::resizeEvent(event);
}

void InfoWindow::moveEvent(QMoveEvent* event) {
    SettingValues& settings = ProfileManager::instance().settings();
    settings.oper.infoWindowX = x();
    settings.oper.infoWindowY = y();
    QMainWindow::moveEvent(event);
}

void InfoWindow::applyWindowTitle(const QString& base) {
    baseWindowTitle_ = base;
    const double total = ApiCostTracker::instance().totalUsd();
    if (total > 0.0) {
        setWindowTitle(QString("%1  [API $%2]").arg(base).arg(total, 0, 'f', 4));
    } else {
        setWindowTitle(base);
    }
}

void InfoWindow::switchToInfoEdit() {
    // ビルド中はビルドログを維持する。ただしビルド完了直後に読み上げを
    // 開始した場合、buildFinished の表示後もスレッド終了処理が一瞬だけ残り、
    // Play通知による切替が捨てられることがある。Play中なら終了後に一度だけ
    // 再試行し、確実に情報ログへ戻す。
    if (m_buildThread && m_buildThread->isRunning()) {
        if (PlayStateManager::instance().getPlayState() == PlayState::Play) {
            connect(m_buildThread, &QThread::finished, this, [this]() {
                if (PlayStateManager::instance().getPlayState() == PlayState::Play)
                    switchToInfoEdit();
            }, Qt::SingleShotConnection);
        }
        return;
    }
    bool isDark = ProfileManager::instance().settings().other.selBackColorBlack;

//    if (isDark) {
//        infoEdit_->setStyleSheet("background-color: black; color: white;");
//    } else {
//        infoEdit_->setStyleSheet("background-color: white; color: black;");
//    }
// InfoWindow::switchToInfoEdit() に追加（styleSheet設定の直後）
	if (isDark) {
		// TextCanvas::setDarkMode() の背景色（#1e1e1e）に合わせる。
		// 以前は純粋な黒（#000000）で、メイン側と微妙に色味が違って見えていた。
		infoEdit_->setStyleSheet("background-color: #1e1e1e; color: white;");
		infoTextColor_ = QColor(Qt::white);
		infoBackgroundColor_ = QColor("#1e1e1e");
	} else {
		infoEdit_->setStyleSheet("background-color: white; color: black;");
		infoTextColor_ = QColor(Qt::black);
		infoBackgroundColor_ = QColor(Qt::white);
	}
    stackedLayout_->setCurrentWidget(infoEdit_);
    applyWindowTitle(tr("解析・情報ログ"));
}

void InfoWindow::switchToBuildLog() {
    bool isDark = ProfileManager::instance().settings().other.selBackColorBlack;

    if (isDark) {
        buildLogEdit_->setStyleSheet("background-color: #222; color: #DDD;");
    } else {
        buildLogEdit_->setStyleSheet("background-color: #EEE; color: black;");
    }
    stackedLayout_->setCurrentWidget(buildLogEdit_);
    applyWindowTitle(tr("辞書ビルドログ"));
    show();
    raise();
    activateWindow();
    QApplication::processEvents();
}

void InfoWindow::appendBuildLogLine(const QString& line) {
    if (line.startsWith('\r')) {
        // \r プレフィックス付き → 直前も\r行の場合のみ上書き（重要メッセージを消さない）
        QString progress = line.mid(1);
        if (buildLogLastWasCr_) {
            QTextCursor cursor(buildLogEdit_->document());
            cursor.movePosition(QTextCursor::End);
            cursor.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
            cursor.removeSelectedText();
            cursor.insertText(progress);
        } else {
            buildLogEdit_->appendLine(progress);
        }
        buildLogLastWasCr_ = true;
    } else {
        buildLogEdit_->appendLine(line);
        buildLogLastWasCr_ = false;
    }
    QScrollBar* bar = buildLogEdit_->verticalScrollBar();
    bar->setValue(bar->maximum());
}

void InfoWindow::adjustFontSize(int delta) {
    int currentSize = infoEdit_->font().pointSize();
    int newSize = std::clamp(currentSize + delta, 8, 48);

    QFont font = infoEdit_->font();
    font.setPointSize(newSize);
    infoEdit_->setFont(font);
    buildLogEdit_->setFont(font);
}

void InfoWindow::wheelEvent(QWheelEvent* event)
{
    if (event->modifiers() & Qt::ControlModifier) {
        int delta = event->angleDelta().y();
        if (delta > 0)
            adjustFontSize(+1);
        else if (delta < 0)
            adjustFontSize(-1);

        event->accept();
        return;
    }

    QMainWindow::wheelEvent(event);  // 通常処理
}


#if 0
void InfoWindow::onRequestBuildDictionary()
{
    // Mecab辞書ビルドをこのスレッド（InfoWindowのスレッド）で実行
//    if (!buildManager_) {
//        buildManager_ = new BuildSysDicThread(this);  // 事前に BuildSysDic を保持しておく方式でもOK
//    }

// 通常ビルド（初回）
	auto* buildThread = new BuildSysDicThread(this);
	connect(buildThread, &BuildSysDicThread::logMessage, this, &InfoWindow::appendBuildLogLine);
	connect(buildThread, &BuildSysDicThread::buildFinished, this, [=](bool ok) {
		SettingValues& settings = ProfileManager::instance().settings();
		buildThread->deleteLater();
		if (ok) settings.oper.needDictIndexRetry = false;
	});
	buildThread->setFullBuild(true);  // 初回 or ユーザー要求
	buildThread->start();
}
#endif

void InfoWindow::runDictIndexFinal()
{
    // 呼び出し元（起動時の自動リトライ提案等）によっては未アンロードのことがあるため、
    // ここでも保険としてロック解除を確認しておく。
    if (MecabDllWrapper::instance().isLoaded()) {
        MecabDllWrapper::instance().unload();
    }
    if (VoiceVoxCoreWrapper::instance().isLoaded()) {
        VoiceVoxCoreWrapper::instance().unloadLibrary();
    }
    switchToBuildLog();
    auto* buildThread = new BuildSysDicThread(this);
    buildThread->setFinalIndexOnly(true);
    const QDateTime startTime = QDateTime::currentDateTime();
    connect(buildThread, &BuildSysDicThread::logMessage,
            this, &InfoWindow::appendBuildLogLine);
    connect(buildThread, &BuildSysDicThread::buildFinished, this, [=](bool ok) {
        buildThread->deleteLater();
        // 上で unload した MeCab DLL を成否に関わらず再ロードして利用可能に戻す
        MecabDllWrapper::instance().load("libmecab64.dll");
        auto& settings = ProfileManager::instance().settings();
        const QDateTime endTime = QDateTime::currentDateTime();
        const QString timestamp = endTime.toString("yyyy-MM-dd HH:mm:ss");
        const qint64 elapsedSec = startTime.secsTo(endTime);
        const QString elapsedStr = QString("%1分%2秒").arg(elapsedSec / 60).arg(elapsedSec % 60);
        if (ok) {
            settings.oper.needDictIndexRetry = false;
            ProfileManager::instance().save();
            appendText(QString("✅ 辞書更新完了。VoiceVoxを読み込みます... [%1] (所要時間: %2)").arg(timestamp, elapsedStr));
            QTimer::singleShot(0, this, [] {
                VoiceVoxCoreWrapper::instance().loadLibrary();
            });
        } else {
            appendText(QString("❌ 辞書更新失敗。アプリを終了してからVoiceVoxも停止し、再起動してください。 [%1] (所要時間: %2)").arg(timestamp, elapsedStr));
        }
    });
    buildThread->start();
}

void InfoWindow::timerEvent(QTimerEvent* event) {
    QStringList logs = logQueue.fetchAll();
    for (const QString& line : logs) {
        if (line.startsWith('\r')) {
            // \r プレフィックス付き = プロセスの \r 上書き行 → 最終行を置き換え
            QString progress = line.mid(1);
            QTextCursor cursor(buildLogEdit_->document());
            cursor.movePosition(QTextCursor::End);
            cursor.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
            cursor.removeSelectedText();
            cursor.insertText(progress);
            QScrollBar* bar = buildLogEdit_->verticalScrollBar();
            bar->setValue(bar->maximum());
        } else if (line.startsWith("【読み】") || line.startsWith("  MeCab:")
                || line.startsWith("  VoiceVox:") || line.startsWith("  DB補正:")
                || line.startsWith("  Juman++:") || line.startsWith("  最終読み:")
                || line.startsWith("  境界補正") || line.startsWith("  Juman++fix:")
                || line.startsWith("  Juman++skip:") || line.startsWith("  境界補正skip:")
                || line.startsWith("  Juman++raw:")
                || line.startsWith("[DB補正]") || line.startsWith("[DB補正/")
                || line.startsWith("[要確認]") || line.startsWith("[AlignMISS]")
                || line.startsWith("[未知語]")) {
            // 読みログ・DB補正・アライメントエラーは infoEdit_ に出力（【読み】は色付き）
            appendReadingLogLine(line);
        } else {
            // 通常ログ行はビルドログに追記
            buildLogEdit_->appendPlainText(line);
            QScrollBar* bar = buildLogEdit_->verticalScrollBar();
            bar->setValue(bar->maximum());
        }
    }
}

#else

#include "MainWindow.h"
#include "InfoWindow.h"
#include "DictWindow.h"
#include "profilemanager.h"
#include "ApiCostTracker.h"
#include <QApplication>

void InfoWindow::applyWindowTitle(const QString& base) {
    baseWindowTitle_ = base;
    const double total = ApiCostTracker::instance().totalUsd();
    if (total > 0.0) {
        setWindowTitle(QString("%1  [API $%2]").arg(base).arg(total, 0, 'f', 4));
    } else {
        setWindowTitle(base);
    }
}

InfoWindow::InfoWindow(MainWindow* mainWindow)
    : QMainWindow(nullptr), mainWindow_(mainWindow)
{   const SettingValues& settings = ProfileManager::instance().settings();

    infoEdit_ = new QPlainTextEdit(this);
    infoEdit_->setReadOnly(true);
    setCentralWidget(infoEdit_);
	applyWindowTitle(QString::fromUtf8("インフォメーション"));

	// APIコスト累計が更新されるたびにタイトル末尾を更新
	connect(&ApiCostTracker::instance(), &ApiCostTracker::totalUpdated, this,
	        [this](double /*total*/, double /*lastCall*/) { applyWindowTitle(baseWindowTitle_); });

    if (!settings.oper.infoWindowGeo.isEmpty()) {
        restoreGeometry(settings.oper.infoWindowGeo);
    } else {
        // 初回: 画面高さの 80% でキャップ
        QScreen* screen = QGuiApplication::primaryScreen();
        int maxH = screen ? screen->availableGeometry().height() * 80 / 100 : 800;
        resize(settings.oper.infoWindowWidth,
               std::min(settings.oper.infoWindowHeight, maxH));
    }

   // setWindowTitle("インフォメーション");
//    DictWindow_ = new DictWindow();

//    connect(infoEdit_, &QPlainTextEdit::cursorPositionChanged, this, [this]() {
//        QString selectedWord = infoEdit_->textCursor().selectedText();
//        DictWindow_->showEntryFor(selectedWord);
//    });
// InfoWindow::InfoWindow() コンストラクタ内

	dictToggleButton = new QToolButton(this);
	dictToggleButton->setText("辞書");
	dictToggleButton->setToolTip("辞書ウインドウの表示/非表示");
	dictToggleButton->resize(48, 24);
	dictToggleButton->move(width() - 52, height() - 28);  // 右下配置（余白4px）

	dictToggleButton->hide();  // 初期は非表示
	hoverTimer = new QTimer(this);
	hoverTimer->setSingleShot(true);
	connect(hoverTimer, &QTimer::timeout, this, [=]() {
		dictToggleButton->show();
	});

	hideTimer = new QTimer(this);
	hideTimer->setSingleShot(true);
	connect(hideTimer, &QTimer::timeout, this, [=]() {
		dictToggleButton->hide();
	});

	connect(dictToggleButton, &QToolButton::clicked, this, [=]() {
		if (!DictWindow_)
			return;

		if (!DictWindow_->isVisible()) {
			// 非表示 → 表示して前面に出す
			DictWindow_->show();
			DictWindow_->raise();
			DictWindow_->activateWindow();
			return;
		}
		else
		{	DictWindow_->hide();
		}
	});

}

void InfoWindow::appendText(const QString& text) {
    infoEdit_->appendPlainText(text);
}

void InfoWindow::clearText() {
    infoEdit_->clear();
}

#if 1
void InfoWindow::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);

    if (!DictWindow_) {
        DictWindow_ = new DictWindow();
		connect(infoEdit_, &QPlainTextEdit::cursorPositionChanged, this, [this]() {
			QString selectedWord = infoEdit_->textCursor().selectedText();
			DictWindow_->showEntryFor(selectedWord);
		});
        DictWindow_->setWindowFlags(Qt::Window | Qt::Tool);
        DictWindow_->setAttribute(Qt::WA_DontShowOnScreen, true);  // 初期ちらつき防止
        DictWindow_->show();  // サイズ計算用に一旦表示
        DictWindow_->hide();
    }

    // --- 表示位置とサイズ調整 ---
    QPoint infoTopLeft = this->frameGeometry().topLeft();
    QSize infoSize = this->size();

    // メインウィンドウの bottom を取得
//    QWidget* mainWin = this->parentWidget();  // InfoWindowの親がMainWindow
    if (!mainWindow_) return;

    int top = this->frameGeometry().bottom() + 40;
    int bottom = mainWindow_->frameGeometry().bottom();
    int dictHeight = bottom - top;

    DictWindow_->resize(infoSize.width(), dictHeight);
    DictWindow_->move(infoTopLeft.x(), top);

    DictWindow_->setAttribute(Qt::WA_DontShowOnScreen, false);
    DictWindow_->show();
}

#else
void InfoWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);

    if (!DictWindow_) {
        DictWindow_ = new DictWindow();
//		DictWindow_->setAttribute(Qt::WA_DontShowOnScreen, true);  // 表示しない状態で move
//		DictWindow_->hide();      // 非表示（既に生成済みのとき）
//		infoWindow->setWindowFlags(Qt::Window | Qt::Tool);  // 独立した外部ウインドウ
    }
	DictWindow_->resize(300, 300);  // 任意サイズ

    // 表示位置を infoWindow の下にずらして表示
    QPoint below = this->geometry().bottomLeft();
	DictWindow_->move(below.x(), below.y() + 6);

	DictWindow_->setAttribute(Qt::WA_DontShowOnScreen, false); // 表示許可
    DictWindow_->show();
}
#endif

void InfoWindow::closeEvent(QCloseEvent* event) {
    // ジオメトリを保存
    ProfileManager::instance().settings().oper.infoWindowGeo = saveGeometry();

    // ビルドスレッドを中断して終了を待つ（削除済みオブジェクトへのシグナル防止）
    if (m_buildThread && m_buildThread->isRunning()) {
        m_buildThread->requestAbort();
        m_buildThread->wait(5000);
    }

    if (DictWindow_) {
        DictWindow_->close();
        delete DictWindow_;
        DictWindow_ = nullptr;
    }
    QWidget::closeEvent(event);
}

void InfoWindow::appendMecabLine(const QString& line) {
    infoEdit_->appendPlainText(line);
}

void InfoWindow::enterEvent(QEnterEvent* event)
{
    hoverTimer->start(2000);
    QMainWindow::enterEvent(event);  // QWidget → QMainWindow にも合わせて修正
}

void InfoWindow::leaveEvent(QEvent* event) {
    hoverTimer->stop();
    hideTimer->start(1500);  // 1.5秒後にボタン非表示
    QWidget::leaveEvent(event);
}

void InfoWindow::resizeEvent(QResizeEvent* event) {
   SettingValues& settings = ProfileManager::instance().settings();

    dictToggleButton->move(width() - 52, height() - 28);  // 再配置
	settings.oper.infoWindowWidth = width();
	settings.oper.infoWindowHeight = height();
    QMainWindow::resizeEvent(event);
}
#endif


QStringList searchCsvDictionaries(const QString& word, std::function<void(const QString&)> log = {})
{	const SettingValues& settings = ProfileManager::instance().settings();
	QStringList matchedLines;
	QStringList result;

	if ((settings.mecab.systemDictionaryBuildFolder+"seed").isEmpty())
		return matchedLines;

	QDir dir(settings.mecab.systemDictionaryBuildFolder+"/seed");
	QStringList files = dir.entryList(QStringList() << "*.csv", QDir::Files);

	for (const QString& file : files) {
		QString fullPath = dir.absoluteFilePath(file);
		QFile f(fullPath);
		if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
			continue;

		QTextStream in(&f);		// UTF-8 は Qt6 でデフォルトなので setEncoding は不要
		int lineNumber = 0;
		bool headerPrinted = false;

		while (!in.atEnd()) {
			QString line = in.readLine();
			lineNumber++;

			QString vocab = line.section(',', 0, 0).trimmed();
			if (vocab == word) {
				if (!headerPrinted) {
					matchedLines << QString("%1").arg(fullPath);
//					result.append(matchedLines);
					if (log) log(QString("%1").arg(fullPath));  // リアルタイム出力
					headerPrinted = true;
				}
				matchedLines << QString("[%1] %2").arg(lineNumber).arg(line);
//				result.append(matchedLines);
				if (log) log(QString("[%1] %2").arg(lineNumber).arg(line));  // リアルタイム出力
			}
		}
	}
	return matchedLines;
}


bool InfoWindow::formatCheckLine(QString lineText)
{
    lineText = lineText.trimmed();

    if (lineText.isEmpty())
        return false;

    if (lineText == "EOS")
        return true;

    if (lineText.startsWith(' '))
        return false;

    int idxTab = lineText.indexOf('\t');
    if (idxTab < 0 || idxTab == lineText.length() - 1)
        return false;

    if (lineText.count('\t') != 1)
        return false;

    QString csvPart = lineText.mid(idxTab + 1);
    // ✅ 空列があるかどうかチェック
    if (csvPart.contains(",,"))
        return false;

    int commaCount = csvPart.count(',');

    // 未定義語（例: 名詞,一般,*,*,*,*,*）
    if (commaCount == 6 && csvPart.startsWith("名詞,一般,*,*,*,*,*"))
        return true;

    // MeCab旧形式（カンマ10個以上）
    if (commaCount >= 10 && commaCount <= 12)
        return true;

    // VoiceVox拡張形式（カンマ13個以上）
    if (commaCount >= 13)
        return true;

    return false;
}

bool InfoWindow::formatCheck(QString selected_text)
{	QString text = selected_text;
	text.replace( "\u2029", "\n" );            // 文字列中の改行削除

	QStringList lines = text.split('\n', Qt::SkipEmptyParts);
    if (lines.isEmpty())
        return false;

    for (const QString& line : lines) {
        if (!formatCheckLine(line))
            return false;
    }

    return lines.last().trimmed() == "EOS";
}


namespace {
// QTextEdit/QPlainTextEdit::createStandardContextMenu() が生成する標準項目
// （元に戻す/やり直し/切り取り/コピー/貼り付け/削除/すべて選択）は、Qtの翻訳ファイル
// （qt_ja.qm）を読み込んでいないため既定では英語表示のまま。他の自前追加項目は日本語な
// ので混在してしまう。翻訳ファイルに依存せず、生成済みactionのテキストだけを差し替えて
// 統一する（enabled状態やshortcut・接続はcreateStandardContextMenu()のものをそのまま使う）。
void localizeStandardContextMenu(QMenu* menu)
{
    static const QHash<QString, QString> kJaLabels = {
        { QStringLiteral("undo"),       InfoWindow::tr("元に戻す") },
        { QStringLiteral("redo"),       InfoWindow::tr("やり直し") },
        { QStringLiteral("cut"),        InfoWindow::tr("切り取り") },
        { QStringLiteral("copy"),       InfoWindow::tr("コピー") },
        { QStringLiteral("paste"),      InfoWindow::tr("貼り付け") },
        { QStringLiteral("delete"),     InfoWindow::tr("削除") },
        { QStringLiteral("select all"), InfoWindow::tr("すべて選択") },
    };
    for (QAction* act : menu->actions()) {
        if (act->isSeparator() || act->menu()) continue;
        // createStandardContextMenu() の項目は "&Copy\tCtrl+C" のようにタブ区切りで
        // ショートカット文字列が付加されている。タブより前だけを判定キーにする
        // （そのままだと "copy\tctrl+c" になり一致しなかったバグの修正）。
        QString text = act->text();
        const int tabIdx = text.indexOf(QLatin1Char('\t'));
        const QString shortcutSuffix = tabIdx >= 0 ? text.mid(tabIdx) : QString();
        QString key = tabIdx >= 0 ? text.left(tabIdx) : text;
        key.remove('&');
        key = key.trimmed().toLower();
        const auto it = kJaLabels.find(key);
        if (it != kJaLabels.end()) act->setText(it.value() + shortcutSuffix);
    }
}

// ポップアップメニューの配色を「テキスト背景色 黒」設定に連動させる
// （TextCanvas.cpp の同名ヘルパーと同じ理由。以前は背景色未指定でOS既定のままだった）。
QString popupMenuStyleSheet(bool dark)
{
    if (dark) {
        return QStringLiteral(
            "QMenu { background-color: #2b2b2b; color: #e0e0e0; border: 1px solid #808080; }"
            "QMenu::item:selected { background-color: #3a6ea5; }"
            "QMenu::separator { height: 1px; background: #555555; margin: 4px 6px; }");
    }
    return QStringLiteral(
        "QMenu { background-color: #f5f5f5; color: #202020; border: 1px solid #a0a0a0; }"
        "QMenu::item:selected { background-color: #3a6ea5; color: #ffffff; }"
        "QMenu::separator { height: 1px; background: #c0c0c0; margin: 4px 6px; }");
}
} // namespace

void InfoWindow::contextMenuEvent(QContextMenuEvent* event)
{
    QMenu* menu = infoEdit_->createStandardContextMenu();  // 標準メニューを取得
    localizeStandardContextMenu(menu);  // 標準項目のラベルを日本語に統一
    menu->setStyleSheet(popupMenuStyleSheet(ProfileManager::instance().settings().other.selBackColorBlack));

    menu->addSeparator();  // 標準項目の下に区切り線

    // 「検索」メニューを追加
    QAction* findAction = menu->addAction(tr("検索") + "\tCtrl+F");
    connect(findAction, &QAction::triggered, this, &InfoWindow::onFindRequested);
    if (!lastSearchQuery_.isEmpty()) {
        QAction* findNextAction = menu->addAction(tr("次を検索") + QStringLiteral("「%1」").arg(lastSearchQuery_) + "\tF3");
        connect(findNextAction, &QAction::triggered, this, [this]() { findNext(lastSearchQuery_, true); });
    }
    menu->addSeparator();

    // 「CSV辞書検索」メニューを追加
    QAction* searchAction = menu->addAction(tr("CSV辞書検索"));
	connect(searchAction, &QAction::triggered, this, [this]() {
		QString selectedText = infoEdit_->textCursor().selectedText().trimmed();
		if (!selectedText.isEmpty()) {
			appendText(QStringLiteral("【辞書検索】%1：").arg(selectedText));
			infoEdit_->viewport()->update();
			QCoreApplication::processEvents();  // 表示を即反映

				// 非同期検索
			{
				QPointer<InfoWindow> guard(this);
				QtConcurrent::run([guard, selectedText]() {
					QStringList results;
					auto log = [guard](const QString& s) {
						if (guard) QMetaObject::invokeMethod(guard.data(), [guard, s]() { if (guard) guard->appendText(s); });
					};
					results = searchCsvDictionaries(selectedText, log);

					if (guard) QMetaObject::invokeMethod(guard.data(), [guard, selectedText]() {
						if (!guard) return;
						guard->appendText(QStringLiteral("【辞書検索】%1：終了").arg(selectedText));
						guard->appendText("");
					});
				});
			}
/*			if (!results.isEmpty()) {
				for (const QString& line : results) {
					appendText(line);
				}
			}
			appendText(QStringLiteral("【辞書検索】%1：終了").arg(selectedText));  // 重複していなければ追記
			QThread::msleep(100);  // ← これを入れると見える可能性あり（イベントループに隙間）
			infoEdit_->viewport()->update();	// 明示的に再描画リクエスト
			QCoreApplication::processEvents();  // ← 強制的に表示更新
*/
		}
	});
    QAction* addCorpusAction = menu->addAction(tr("コーパス追記"));
    QAction* tagJumpAction = menu->addAction(tr("タグジャンプ"));
	menu->addSeparator();
	QMenu* correctionDbMenu = menu->addMenu(tr("補正DB"));
	QAction* exportSharedDbAction = correctionDbMenu->addAction(tr("エクスポート（共有用DB）"));
	connect(exportSharedDbAction, &QAction::triggered, this, &InfoWindow::exportSharedCorrectionDb);
	QAction* importSharedDbAction = correctionDbMenu->addAction(tr("インポート（新規ルールのみ）"));
	connect(importSharedDbAction, &QAction::triggered, this, &InfoWindow::importSharedCorrectionDb);
	QAction* auditSharedDbAction = correctionDbMenu->addAction(tr("インポート前に監査"));
	connect(auditSharedDbAction, &QAction::triggered, this, &InfoWindow::auditSharedCorrectionDb);
    QAction* dictBuildAction = menu->addAction(tr("辞書ビルド"));
    dictBuildAction->setEnabled(!(m_buildThread && m_buildThread->isRunning()));
    dictBuildAction->setToolTip(tr("Ctrl+Alt を押しながら選択すると corpus_large を強制フルリビルドします"));
    menu->setToolTipsVisible(true);
    connect(dictBuildAction, &QAction::triggered, this, &InfoWindow::onDictBuildTriggered);
	execMenuSafely(menu, event->globalPos());
    delete menu;
}


void InfoWindow::jumpToTagFromCursor()
{
    QTextCursor cursor = infoEdit_->textCursor();
    int currentLine = cursor.blockNumber();
    QStringList lines = infoEdit_->toPlainText().split('\n');

    if (currentLine < 0 || currentLine >= lines.size())
        return;

    // ① 現在行の [数字] を抽出（ジャンプ先行番号）
    QRegularExpression lineNumRegex(R"(^\[(\d+)\])");
    QRegularExpressionMatch match = lineNumRegex.match(lines[currentLine]);
    if (!match.hasMatch()) {
        QApplication::beep();
        return;
    }

    QString lineNumber = match.captured(1);

    // ② 上方向にファイルパス（拡張子 .csv を含む行）を探す
    QString filePath;
    for (int i = currentLine - 1; i >= 0; --i) {
        QString line = lines[i].trimmed();
        if (line.endsWith(".csv", Qt::CaseInsensitive) && QFile::exists(line)) {
            filePath = line;
            break;
        }
    }

    if (filePath.isEmpty()) {
        QApplication::beep();
        return;
    }

    // ③ iniファイルからエディタパスとコマンド取得
    SettingValues& settings = ProfileManager::instance().settings();
//    QSettings ini("qtMecabon2.ini", QSettings::IniFormat);
//    QString editorPath = ini.value("other/editorPath").toString();
//    QString cmdTemplate = ini.value("other/editorTagjumpCommand").toString();  // e.g., -n%l %f
    QString editorPath = settings.other.editorPath;
    QString cmdTemplate = settings.other.editorTagjumpCommand;  // e.g., -n%l %f

    if (editorPath.isEmpty() || cmdTemplate.isEmpty())
        return;

    // ④ %l → 行番号, %f → ファイルパスに置換
    QString commandLine = cmdTemplate;
    commandLine.replace("%l", lineNumber);
    commandLine.replace("%f", QString("\"%1\"").arg(filePath));

    // ⑤ 外部プロセス起動
    QProcess::startDetached(QString("\"%1\" %2").arg(editorPath, commandLine));
}

void InfoWindow::exportSharedCorrectionDb()
{
	const QString sourcePath = ProfileManager::contextReadingDbPath();
	QString outputPath = QFileDialog::getSaveFileName(
		this, tr("共有用補正DBを書き出す"),
		QCoreApplication::applicationDirPath() + QStringLiteral("/context_reading_shared.sqlite"),
		tr("SQLite DB (*.sqlite *.db)"));
	if (outputPath.isEmpty()) return;
	if (!outputPath.endsWith(QStringLiteral(".sqlite"), Qt::CaseInsensitive)
		&& !outputPath.endsWith(QStringLiteral(".db"), Qt::CaseInsensitive))
		outputPath += QStringLiteral(".sqlite");

	SharedCorrectionDbResult result;
	if (!SharedCorrectionDb::exportDistributable(sourcePath, outputPath, &result)) {
		QMessageBox::critical(this, tr("共有用補正DB"),
			tr("書き出しに失敗しました。\n%1").arg(result.error));
		return;
	}
	QMessageBox::information(this, tr("共有用補正DB"),
		tr("原文を含まない共有DBを書き出し、監査に合格しました。\n\n"
		   "語彙読み: %1件\n文脈条件: %2件\n統計: %3件\n\nDB: %4\n語彙一覧: %5")
			.arg(result.readingCount).arg(result.linkCount)
			.arg(result.statisticsCount).arg(outputPath, result.listPath));
}

void InfoWindow::auditSharedCorrectionDb()
{
	const QString inputPath = QFileDialog::getOpenFileName(
		this, tr("共有用補正DBを監査する"), QCoreApplication::applicationDirPath(),
		tr("SQLite DB (*.sqlite *.db)"));
	if (inputPath.isEmpty()) return;

	SharedCorrectionDbResult result;
	if (!SharedCorrectionDb::auditDistributable(inputPath, &result)) {
		QMessageBox::critical(this, tr("補正DBの監査"),
			tr("共有用DBとして取り込めません。\n%1").arg(result.error));
		return;
	}
	QMessageBox::information(this, tr("補正DBの監査"),
		tr("共有用DBの監査に合格しました。\n\n"
		   "語彙読み: %1件\n文脈条件: %2件\n統計: %3件\n\n%4")
			.arg(result.readingCount).arg(result.linkCount)
			.arg(result.statisticsCount).arg(inputPath));
}

void InfoWindow::importSharedCorrectionDb()
{
	const QString inputPath = QFileDialog::getOpenFileName(
		this, tr("共有用補正DBをインポートする"), QCoreApplication::applicationDirPath(),
		tr("SQLite DB (*.sqlite *.db)"));
	if (inputPath.isEmpty()) return;

	SharedCorrectionDbResult auditResult;
	if (!SharedCorrectionDb::auditDistributable(inputPath, &auditResult)) {
		QMessageBox::critical(this, tr("補正DBのインポート"),
			tr("共有用DBとして取り込めません。\n%1").arg(auditResult.error));
		return;
	}
	if (QMessageBox::question(this, tr("補正DBのインポート"),
		tr("共有DBの監査に合格しました。\n\n"
		   "語彙読み: %1件\n文脈条件: %2件\n\n"
		   "ローカルに存在しない語彙＋読みだけを追加します。\n"
		   "既存ルールと条件は上書きしません。続行しますか？")
			.arg(auditResult.readingCount).arg(auditResult.linkCount),
		QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
		return;

	const QString localPath = ProfileManager::contextReadingDbPath();
	const QString backupPath = localPath + QStringLiteral(".bak_before_shared_import_")
		+ QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
	if (!QFile::copy(localPath, backupPath)) {
		QMessageBox::critical(this, tr("補正DBのインポート"),
			tr("インポート前バックアップを作成できません。\n%1").arg(backupPath));
		return;
	}

	SharedCorrectionDbResult result;
	if (!SharedCorrectionDb::importNewRules(inputPath, localPath, &result)) {
		QMessageBox::critical(this, tr("補正DBのインポート"),
			tr("インポートに失敗しました。\n%1\n\nバックアップ: %2")
				.arg(result.error, backupPath));
		return;
	}
	QMessageBox::information(this, tr("補正DBのインポート"),
		tr("インポートが完了しました。\n\n"
		   "新規追加: %1件\n既存を維持: %2件\n\n"
		   "補正DBを再読込するため、アプリを再起動してください。\n"
		   "バックアップ: %3")
			.arg(result.importedCount).arg(result.keptLocalCount).arg(backupPath));
}


void InfoWindow::onFindRequested()
{
    // Ctrl+F でトグル：表示中なら閉じる、非表示なら開いてフォーカス（毎回消えないように）
    if (searchBarWidget_->isVisible()) {
        searchBarWidget_->hide();
        infoEdit_->setFocus();
        return;
    }
    searchBarWidget_->show();
    if (!lastSearchQuery_.isEmpty())
        searchComboBox_->setCurrentText(lastSearchQuery_);
    searchComboBox_->lineEdit()->selectAll();
    searchComboBox_->setFocus();
}

void InfoWindow::addSearchHistory(const QString& text)
{
    if (text.isEmpty()) return;
    int idx = searchComboBox_->findText(text);
    if (idx >= 0)
        searchComboBox_->removeItem(idx);
    searchComboBox_->insertItem(0, text);
    searchComboBox_->setCurrentIndex(0);
}

// infoEdit_にインストールしたイベントフィルタ：Pause中のKey_Up/DownはTextCanvasの
// 再生履歴ナビと同じ動作にする。InfoWindowはMainWindowとは別のトップレベル
// ウィンドウなので、infoEdit_がOSキーボードフォーカスを持っている間はキー入力が
// TextCanvasまで届かず、素のQPlainTextEditの上下カーソル移動として消費されて
// しまい、TextCanvas側の反転表示だけが全く動かないように見える不具合があった。
bool InfoWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == infoEdit_ && event->type() == QEvent::KeyPress) {
        QKeyEvent* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Up || ke->key() == Qt::Key_Down) {
            TextCanvas* canvas = (mainWindow_ && mainWindow_->getEditor()) ? mainWindow_->getEditor()->canvas : nullptr;
            // ★ 以前はPlayState::Pause時のみ転送していたが、Play中にKey_Upで自動Pause+
            // 前文ナビする機能を追加した際、InfoWindow側(infoEdit_)がフォーカスを
            // 持っているとキーがTextCanvasまで届かず機能しない不具合があった。
            // 判定をTextCanvas::historyNavigateOnKey()に一本化し、Pause/Play両方の
            // ケースをTextCanvas側のキー処理と同じロジックで扱う。
            if (canvas && canvas->historyNavigateOnKey(ke->key() == Qt::Key_Up ? -1 : +1)) {
                return true;  // QPlainTextEditの通常カーソル移動を抑止
            }
        } else if (ke->key() == Qt::Key_Right) {
            // ★ Pause中、Up/Down履歴ナビや編集で今の位置を見失った際にPauseした瞬間の
            // 反転位置へピンポイントで戻る機能（TextCanvas::returnToPausedPosition）を
            // InfoWindow側にフォーカスがあっても使えるようにする。
            TextCanvas* canvas = (mainWindow_ && mainWindow_->getEditor()) ? mainWindow_->getEditor()->canvas : nullptr;
            if (canvas && canvas->returnToPausedPosition()) {
                return true;
            }
        } else if (ke->key() == Qt::Key_Insert && (ke->modifiers() & Qt::ControlModifier)) {
            // ★ TextCanvas側のCtrl+Ins誤読レポートショートカット(Qt::WindowShortcut)は
            // 別のトップレベルウィンドウであるInfoWindowにフォーカスがある間は届かず、
            // 素のQPlainTextEditが標準のCtrl+Ins=コピー動作として消費してしまい
            // （選択なしのため警告音のみ鳴る）誤読レポートが出せない不具合があった。
            // フォーカスをTextCanvasへ戻したうえで直接呼び出す。
            TextCanvas* canvas = (mainWindow_ && mainWindow_->getEditor()) ? mainWindow_->getEditor()->canvas : nullptr;
            if (canvas) {
                canvas->setFocus();
                canvas->exportMisreadReport();
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

// Pause中の履歴ナビ（TextCanvas::selectByOriginalText連動）用：
// 指定チャンクのoriginalTextに一致する「【読み】xxx」ヘッダー行を末尾側（最新側）
// から検索し、見つかればそこへスクロールする。setFocus()は呼ばない
// （テキストキャンバス側のカーソル操作フォーカスを奪わないため）。
void InfoWindow::scrollToReadingBlock(const QString& originalText, int skipFromEnd)
{
    if (originalText.isEmpty()) return;
    const QString header = QStringLiteral("【読み】") + originalText;
    QTextDocument* doc = infoEdit_->document();
    int remaining = skipFromEnd;
    for (QTextBlock block = doc->lastBlock(); block.isValid(); block = block.previous()) {
        if (block.text() == header) {
            if (remaining > 0) { --remaining; continue; }
            QTextCursor cursor(block);
            infoEdit_->setTextCursor(cursor);
            infoEdit_->centerCursor();
            return;
        }
    }
}

void InfoWindow::findNext(const QString& query, bool forward)
{
    if (query.isEmpty()) {
        QApplication::beep();
        return;
    }

    QTextDocument::FindFlags flags;
    if (!forward)
        flags |= QTextDocument::FindBackward;

    bool found = infoEdit_->find(query, flags);
    if (!found) {
        // 末尾（または先頭）まで到達したので反対側から再検索（折り返し）
        QTextCursor cur = infoEdit_->textCursor();
        cur.movePosition(forward ? QTextCursor::Start : QTextCursor::End);
        infoEdit_->setTextCursor(cur);
        found = infoEdit_->find(query, flags);
    }

    if (!found)
        QApplication::beep();
}

// [未知語] 行に手動で追記された読みを ai_output_dict.csv に登録する。
// AnalysisThread::writeDictLine() と同じロックファイル・同じCSVフォーマットで追記する。
static bool appendAiOutputDictLine(const QString& word, const QString& reading)
{
    const QString path = ProfileManager::aiOutputDictPath();
    QLockFile lockFile(path + ".lock");
    lockFile.setStaleLockTime(30000);
    if (!lockFile.tryLock(5000)) return false;

    QFile f(path);
    if (!f.open(QIODevice::Append | QIODevice::Text)) {
        lockFile.unlock();
        return false;
    }
    QTextStream out(&f);
    out << QString("%1,1285,1285,7000,名詞,一般,*,*,*,*,%1,%2,*,*,*").arg(word, reading) << Qt::endl;
    f.close();
    lockFile.unlock();
    return true;
}

void InfoWindow::onTextContextMenuRequested(const QPoint& pos)
{
    QMenu* menu = infoEdit_->createStandardContextMenu();
    localizeStandardContextMenu(menu);  // 標準項目のラベルを日本語に統一
    menu->setStyleSheet(popupMenuStyleSheet(ProfileManager::instance().settings().other.selBackColorBlack));
    menu->addSeparator();
    QString selectedText = infoEdit_->textCursor().selectedText().trimmed();
    QAction* findAction = menu->addAction(tr("検索") + "\tCtrl+F");
    connect(findAction, &QAction::triggered, this, &InfoWindow::onFindRequested);
    if (!lastSearchQuery_.isEmpty()) {
        QAction* findNextAction = menu->addAction(tr("次を検索") + QStringLiteral("「%1」").arg(lastSearchQuery_) + "\tF3");
        connect(findNextAction, &QAction::triggered, this, [this]() { findNext(lastSearchQuery_, true); });
    }
    menu->addSeparator();

	SettingValues& popupSettings = ProfileManager::instance().settings();
	QString logFileLabel = tr("情報ログをファイル出力");
	if (!popupSettings.other.infoLogFilePath.isEmpty())
		logFileLabel += QStringLiteral("（%1）").arg(QFileInfo(popupSettings.other.infoLogFilePath).fileName());
	QAction* infoLogFileAction = menu->addAction(logFileLabel);
	infoLogFileAction->setCheckable(true);
	infoLogFileAction->setChecked(popupSettings.other.infoLogFileEnabled);
	infoLogFileAction->setToolTip(tr("ONにすると保存先を選択して追記を開始します。OFFにすると停止します。"));
	connect(infoLogFileAction, &QAction::toggled, this,
		[this, infoLogFileAction](bool enabled) {
			SettingValues& settings = ProfileManager::instance().settings();
			if (!enabled) {
				settings.other.infoLogFileEnabled = false;
				closeInfoLogFile();
				ProfileManager::instance().save();
				appendText(tr("[情報ログ] ファイル出力を停止しました"));
				return;
			}

			QString initialPath = settings.other.infoLogFilePath;
			if (initialPath.isEmpty()) initialPath = defaultInfoLogPath();
			QString path = QFileDialog::getSaveFileName(
				this, tr("情報ログの出力ファイル"), initialPath,
				tr("テキストファイル (*.txt);;すべてのファイル (*)"));
			if (path.isEmpty()) {
				QSignalBlocker blocker(infoLogFileAction);
				infoLogFileAction->setChecked(false);
				settings.other.infoLogFileEnabled = false;
				return;
			}
			if (!openInfoLogFile(path)) {
				QSignalBlocker blocker(infoLogFileAction);
				infoLogFileAction->setChecked(false);
				settings.other.infoLogFileEnabled = false;
				QMessageBox::warning(this, tr("情報ログ"), tr("出力ファイルを開けませんでした。\n%1").arg(path));
				return;
			}
			settings.other.infoLogFilePath = QDir::toNativeSeparators(path);
			settings.other.infoLogFileEnabled = true;
			ProfileManager::instance().save();
			appendText(tr("[情報ログ] ファイル出力を開始しました: %1").arg(settings.other.infoLogFilePath));
		});
	menu->setToolTipsVisible(true);
	menu->addSeparator();

    QAction* searchAction = menu->addAction(tr("CSV辞書検索"));
    searchAction->setEnabled(!selectedText.isEmpty());  // ← 選択がなければグレーアウト
	connect(searchAction, &QAction::triggered, this, [this]() {
		QString selectedText = infoEdit_->textCursor().selectedText().trimmed();
		if (!selectedText.isEmpty()) {
			appendText(QStringLiteral("【辞書検索】%1：").arg(selectedText));
			infoEdit_->viewport()->update();
			QCoreApplication::processEvents();  // 表示を即反映

				// 非同期検索
			{
				QPointer<InfoWindow> guard(this);
				QtConcurrent::run([guard, selectedText]() {
					QStringList results;
					auto log = [guard](const QString& s) {
						if (guard) QMetaObject::invokeMethod(guard.data(), [guard, s]() { if (guard) guard->appendText(s); });
					};
					results = searchCsvDictionaries(selectedText, log);

					if (guard) QMetaObject::invokeMethod(guard.data(), [guard, selectedText]() {
						if (!guard) return;
						guard->appendText(QStringLiteral("【辞書検索】%1：終了").arg(selectedText));
						guard->appendText("");
					});
				});
			}
		}
	});

	QAction* koujienAction = menu->addAction(tr("広辞苑検索"));
	koujienAction->setEnabled(!selectedText.isEmpty() &&
		ProfileManager::instance().settings().koujien.isKojienEnabled());
	connect(koujienAction, &QAction::triggered, this, [this]() {
		QString selectedText = infoEdit_->textCursor().selectedText().trimmed();
		if (selectedText.isEmpty()) return;
		appendText(QStringLiteral("【広辞苑検索】%1：").arg(selectedText));
		infoEdit_->viewport()->update();
		QCoreApplication::processEvents();  // 表示を即反映

		// 非同期検索
		{
			QPointer<InfoWindow> guard(this);
			QtConcurrent::run([guard, selectedText]() {
				const SettingValues& settings = ProfileManager::instance().settings();
				const QString exePath = settings.koujien.koujienExePath;
				const QString tempFolder = settings.other.tempFolderPath;
				QString outputStr;
				int exitCode = 0;
				execProcessQt(exePath, { u"/O=t"_qs, u"/8"_qs, u"/M=e"_qs, u"/B=0"_qs, selectedText },
					tempFolder, &exitCode, &outputStr);

				if (guard) QMetaObject::invokeMethod(guard.data(), [guard, selectedText, outputStr]() {
					if (!guard) return;
					if (outputStr.trimmed().isEmpty()) {
						guard->appendText(tr("（該当なし）"));
					} else {
						const QStringList lines = outputStr.split('\n');
						for (const QString& line : lines)
							guard->appendText(line);
					}
					guard->appendText(QStringLiteral("【広辞苑検索】%1：終了").arg(selectedText));
					guard->appendText("");
				});
			});
		}
	});

	QAction* jmdictAction = menu->addAction(tr("JMdict検索"));
	jmdictAction->setEnabled(!selectedText.isEmpty() &&
		ProfileManager::instance().settings().koujien.isJmdictEnabled());
	connect(jmdictAction, &QAction::triggered, this, [this]() {
		QString selectedText = infoEdit_->textCursor().selectedText().trimmed();
		if (selectedText.isEmpty()) return;
		appendText(QStringLiteral("【JMdict検索】%1：").arg(selectedText));
		infoEdit_->viewport()->update();
		QCoreApplication::processEvents();  // 表示を即反映

		// 非同期検索
		{
			QPointer<InfoWindow> guard(this);
			QtConcurrent::run([guard, selectedText]() {
				const QString dbPath = ProfileManager::instance().settings().koujien.jmdictDbPath;
				JMdictDb jmdict(dbPath);  // ワーカースレッド専用のDB接続（スレッドをまたがない）
				const QStringList results = jmdict.lookupFullEntries(selectedText);

				if (guard) QMetaObject::invokeMethod(guard.data(), [guard, selectedText, results]() {
					if (!guard) return;
					if (results.isEmpty()) {
						guard->appendText(tr("（該当なし）"));
					} else {
						for (const QString& line : results)
							guard->appendText(line);
					}
					guard->appendText(QStringLiteral("【JMdict検索】%1：終了").arg(selectedText));
					guard->appendText("");
				});
			});
		}
	});

	// ── [未知語]行に手動で読みを追記してCSV登録 ／ 元の文へジャンプ ──
	// 「[未知語] 語彙 （読み不明） (L:行番号)」の行末（プレースホルダーの前後どちらでもよい）に
	// カタカナ/ひらがなで読みを追記してから実行すると ai_output_dict.csv に追記する。
	// (L:行番号)はTextCanvas::selectByOriginalText()で元の文を反転表示するために使う。
	auto tryParseUnknownWordLine = [this](QString& outWord, int& outLineNumber, QString& outReading) -> bool {
		const QString curLine = infoEdit_->textCursor().block().text();
		static const QString tag = QStringLiteral("[未知語]");
		if (!curLine.startsWith(tag)) return false;

		outLineNumber = -1;
		QString work = curLine;
		static const QRegularExpression lineTagRe(R"(\(L:(\d+)\))");
		QRegularExpressionMatch lm = lineTagRe.match(work);
		if (lm.hasMatch()) {
			outLineNumber = lm.captured(1).toInt();
			work.remove(lm.capturedStart(0), lm.capturedLength(0));
		}

		QString rest = work.mid(tag.length()).trimmed();
		int sp = rest.indexOf(QRegularExpression("\\s"));
		if (sp < 0) {
			outWord = rest;
			outReading.clear();
			return outLineNumber >= 0;
		}

		outWord = rest.left(sp);
		QString remainder = rest.mid(sp).trimmed();
		remainder.remove(QStringLiteral("（読み不明）"));
		remainder = remainder.trimmed();
		if (remainder.isEmpty()) {
			outReading.clear();
			return true;
		}

		// ひらがな→カタカナ変換
		QString kana;
		for (const QChar& ch : remainder) {
			ushort u = ch.unicode();
			kana += (u >= 0x3041 && u <= 0x3096) ? QChar(u + 0x60) : ch;
		}
		outReading = kana;
		return true;
	};

	QAction* jumpUnknownAction = menu->addAction(tr("未知語：元の文を表示（反転）"));
	{
		QString w, r; int ln;
		jumpUnknownAction->setEnabled(tryParseUnknownWordLine(w, ln, r) && ln >= 0);
	}
	connect(jumpUnknownAction, &QAction::triggered, this, [this, tryParseUnknownWordLine]() {
		QString word, reading; int lineNumber;
		if (!tryParseUnknownWordLine(word, lineNumber, reading) || lineNumber < 0) {
			QApplication::beep();
			return;
		}
		TextCanvas* canvas = (mainWindow_ && mainWindow_->getEditor())
			? mainWindow_->getEditor()->textCanvas() : nullptr;
		if (!canvas) { QApplication::beep(); return; }
		canvas->selectByOriginalText(lineNumber, word);
		if (mainWindow_->isMinimized())
			mainWindow_->setWindowState(mainWindow_->windowState() & ~Qt::WindowMinimized);
		mainWindow_->show();
		mainWindow_->raise();
		mainWindow_->activateWindow();
	});

	QAction* registerUnknownAction = menu->addAction(tr("未知語をCSVに登録"));
	registerUnknownAction->setToolTip(tr("[未知語]行の末尾に読み（ひらがな/カタカナ）を追記してから実行してください。"));
	{
		QString w, r; int ln;
		registerUnknownAction->setEnabled(tryParseUnknownWordLine(w, ln, r) && !r.isEmpty());
	}
	connect(registerUnknownAction, &QAction::triggered, this, [this, tryParseUnknownWordLine]() {
		QString word, reading; int lineNumber;
		if (!tryParseUnknownWordLine(word, lineNumber, reading) || reading.isEmpty()) {
			QMessageBox::information(this, tr("未知語登録"),
				tr("[未知語] 行の末尾に読み（ひらがな/カタカナ）を追記してから実行してください。\n"
				   "例：[未知語] 嫡女 （読み不明）チャクジョ"));
			return;
		}
		if (appendAiOutputDictLine(word, reading)) {
			wordCounters[word] = -1;  // 同一実行中にAnalysisThreadが重複登録しないように
			appendText(QStringLiteral("[未知語→CSV登録] %1 → %2 登録完了（要辞書ビルド）").arg(word, reading));
		} else {
			appendText(QStringLiteral("[未知語→CSV登録] %1 登録失敗（ファイルロック等）").arg(word));
		}
	});

	// ── アクセント調整（CSV辞書検索した後に有効になる） ──
	// CSV辞書検索の直後に配置し、検索結果の [行番号] CSVデータ 形式の行に
	// カーソルがある場合のみ有効化することで、実行順序が分かりやすくなるようにする。
	auto tryParseAccentTarget = [this](QString& outFilePath, int& outLineNumber,
	                                    QString& outSurface, QString& outYomi, QString& outAccentStr) -> bool {
		QTextCursor cur = infoEdit_->textCursor();
		int blockNum = cur.blockNumber();
		QStringList allLines = infoEdit_->toPlainText().split('\n');
		if (blockNum < 0 || blockNum >= allLines.size()) return false;
		QString curLine = allLines[blockNum].trimmed();

		// [行番号] CSVデータ を解析
		QRegularExpression lineRe(R"(^\[(\d+)\]\s*(.+)$)");
		QRegularExpressionMatch m = lineRe.match(curLine);
		if (!m.hasMatch()) return false;
		int lineNumber = m.captured(1).toInt();
		QString csvLine = m.captured(2);

		// CSVをフィールド分割
		QStringList fields = csvLine.split(',');
		if (fields.size() < 14) return false;
		QString surface   = fields[0];
		QString yomi      = fields.size() > 11 ? fields[11] : QString();
		QString accentStr = fields[13];

		// 上方向にファイルパスを探す（.csv で終わる行）
		QString filePath;
		for (int i = blockNum - 1; i >= 0; --i) {
			QString line = allLines[i].trimmed();
			if (line.endsWith(".csv", Qt::CaseInsensitive) && QFile::exists(line)) {
				filePath = line;
				break;
			}
		}
		if (filePath.isEmpty()) return false;

		outFilePath = filePath;
		outLineNumber = lineNumber;
		outSurface = surface;
		outYomi = yomi;
		outAccentStr = accentStr;
		return true;
	};
	QAction* accentAdjustAction = menu->addAction(tr("アクセント調整"));
	{
		QString fp, sf, ym, ac; int ln;
		accentAdjustAction->setEnabled(tryParseAccentTarget(fp, ln, sf, ym, ac));
	}
	connect(accentAdjustAction, &QAction::triggered, this, [this, tryParseAccentTarget]() {
		QString filePath, surface, yomi, accentStr; int lineNumber;
		if (!tryParseAccentTarget(filePath, lineNumber, surface, yomi, accentStr)) {
			QMessageBox::information(this, tr("アクセント調整"),
				tr("辞書検索結果の語彙を選択して実行してください。\n"
				   "（CSV辞書検索→該当行にカーソルを置く→右クリック→アクセント調整）"));
			return;
		}
		AccentAdjustDialog dlg(filePath, lineNumber, surface, yomi, accentStr, this);
		dlg.exec();
	});

	QAction* addCorpusAction = menu->addAction(tr("コーパス追記"));
	connect(addCorpusAction, &QAction::triggered, this, &InfoWindow::appendParsedMeCabResultToCorpus);
	QAction* corpusToWakatiAction = menu->addAction(tr("コーパス→分かち書き"));
	connect(corpusToWakatiAction, &QAction::triggered, this, &InfoWindow::convertCorpusToWakati);
	QAction* wakatiToCorpusAction = menu->addAction(tr("分かち書き→コーパス形式"));
	connect(wakatiToCorpusAction, &QAction::triggered, this, &InfoWindow::convertWakatiToCorpus);
	QAction* wakatiToPlainAction = menu->addAction(tr("分かち書き→原文（スペース除去）"));
	connect(wakatiToPlainAction, &QAction::triggered, this, &InfoWindow::convertWakatiToPlainText);
	// N-best候補行が選択されている場合のみ有効
	{
		QString curLine = infoEdit_->textCursor().block().text();
		if (m_nbestMap.contains(curLine)) {
			QAction* nbestCorpusAction = menu->addAction(tr("N-bestコーパス形式を表示"));
			connect(nbestCorpusAction, &QAction::triggered, this, [this, curLine]() {
				showNBestCorpus(curLine);
			});
		}
	}
    QAction* tagJumpAction = menu->addAction(tr("タグジャンプ"));
	connect(tagJumpAction, &QAction::triggered, this, &InfoWindow::jumpToTagFromCursor);

	const bool building = m_buildThread && m_buildThread->isRunning();
	const bool morphologyTestEnabled =
		ProfileManager::instance().settings().morphologyTest.isEnabled();
	QAction* analyzeAllAction = menu->addAction(morphologyTestEnabled
		? tr("解析（MeCab/VoiceVox/Juman++/外部テスト）")
		: tr("解析（MeCab/VoiceVox/Juman++）"));
	connect(analyzeAllAction, &QAction::triggered, this, [this]() {
		QString selected = infoEdit_->textCursor().selectedText();
		selected.replace(QChar(0x2029), "\n");
		if (selected.isEmpty()) { QApplication::beep(); return; }
		analyzeAll(selected);
	});
	QAction* nbestAction = menu->addAction(tr("N-best分かち書き"));
	connect(nbestAction, &QAction::triggered, this, [this]() {
		QString selected = infoEdit_->textCursor().selectedText();
		selected.replace(QChar(0x2029), "\n");
		if (selected.isEmpty()) { QApplication::beep(); return; }
		showNBest(selected);
	});
	menu->addSeparator();
	QMenu* correctionDbMenu = menu->addMenu(tr("補正DB"));
	QAction* exportSharedDbAction = correctionDbMenu->addAction(tr("エクスポート（共有用DB）"));
	connect(exportSharedDbAction, &QAction::triggered,
		this, &InfoWindow::exportSharedCorrectionDb);
	QAction* importSharedDbAction = correctionDbMenu->addAction(tr("インポート（新規ルールのみ）"));
	connect(importSharedDbAction, &QAction::triggered,
		this, &InfoWindow::importSharedCorrectionDb);
	QAction* auditSharedDbAction = correctionDbMenu->addAction(tr("インポート前に監査"));
	connect(auditSharedDbAction, &QAction::triggered,
		this, &InfoWindow::auditSharedCorrectionDb);
    QAction* dictBuildAction = menu->addAction(tr("辞書ビルド"));
    dictBuildAction->setEnabled(!building);
    dictBuildAction->setToolTip(tr("Ctrl+Alt を押しながら選択すると corpus_large を強制フルリビルドします"));
    menu->setToolTipsVisible(true);
	connect(dictBuildAction, &QAction::triggered, this, &InfoWindow::onDictBuildTriggered);
	QAction* buildLogAction = menu->addAction(tr("辞書ビルドログ"));
	buildLogAction->setEnabled(!building);
	connect(buildLogAction, &QAction::triggered, this, &InfoWindow::switchToBuildLog);
    execMenuSafely(menu, infoEdit_->mapToGlobal(pos));
    delete menu;
}

void InfoWindow::analyzeAll(const QString& text)
{
	// ── MeCab ──
	analyzeSelectedText(text);
	QApplication::processEvents();

	// ── VoiceVox ──
	QString outKana;
	appendText(QStringLiteral("【VoiceVox分かち書き】"));
	{
		VoiceVoxCoreWrapper& wrapper = VoiceVoxCoreWrapper::instance();
		if (!wrapper.isLoaded() || !wrapper.isInitialized()) {
			const SettingValues& settings = ProfileManager::instance().settings();
			if (!wrapper.ensureInitialized() ||
				!wrapper.initialize(settings.vvox.speakerId, settings.vvox.useGpu)) {
				appendText(tr("VoiceVox初期化失敗"));
			}
		}
	}
	if (VoiceVoxCoreWrapper::instance().predictKana(text, outKana))
		appendText(QStringLiteral("→ ") + outKana);
	else
		appendText(tr("VoiceVox分かち書き失敗（未初期化または対象外テキスト）"));
	appendText(QString());
	QApplication::processEvents();

	// ── Juman++ ──
	appendText(QStringLiteral("【Juman++解析結果】"));
	// 本番パイプライン（PreVoiceVoxAnalysisThread/analysisthread）と同様、
	// 改行が複合語の途中に入っていると文脈が分断され誤読の原因になるため除去する
	QString jumanText = text;
	jumanText.remove('\n').remove('\r');
	QString result = getRawOutputJumanpp(jumanText);
	if (result.isEmpty())
		appendText(tr("Juman++解析失敗（未初期化または無効）"));
	else
		appendText(result);
	appendText(QString());

	// ── 外部形態素解析テスト ──
	if (ProfileManager::instance().settings().morphologyTest.isEnabled())
		enqueueMorphologyTest(text);
}

void InfoWindow::enqueueMorphologyTest(const QString& text)
{
	morphologyTestQueue_.enqueue(text);
	startNextMorphologyTest();
}

void InfoWindow::startNextMorphologyTest()
{
	if (morphologyTestRunning_ || morphologyTestQueue_.isEmpty())
		return;

	const MorphologyTestSetting test = ProfileManager::instance().settings().morphologyTest;
	if (!test.isEnabled()) {
		morphologyTestQueue_.clear();
		return;
	}

	morphologyTestRunning_ = true;
	const QString text = morphologyTestQueue_.dequeue();

	QPointer<InfoWindow> guard(this);
	QtConcurrent::run([guard, test, text]() {
			QProcess process;
			const QFileInfo exeInfo(test.exePath);
			process.setWorkingDirectory(exeInfo.absolutePath());
			process.setProcessChannelMode(QProcess::SeparateChannels);
			// WindowsのPythonは、パイプ接続されたstdinを既定コードページで
			// デコードする場合がある。外部解析器がSudachiPyでも日本語UTF-8を
			// 確実に受け取れるよう、子プロセスだけUTF-8モードへ固定する。
			QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
			env.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
			env.insert(QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8"));
			process.setProcessEnvironment(env);
			process.start(test.exePath, QProcess::splitCommand(test.options));

			QString output;
			if (!process.waitForStarted(test.timeoutMs)) {
				output = QObject::tr("起動失敗: %1").arg(process.errorString());
			} else {
				QByteArray input = text.toUtf8();
				if (!input.endsWith('\n'))
					input.append('\n');
				process.write(input);
				process.closeWriteChannel();

				if (!process.waitForFinished(test.timeoutMs)) {
					process.kill();
					process.waitForFinished();
					output = QObject::tr("タイムアウト（%1 ms）").arg(test.timeoutMs);
				} else {
					QString stdOut = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
					QString stdErr = QString::fromUtf8(process.readAllStandardError()).trimmed();
					// PythonのWindows出力はCRLF。CRを残したまま行ごとにappendPlainTextすると
					// CRとappend側の改行が別々に解釈され、1行おきに空行が入るためLFへ統一する。
					auto normalizeExternalNewlines = [](QString& value) {
						value.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
						value.replace(u'\r', u'\n');
						value.replace(QRegularExpression(QStringLiteral("\\n{2,}")), QStringLiteral("\n"));
					};
					normalizeExternalNewlines(stdOut);
					normalizeExternalNewlines(stdErr);
					const QString appName = exeInfo.completeBaseName();
					if (!stdOut.isEmpty())
						output = QStringLiteral("%1:\n%2").arg(appName, stdOut);
					else if (!stdErr.isEmpty())
						output = QStringLiteral("%1:\n").arg(appName)
						       + QObject::tr("標準エラー: %1").arg(stdErr);
					else if (process.exitCode() != 0)
						output = QObject::tr("異常終了（終了コード %1）").arg(process.exitCode());
				}
			}

			if (guard) {
				QMetaObject::invokeMethod(guard, [guard, output]() {
					if (!guard)
						return;
					if (!output.isEmpty()) {
						guard->appendText(QStringLiteral("【形態素解析テスト】"));
						// 外部解析器が行頭へ [[QTMECABON_COLOR:#RRGGBB]] を付けた行は、
						// マーカーを除去して1行全体を指定色で表示する。
						const QRegularExpression colorMarker(
							QStringLiteral("^\\[\\[QTMECABON_COLOR:(#[0-9A-Fa-f]{6})\\]\\](.*)$"));
						for (const QString& outputLine : output.split(u'\n', Qt::KeepEmptyParts)) {
							const QRegularExpressionMatch match = colorMarker.match(outputLine);
							if (!match.hasMatch()) {
								guard->appendText(outputLine);
								continue;
							}
							const QString visibleLine = match.captured(2);
							guard->appendInfoLogLine(visibleLine);
							QTextCursor cursor = guard->infoEdit_->textCursor();
							cursor.movePosition(QTextCursor::End);
							cursor.insertText(QStringLiteral("\n"));
							QTextCharFormat format;
							format.setForeground(QColor(match.captured(1)));
							format.setFontWeight(QFont::Bold);
							cursor.insertText(visibleLine, format);
							guard->infoEdit_->setTextCursor(cursor);
						}
						guard->appendText(QString());
					}
					guard->morphologyTestRunning_ = false;
					guard->startNextMorphologyTest();
				}, Qt::QueuedConnection);
			}
		});
}

void InfoWindow::showNBest(const QString& text)
{
	appendText(QStringLiteral("【N-best分かち書き（MeCab）】"));
	auto candidates = runNBestAnalysis(text, 5);
	m_nbestMap.clear();
	if (candidates.isEmpty()) {
		appendText(tr("N-best解析失敗"));
	} else {
		for (int i = 0; i < candidates.size(); ++i) {
			const auto& cand = candidates[i];
			QStringList readings;
			for (const QString& feat : cand.features) {
				QString kana = KanaConverter::extractKanaFromFeature(feat);
				readings << (kana.isEmpty() ? QStringLiteral("?") : kana);
			}
			QString lineText = QString("%1位(cost:%2): %3　→　%4")
				.arg(i + 1)
				.arg(cand.cost)
				.arg(cand.surfaces.join(QStringLiteral(" / ")))
				.arg(readings.join(QStringLiteral(" / ")));
			appendText(lineText);
			m_nbestMap[lineText] = cand;
		}
	}
	appendText(QString());
}

void InfoWindow::showNBestCorpus(const QString& lineText)
{
	if (!m_nbestMap.contains(lineText)) {
		appendText(tr("（古いN-best結果です。再度N-best解析を実行してください）"));
		return;
	}
	const auto& cand = m_nbestMap[lineText];
	appendText(QStringLiteral("--- コーパス形式 ---"));
	for (int i = 0; i < cand.surfaces.size(); ++i) {
		const QString feat = (i < cand.features.size()) ? cand.features[i] : QStringLiteral("名詞,一般,*,*,*,*,*");
		appendText(cand.surfaces[i] + QStringLiteral("\t") + feat);
	}
	appendText(QStringLiteral("EOS"));
	appendText(QString());
}

void InfoWindow::analyzeSelectedText(const QString& text)
{
    if (text.trimmed().isEmpty())
        return;

	auto& wrapper = MecabDllWrapper::instance();
    if (!wrapper.load("libmecab64.dll")) {
        qWarning() << "Failed to load MeCab DLL";
        return;
    }
    mecab_model_t* model = wrapper.getSharedModel();
    if (!model) {
        appendText(tr("MeCabモデルの初期化に失敗しました"));
        return;
    }

    mecab_t* tagger = wrapper.createTagger(model);
    mecab_lattice_t* lattice = wrapper.createLattice(model);
    if (!tagger || !lattice) {
        appendText(tr("MeCab解析器またはラティスの作成に失敗しました"));
        if (lattice) wrapper.destroyLattice(lattice);
        if (tagger) wrapper.destroyTagger(tagger);
        return;
    }

    appendText(text);
    QByteArray utf8 = text.toUtf8();
    wrapper.setSentence(lattice, utf8.constData());
    wrapper.parseLattice(tagger, lattice);

    const mecab_node_t* node = wrapper.getBosNode(lattice);
    if (!node) {
            appendText(tr("解析結果が取得できませんでした"));
        wrapper.destroyLattice(lattice);
        wrapper.destroyTagger(tagger);
        return;
    }

    appendText(tr("【MeCab解析結果】"));
    for (; node; node = node->next) {
        if (node->stat == MECAB_BOS_NODE || node->stat == MECAB_EOS_NODE) continue;

        QString surface = QString::fromUtf8(node->surface, node->length);
        QString feature = QString::fromUtf8(node->feature);
        appendText(QString("%1\t%2").arg(surface, feature));
    }
    appendText(tr("EOS\n"));		// ← 最終行に必ず追加

    wrapper.destroyLattice(lattice);
    wrapper.destroyTagger(tagger);
}

void InfoWindow::applyFilter() {
    static const QRegularExpression kanjiRegex("[一-龯]");
    static const QRegularExpression katakanaRegex("^[ァ-ヶー　]+$");

    clearText();

    QMutexLocker locker(&messageMutex);
    for (const QString& surface : std::as_const(pendingMessages)) {
        bool isKatakana = katakanaRegex.match(surface).hasMatch();
        if (!showKatakana && isKatakana) continue;
        if (showOnlyKanji && !kanjiRegex.match(surface).hasMatch()) continue;

        infoEdit_->appendPlainText(surface);
    }
}

void InfoWindow::convertCorpusToWakati()
{
    QString selected = infoEdit_->textCursor().selectedText();
    selected.replace(QChar(0x2029), "\n");
    QStringList lines = selected.split('\n', Qt::SkipEmptyParts);
    QStringList surfaces;
    for (const QString& line : lines) {
        QString trimmed = line.trimmed();
        if (trimmed == "EOS" || trimmed.isEmpty()) continue;
        int tabPos = trimmed.indexOf('\t');
        if (tabPos > 0)
            surfaces << trimmed.left(tabPos);
    }
    if (surfaces.isEmpty()) {
        appendText(tr("コーパス形式の行が選択されていません"));
        return;
    }
    appendText(surfaces.join(' '));
}

void InfoWindow::convertWakatiToCorpus()
{
    QString selected = infoEdit_->textCursor().selectedText();
    selected.replace(QChar(0x2029), "\n");
    // 選択がなければカーソル行を使用
    if (selected.trimmed().isEmpty())
        selected = infoEdit_->textCursor().block().text();
    // N-best候補行（"N位(cost:C): 表層 / 表層 ...　→　読み / 読み ..."）が選択された場合は
    // 通常の空白区切りパーサーでは "/"区切りや"→"以降の読み部分までトークンとして
    // 誤解析されてしまう（スラッシュ記号ノードやかな断片が紛れ込む）ため、先頭の
    // "N位(cost:" パターンで判別して専用処理に振り分ける。
    {
        const QString trimmedLine = selected.trimmed();
        static const QRegularExpression nbestPrefixRe(QStringLiteral("^\\d+位\\(cost:"));
        if (nbestPrefixRe.match(trimmedLine).hasMatch()) {
            if (m_nbestMap.contains(trimmedLine)) {
                // MeCabの実フィーチャーが残っていればそちらを優先（正確な品詞情報が得られる）
                showNBestCorpus(trimmedLine);
                return;
            }
            // m_nbestMapに無い（別セッション貼付け等でキャッシュが失われた）場合は
            // 表示テキストから表層のみを抽出してフォールバック変換する
            const QString arrow = QStringLiteral("\u3000\u2192\u3000"); // "　→　"
            int colonPos = trimmedLine.indexOf(QStringLiteral(": "));
            int arrowPos = trimmedLine.indexOf(arrow);
            if (colonPos >= 0 && arrowPos > colonPos) {
                QString surfacePart = trimmedLine.mid(colonPos + 2, arrowPos - (colonPos + 2));
                QStringList surfaceTokens = surfacePart.split(QStringLiteral(" / "), Qt::SkipEmptyParts);
                QStringList corpusLines;
                for (const QString& s : surfaceTokens) {
                    corpusLines << QString("%1\t名詞,一般,*,*,*,*,*\t# 要確認(N-bestキャッシュなし)").arg(s);
                }
                corpusLines << "EOS";
                appendText(corpusLines.join('\n'));
                return;
            }
        }
    }
    // 半角スペース・全角スペース・改行で分割
    selected.replace(QChar(0x3000), ' ');  // 全角スペース→半角
    QStringList tokens = selected.split(QRegularExpression("[ \t\n\r]+"), Qt::SkipEmptyParts);
    qDebug() << "[convertWakatiToCorpus] selected=" << selected << "tokens=" << tokens;
    if (tokens.isEmpty()) {
        appendText(tr("分かち書きテキストが選択されていません"));
        return;
    }

    auto& wrapper = MecabDllWrapper::instance();
    if (!wrapper.load("libmecab64.dll")) {
        appendText(tr("MeCab DLL のロードに失敗しました"));
        return;
    }
    mecab_model_t* model = wrapper.getSharedModel();
    mecab_t* tagger = wrapper.createTagger(model);
    mecab_lattice_t* lattice = wrapper.createLattice(model);
    if (!model || !tagger || !lattice) {
        appendText(tr("MeCabの初期化に失敗しました"));
        if (lattice) wrapper.destroyLattice(lattice);
        if (tagger) wrapper.destroyTagger(tagger);
        return;
    }

    // 全トークンを結合して全文解析
    QString fullText = tokens.join("");
    QByteArray utf8 = fullText.toUtf8();
    wrapper.setSentence(lattice, utf8.constData());
    wrapper.parseLattice(tagger, lattice);

    // MeCab ノードを surface → feature のリストで収集
    struct MecabToken { QString surface; QString feature; };
    QList<MecabToken> mecabTokens;
    for (const mecab_node_t* node = wrapper.getBosNode(lattice); node; node = node->next) {
        if (node->stat == MECAB_BOS_NODE || node->stat == MECAB_EOS_NODE) continue;
        mecabTokens << MecabToken{
            QString::fromUtf8(node->surface, node->length),
            QString::fromUtf8(node->feature)
        };
    }
    wrapper.destroyLattice(lattice);
    wrapper.destroyTagger(tagger);

    // ユーザートークンとMeCabトークンの境界を照合
    // ユーザートークンを1つずつ消費しながら MeCab トークンを貼り合わせる
    QStringList corpusLines;
    int mIdx = 0;  // mecabTokens のカーソル
    for (const QString& userToken : tokens) {
        // userToken を MeCab トークンの連続で埋める
        QString accumulated;
        QStringList matchedFeatures;
        while (mIdx < mecabTokens.size() && accumulated.length() < userToken.length()) {
            accumulated += mecabTokens[mIdx].surface;
            matchedFeatures << mecabTokens[mIdx].feature;
            mIdx++;
        }

        bool exact = (accumulated == userToken);
        if (exact && matchedFeatures.size() == 1) {
            // MeCab と完全一致 → そのまま採用
            corpusLines << QString("%1\t%2").arg(userToken, matchedFeatures[0]);
        } else if (exact && matchedFeatures.size() > 1) {
            // MeCab が複数トークンに分割 → 要確認
            corpusLines << QString("%1\t名詞,一般,*,*,*,*,*\t# 要確認(MeCab:%2トークン)")
                               .arg(userToken).arg(matchedFeatures.size());
        } else {
            // MeCab との境界ズレ → 要確認
            corpusLines << QString("%1\t名詞,一般,*,*,*,*,*\t# 要確認(境界ズレ:%2)")
                               .arg(userToken, accumulated);
        }
    }
    corpusLines << "EOS";

    appendText(corpusLines.join('\n'));
}

void InfoWindow::convertWakatiToPlainText()
{
    QString selected = infoEdit_->textCursor().selectedText();
    selected.replace(QChar(0x2029), "\n");
    // 選択がなければカーソル行を使用
    if (selected.trimmed().isEmpty())
        selected = infoEdit_->textCursor().block().text();
    if (selected.trimmed().isEmpty()) {
        appendText(tr("分かち書きテキストが選択されていません"));
        return;
    }
    // 【読み】プレフィックスが付いている場合は除去（誤読レポートのヘッダー行対応）
    const QString prefix = QStringLiteral("【読み】");
    if (selected.startsWith(prefix))
        selected = selected.mid(prefix.length());
    // 分かち書きの単語区切りスペース（半角・全角）を除去して原文に戻す
    selected.remove(u' ');
    selected.remove(QChar(0x3000));
    appendText(selected);
}

void InfoWindow::appendParsedMeCabResultToCorpus()
{
    QString selected = infoEdit_->textCursor().selectedText();
    if (selected.isEmpty()) {
		appendText(tr("テキストが選択されていません"));
        return;
    }

	selected.replace( "\u2029", "\n" );            // 文字列中の改行削除
	QStringList lines = selected.split('\n', Qt::SkipEmptyParts);
    QStringList validLines;

	if ( !formatCheck(selected))
	{
		appendText(tr("フォーマットエラーです！"));
		return;

	}
#if 0
	for (const QString& line : lines) {
        QString trimmed = line.trimmed();

        // 【1】タブで区切られていなければエラー
        if (!trimmed.contains('\t')) {
			appendText(QString("タブで区切られていない行があります:\n%1").arg(line));
//            showMessage("タブで区切られていない行があります:\n" + line);
            return;
        }

        QStringList parts = trimmed.split('\t', Qt::KeepEmptyParts);

        // 【2】品詞情報がカンマ区切りになっているか（2列目）
        if (parts.size() < 10) {
			appendText(QString("列数が少なすぎます（%1列）:\n%2").arg(parts.size()).arg(line));
//            showMessage(QString("列数が少なすぎます（%1列）:\n%2").arg(parts.size()).arg(line));
            return;
        }

        // 【3】読み（第9列）が空でない
        if (parts[8].trimmed().isEmpty()) {
			appendText(QString("読みが空の行があります:\n%1").arg(line));
//            showMessage("読みが空の行があります:\n" + line);
            return;
        }

        validLines << trimmed;
    }
    if (validLines.isEmpty()) {
		appendText(tr("有効な行がありませんでした"));
        return;
    }
#endif

    SettingValues& settings = ProfileManager::instance().settings();
    const QString seedDir = settings.mecab.systemDictionaryBuildFolder + "/seed";
    const QString corpusFilePath = ProfileManager::myCorpusPath(seedDir);
    QFile file(corpusFilePath);
    if (file.open(QIODevice::Append | QIODevice::Text)) {
        QTextStream out(&file);
        out.setEncoding(QStringConverter::Utf8);
        for (const QString& line : lines)
            out << line << "\n";
        file.close();
        appendText(QString("%1 行をコーパスに追記しました: %2").arg(lines.size()).arg(QFileInfo(corpusFilePath).fileName()));
    } else {
        appendText(tr("コーパスファイルへの書き込みに失敗しました。"));
    }
}

void InfoWindow::onDictBuildTriggered()
{
    // 再生中は辞書ビルドできない（sys.dic 等を上書きするため）。メニュー側の
    // 有効/無効に関わらず必ずここで判定し、無反応にならないようダイアログで案内する。
    if (PlayStateManager::instance().getPlayState() != PlayState::Stop) {
        QMessageBox::warning(this, tr("辞書ビルド不可"),
            tr("読み上げを停止してから辞書ビルドを実行してください。"));
        return;
    }
    // すでに実行中ならスキップ（多重起動防止）
    if (m_buildThread && m_buildThread->isRunning()) {
        QApplication::beep();
        switchToBuildLog();
        buildLogEdit_->appendLine("⚠ 辞書ビルドはすでに実行中です。");
        return;
    }
	// MeCab DLL がロード中の場合はアンロードして続行
	// （ビルド失敗後の再ビルド等でロード済みのケースに対応。Play 中でないことは上で確認済み）
	if (MecabDllWrapper::instance().isLoaded()) {
		MecabDllWrapper::instance().unload();
	}
	// VoiceVox(OpenJTalk)は systemDictionaryFolder = work/final を直接開いているため、
	// 開いたままだと最終インデックス更新（char.bin/sys.dic 上書き）がロックで失敗する。
	// ビルド前に必ずアンロードする。
	if (VoiceVoxCoreWrapper::instance().isLoaded()) {
		VoiceVoxCoreWrapper::instance().unloadLibrary();
	}
	const auto mods = QApplication::keyboardModifiers();
	// 最終インデックスのみのリトライ状態から、ユーザー操作で通常ビルドへ戻れるようにする。
	// Ctrl+Alt は従来どおり corpus_large の強制フルリビルドとして扱う。
	const bool forceNormalBuild = mods.testFlag(Qt::ControlModifier)
	                           && mods.testFlag(Qt::ShiftModifier);
	// 前回、最終インデックス更新だけが失敗している場合は、重いコーパス学習等を
	// やり直さず最終段だけリトライする（sys.dic ロック解除待ちのデバッグ等で有用）。
	// ただし Ctrl+Shift を押しながら選択した場合は、この状態を無視して通常ビルドへ進む。
	if (ProfileManager::instance().settings().oper.needDictIndexRetry && !forceNormalBuild) {
		runDictIndexFinal();
		return;
	}
	// sys.dic がロックされていないか確認（MeCabが使用中だと上書きできない）
	{
		const QString workDir = ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder;
		const QString sysDicPath = workDir + "/final/sys.dic";
		QFile sysDic(sysDicPath);
		if (sysDic.exists()) {
			if (!sysDic.open(QIODevice::ReadWrite)) {
				QApplication::beep();
				switchToBuildLog();
				buildLogEdit_->appendLine("❌ sys.dic が他のプロセスにロックされています。");
				buildLogEdit_->appendLine("   アプリを再起動してから辞書ビルドを実行してください。");
				return;
			}
			sysDic.close();
		}
	}
	QString seedDir;
    QStringList missing;
	{
		const auto& mecabExe = ProfileManager::instance().settings().mecab.mecabPath;
		const QString workDir = ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder;
		seedDir = workDir + "\\seed";
		QFileInfo exeInfo(mecabExe);
		const QString mecabDir = exeInfo.absolutePath();

		const QString dictIndexExe = mecabDir + "/mecab-dict-index.exe";
		const QString costTrainExe = mecabDir + "/mecab-cost-train.exe";
		const QString dictGenExe  = mecabDir + "/mecab-dict-gen.exe";

	//    InfoWindow* info = InfoWindow::instance();

		// 実行ファイルの存在チェック
		if (!QFile::exists(dictIndexExe)) missing << dictIndexExe;
		if (!QFile::exists(costTrainExe)) missing << costTrainExe;
		if (!QFile::exists(dictGenExe))   missing << dictGenExe;
	}
    if (!missing.isEmpty()) {
		QApplication::beep();
		switchToBuildLog();
		buildLogEdit_->appendLine("❌ 以下の実行ファイルが見つかりません：");
        for (const QString& f : missing)
			buildLogEdit_->appendLine("  " + f);
       return;
    }

	switchToBuildLog();
    buildLogEdit_->clear();
    m_buildStartTime = QDateTime::currentDateTime();
    buildLogEdit_->appendPlainText(QString("🔧 辞書ビルド開始... [%1]")
        .arg(m_buildStartTime.toString("yyyy-MM-dd HH:mm:ss")));
	if (forceNormalBuild && ProfileManager::instance().settings().oper.needDictIndexRetry)
		buildLogEdit_->appendLine("ℹ Ctrl+Shift: 最終インデックスのみのリトライを解除して通常ビルドを開始します。");
    buildLogEdit_->repaint();
    buildLogEdit_->setBuildingState(true);

    // スレッドインスタンスを作成
    m_buildThread = new BuildSysDicThread(this);
    m_buildThread->setFullBuild(true);  // メニューからの明示的なビルドは常に全フェーズ実行

    // Ctrl+Alt 同時押しでメニューを選択した場合のみ、corpus_large チェックポイントを破棄して強制フルリビルド
    const bool forceCorpusLargeRebuild = mods.testFlag(Qt::ControlModifier) && mods.testFlag(Qt::AltModifier);
    m_buildThread->setForceCorpusLargeRebuild(forceCorpusLargeRebuild);
    if (forceCorpusLargeRebuild)
        buildLogEdit_->appendPlainText("🔄 Ctrl+Alt 指定: corpus_large を強制フルリビルドします（チェックポイント破棄）");

    // ビルドログをリアルタイム表示
    connect(m_buildThread, &BuildSysDicThread::logMessage,
            this, &InfoWindow::appendBuildLogLine);

    // 中止ボタン → スレッドに中断要求
    connect(buildLogEdit_, &BuildLogEdit::requestAbortBuild,
            m_buildThread, &BuildSysDicThread::requestAbort);

    // タグジャンプ
    connect(buildLogEdit_, &BuildLogEdit::requestTagJump,
            this, [this](const QString& filePath, int lineNumber) {
        const auto& sv = ProfileManager::instance().settings();
        const QString editorPath   = sv.other.editorPath;
        const QString cmdTemplate  = sv.other.editorTagjumpCommand;
        if (editorPath.isEmpty() || cmdTemplate.isEmpty()) return;
        QString cmd = cmdTemplate;
        cmd.replace("%l", QString::number(lineNumber));
        cmd.replace("%f", QString("\"%1\"").arg(filePath));
        QStringList args = QProcess::splitCommand(cmd);
        QProcess::startDetached(editorPath, args);
    });

    // 終了時に通知
    connect(m_buildThread, &BuildSysDicThread::buildFinished, this, [this](bool success) {
        QApplication::restoreOverrideCursor();
        buildLogEdit_->setBuildingState(false);
        // MeCab DLL を再ロードして利用可能に戻す
        MecabDllWrapper::instance().setBuildInProgress(false);
        MecabDllWrapper::instance().load("libmecab64.dll");
        emit mecabAvailabilityChanged(true);
        if (success) {
            // VoiceVox ロック解除待ちフラグをクリア（成功時のみ）
            auto& settings = ProfileManager::instance().settings();
            if (settings.oper.needDictIndexRetry) {
                settings.oper.needDictIndexRetry = false;
                ProfileManager::instance().save();
            }
            // ビルド前にアンロードした VoiceVox を再ロードして利用可能に戻す
            VoiceVoxCoreWrapper::instance().loadLibrary();
        }
        // 失敗時は needDictIndexRetry をリセットしない（BuildSysDicThread がセット済み）
        const QDateTime endTime = QDateTime::currentDateTime();
        const QString timestamp = endTime.toString("yyyy-MM-dd HH:mm:ss");
        qint64 elapsedSec = m_buildStartTime.isValid() ? m_buildStartTime.secsTo(endTime) : -1;
        QString elapsedStr = elapsedSec >= 0
            ? QString("%1分%2秒").arg(elapsedSec / 60).arg(elapsedSec % 60)
            : QString("不明");
        buildLogEdit_->appendPlainText(QString("%1 [%2] (所要時間: %3)")
            .arg(success ? "✅ 辞書ビルド成功" : "❌ 辞書ビルド失敗", timestamp, elapsedStr));
        m_buildThread->wait();
        m_buildThread->deleteLater();
        m_buildThread = nullptr;
    });

    // MeCab DLL をアンロードしてからスレッド開始（辞書ファイルのロックを解除）
    MecabDllWrapper::instance().setBuildInProgress(true);
    MecabDllWrapper::instance().unload();
    emit mecabAvailabilityChanged(false);
    // WAITカーソル + スレッド開始
    QApplication::setOverrideCursor(Qt::WaitCursor);
    m_buildThread->start();
}


int InfoWindow::findCorpusLineNumber(const QString& corpusFilePath, const QString& nodeLine)
{
    QFile file(corpusFilePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return -1;

    QTextStream in(&file);
    in.setEncoding(QStringConverter::Utf8);  // Qt6用（Qt5なら setCodec）
    int lineNumber = 0;

    while (!in.atEnd()) {
        QString line = in.readLine();
        if (line.contains(nodeLine)) {
            return lineNumber;
        }
        ++lineNumber;
    }

    return -1;
}


void InfoWindow::analyzeBuildErrors()
{	const QString workDir = ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder;
	const QString seedDir = workDir + "\\seed";
    QString logText = buildLogEdit_->toPlainText();  // ログのスナップショット
    QStringList lines = logText.split('\n');

    int startLine = -1;
    int endLine = lines.size() - 1;

    // 🔁 「🔧 MeCab 辞書ビルドを開始します…」行を末尾から検索
    for (int i = endLine; i >= 0; --i) {
        if (lines[i].contains(u"🔧 MeCab 辞書ビルドを開始します")) {
            startLine = i;
            break;
        }
    }

    if (startLine == -1) {
        buildLogEdit_->appendPlainText(QString::fromUtf16(u"⚠️ 辞書ビルドの開始マーカーが見つかりませんでした。"));
        return;
    }

    // 🔍 エラー検出
    QStringList result;
    for (int i = endLine; i > startLine; --i) {
        const QString& line = lines[i];

        // CSVフォーマットエラー
        if (line.contains("format error:")) {
            result << "❌ CSVフォーマットエラー検出: " + line.trimmed();
        }

        // バーチャルノード出力
        if (line.contains("adding virtual node:")) {
            QString node = line.section("adding virtual node:", 1).trimmed();
            result << "❌ コーパスに未登録の語彙（バーチャルノード）: " + node;
			if (line.contains("adding virtual node:")) {
				QString nodePart = line.section("adding virtual node:", 1).trimmed();

				QString surface;
				int spacePos = nodePart.indexOf(' ');
				if (spacePos > 0)
					surface = nodePart.left(spacePos);  // 最初の空白までが表層形
				else
					surface = nodePart;  // 空白が無ければ全体を表層形とみなす

				result << "❌ コーパスに未登録の語彙（バーチャルノード）: " + surface;
				searchCorpusFile( seedDir, surface);

				// 検索処理などへ渡す場合はこの surface を使う
			}

            // 🔗 タグジャンプ仮出力（後で検索して補完）
//            if (!lastCorpusFile_.isEmpty()) {
//                result << lastCorpusFile_;
//                result << QString("0\t") + node;
//            }
        }
    }

    if (result.isEmpty()) {
        buildLogEdit_->appendPlainText(QString::fromUtf16(u"✅ ビルドエラー解析結果: 問題は検出されませんでした。"));
    } else {
		buildLogEdit_->appendPlainText(QString::fromUtf16(u"🔍 ビルドエラー解析結果:"));
        for (const QString& line : result)
            buildLogEdit_->appendPlainText(line);
    }
}


QString InfoWindow::searchCorpusFile(const QString& seedDir, const QString& surfaceForm) {
    QString corpusFilePath = seedDir + "/corpus";

    QFile file(corpusFilePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString::fromUtf16(u"❌ corpus ファイルが開けません: ") + corpusFilePath;
    }

    QTextStream in(&file);
    int lineNum = 0;
    while (!in.atEnd()) {
        QString line = in.readLine();
        lineNum++;
        QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith("#")) continue;  // コメントや空行スキップ

        int tabPos = trimmed.indexOf('\t');
        if (tabPos > 0) {
            QString surface = trimmed.left(tabPos);
            if (surface == surfaceForm) {
				buildLogEdit_->appendPlainText(corpusFilePath);
				buildLogEdit_->appendPlainText(QString("%1\t%2").arg(lineNum).arg(line));
//                result << corpusFilePath;
//                result << QString("%1\t%2").arg(lineNum).arg(line);
				return QString("%1\t%2").arg(lineNum).arg(line);
            }
        }
    }

    return QString("🔍 '%1' は corpus ファイル内に見つかりませんでした。").arg(surfaceForm);
}




