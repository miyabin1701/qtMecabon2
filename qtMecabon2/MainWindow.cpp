// MainWindow.cpp
#include "MainWindow.h"
#include "SettingsDialog.h"
#include "WindowedTextEditor.h"
#include "InfoWindow.h"
#include "profilemanager.h"
#include "Globals.h"
#include "BuildSysDicThread.h"
#include "VoiceVoxCoreWrapper.h"
#include <QFileInfo>
#include <QDir>
#include <QSettings>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QToolButton>
#include <QScreen>
#include <QCoreApplication>
#include <QApplication>
#include <QTimer>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrent>
#include <memory>
#include "WakatiCorrectionWidget.h"
#include "WebNovelFetchDialog.h"

#if 0
MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
{
    editor = new WindowedTextEditor(this);
    rightPanel = new RightPanelWidget(this);
    leftPanel = new RightPanelWidget();
//    leftPanel = new InterruptPanelWidget();

    // 左右のエッジフレーム
    leftEdgeFrame = new QFrame();
    leftEdgeFrame->setFixedWidth(10);
	leftEdgeFrame->setStyleSheet("background-color: #d6d6d6;");

    rightEdgeFrame = new QFrame();
    rightEdgeFrame->setFixedWidth(10);
//	rightEdgeFrame->setStyleSheet("background-color: #d6d6d6;");
	QColor baseColor = palette().color(QPalette::Window).lighter(115);
	rightEdgeFrame->setStyleSheet(QString("background-color: %1;").arg(baseColor.name()));
	rightEdgeFrame->setCursor(Qt::ArrowCursor);  // ← 通常の矢印カーソルに強制
	rightEdgeFrame->setEnabled(false);           // ← マウス操作を受け付けなくする（必要に応じて）


    // トグルボタン
    leftToggleButton = new QToolButton(leftEdgeFrame);
    leftToggleButton->setIcon(QIcon::fromTheme("go-previous"));
    leftToggleButton->setToolTip("左パネルの表示/非表示");
    leftToggleButton->move(0, 50);
    connect(leftToggleButton, &QToolButton::clicked, this, &MainWindow::toggleLeftPanel);

    rightToggleButton = new QToolButton(rightEdgeFrame);
    rightToggleButton->setIcon(QIcon::fromTheme("go-next"));
    rightToggleButton->setToolTip("右パネルの表示/非表示");
	rightToggleButton->setText("≡");
#if 0
rightToggleButton->setStyleSheet(R"(
		QToolButton {
			background-color: #444;        /* 濃いグレー */
			color: white;                  /* 文字は白でコントラスト */
			border: 2px solid #222;
			border-radius: 4px;
			font-weight: bold;
			font-size: 16px;
		}
		QToolButton:hover {
			background-color: #d0d0ff;
		}
	)");
#endif
	rightToggleButton->move(0, 50);
    connect(rightToggleButton, &QToolButton::clicked, this, &MainWindow::toggleRightPanel);

    splitter = new QSplitter(Qt::Horizontal);
    splitter->addWidget(leftEdgeFrame);
    splitter->addWidget(leftPanel);
    splitter->addWidget(editor);
    splitter->addWidget(rightPanel);
    splitter->addWidget(rightEdgeFrame);

    centralWidget = new QWidget(this);
    centralLayout = new QHBoxLayout(centralWidget);
    centralLayout->setContentsMargins(0, 0, 0, 0);
    centralLayout->addWidget(splitter);

    setCentralWidget(centralWidget);

    // 初期状態で右パネルを隠す
    leftPanel->hide();
}

#else
MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent) {
///	mainSplitter = new QSplitter(Qt::Horizontal, this);
//    viewer = new WindowedTextViewer(this);
//    centralWidget = new QWidget(this);
//    centralLayout = new QHBoxLayout(centralWidget);
//    centralLayout->setContentsMargins(0, 0, 0, 0);
//    centralLayout->setSpacing(0);

    editor = new WindowedTextEditor(this);


    // --- 右側パネルの中にトグルボタンを配置する枠を作る ---
//    QWidget* rightPanelContainer = new QWidget(this);
//    QHBoxLayout* rightPanelLayout = new QHBoxLayout(rightPanelContainer);
//    rightPanelLayout->setContentsMargins(0, 0, 0, 0);
//    rightPanelLayout->setSpacing(0);

    // トグルボタンを縦中央に配置するレイアウト
//    QVBoxLayout* buttonColumn = new QVBoxLayout();
//    buttonColumn->setContentsMargins(0, 0, 0, 0);
//    buttonColumn->addStretch();

//    rightToggleButton = new QToolButton(this);
//    rightToggleButton->setText("◀");
//    rightToggleButton->setFixedSize(24, 24);
//    connect(rightToggleButton, &QToolButton::clicked, this, &MainWindow::toggleRightPanel);
//    buttonColumn->addWidget(rightToggleButton);
//		buttonColumn->addStretch();

//    viewer->setEditor(editor);
//    setCentralWidget(editor);

    connect(editor, &WindowedTextEditor::fileLoaded, this, [this]() {
        QString name = QFileInfo(editor->getCurrentFilename()).fileName();
//        setWindowTitle(QString("qtMecabon2 - %1").arg(name));
    });
#if 1
    setMinimumSize(300, 600);  // ← 明示的にサイズ指定
    resize(800, 600);          // ← 初期表示サイズ指定
//    editor->loadFile("sample.txt");
//    setWindowTitle(QString("qtMecabon2"));
//    resize(800, 600);
#if 1
    // パネル作成
//    leftPanel = new InterruptPanelWidget(this);
//    rightPanel = new RightPanelWidget(this);

//    rightPanelLayout->addLayout(buttonColumn);  // ボタン（左側）
 //   rightPanelLayout->addWidget(rightPanel);    // メイン右パネル

//    mainSplitter = new QSplitter(Qt::Horizontal, this);
//    mainSplitter->addWidget(editor);
//    mainSplitter->addWidget(rightPanelContainer);
//    mainSplitter->setStretchFactor(0, 1);
//    mainSplitter->setStretchFactor(1, 0);

//    mainSplitter->setSizes({800, 300});  // 初期サイズ

//    centralLayout->addWidget(mainSplitter);
//    setCentralWidget(centralWidget);

    // 初期状態：右パネル開く、左パネル閉じる
//    leftPanel->hide();

//    centralLayout->addWidget(leftPanel);
//    centralLayout->addWidget(editor, 1);
//    centralLayout->addWidget(rightPanel);
    setCentralWidget(editor);

#if 0
	// 左トグルボタン
    leftToggleButton = new QToolButton(this);
    leftToggleButton->setText("▶");
    leftToggleButton->setFixedSize(24, 24);
    connect(leftToggleButton, &QToolButton::clicked, this, &MainWindow::toggleLeftPanel);
#endif
    // 右トグルボタン
//    rightToggleButton = new QToolButton(this);
//    rightToggleButton->setText("◀");
//    rightToggleButton->setFixedSize(24, 24);
//    connect(rightToggleButton, &QToolButton::clicked, this, &MainWindow::toggleRightPanel);

#endif
#else

	rightPanel = new RightPanelWidget(this);  // インフォ＋辞書パネル

	mainSplitter->addWidget(editor);
	mainSplitter->addWidget(rightPanel);
	mainSplitter->setStretchFactor(0, 1); // 中央を優先して広げる
	mainSplitter->setStretchFactor(1, 0);

	// 初期状態：右パネルを開いておく（または閉じておくなら setSizes({1, 0})）
	mainSplitter->setSizes({800, 300}); // 中央800px、右300px

	setCentralWidget(mainSplitter);

	// ≡ ボタン（右端開閉用）
	QToolButton* toggleRightButton = new QToolButton(this);
	toggleRightButton->setText("≡");
	toggleRightButton->setToolTip("右パネルの開閉");
	toggleRightButton->setFixedSize(24, 24);
	toggleRightButton->move(width() - 28, 4); // 手動配置（必要に応じて調整）

	connect(toggleRightButton, &QToolButton::clicked, this, [=]() {
		QList<int> sizes = mainSplitter->sizes();
		if (sizes[1] < 10) {
			sizes[1] = 300;  // 開く
		} else {
			sizes[1] = 0;    // 閉じる
		}
		mainSplitter->setSizes(sizes);
	});
#endif

#if 0
    QMenu* configMenu = menuBar()->addMenu(tr("設定"));
    QAction* openSettings = new QAction(tr("設定ダイアログを開く"), this);
    configMenu->addAction(openSettings);
    connect(openSettings, &QAction::triggered, this, [this]() {
        SettingsDialog dlg(this);
        dlg.exec();
        if (editor) editor->refreshTeikeibun();
        if (editor && editor->textCanvas())
            editor->textCanvas()->setDarkMode(
                ProfileManager::instance().settings().other.selBackColorBlack);
    });
#endif
//	infoWindow = new InfoWindow(this);

// メインウインドウのスクリーン座標を取得
//	QPoint mainTopLeft = this->mapToGlobal(QPoint(0, 0));
//	QSize mainSize = this->size();
//	QSize infoSize = infoWindow->sizeHint();  // または固定サイズ指定後の size()

// メインウィンドウの右外側に配置（上端揃え）
//	QPoint infoPos(mainTopLeft.x() + mainSize.width(), mainTopLeft.y());

//	infoWindow->move(infoPos);
//	infoWindow->show();

    loadSettings();
    editor->loadSettings();
    editor->textCanvas()->loadSettings();
    // selBackColorBlack 設定を TextCanvas に反映
    editor->textCanvas()->setDarkMode(
        ProfileManager::instance().settings().other.selBackColorBlack);
    // MainWindow へのポインタを TextCanvas に明示的に渡す
    editor->textCanvas()->setMainWindow(this);
#if 0
        this->setMenuBar(nullptr);  // メニューバーを非表示にする

        QToolButton* menuButton = new QToolButton(this);
        menuButton->setText("≡");
        menuButton->setToolTip("メニュー");
        menuButton->setPopupMode(QToolButton::InstantPopup);

        QMenu* menu = new QMenu(menuButton);
        menu->setStyleSheet("QMenu { border: 1px solid #808080; }");
        QAction* openSettings = menu->addAction(tr("設定ダイアログを開く"));
        QAction* aboutAction = menu->addAction(tr("バージョン情報"));

        connect(openSettings, &QAction::triggered, this, [this]() {
            SettingsDialog dlg(this);
            dlg.exec();
            if (editor) editor->refreshTeikeibun();
            if (editor && editor->textCanvas())
                editor->textCanvas()->setDarkMode(
                    ProfileManager::instance().settings().other.selBackColorBlack);
            if (infoWindow) infoWindow->applyInfoWinLinesLimit();
        });

        connect(aboutAction, &QAction::triggered, this, []() {
            // __DATE__ は "Mmm dd yyyy" 形式のコンパイル時定数。末尾4文字がビルド年。
            static const QString buildYear = QString(__DATE__).right(4);
            QMessageBox::about(nullptr, QObject::tr("qtMeCabon バージョン情報"),
                QObject::tr("qtMeCabon2\nバージョン: %1\nBuild: %2\nCopyright (C) 2025-%3")
                    .arg(APP_VERSION, APP_BUILD_REVISION, buildYear));
        });

        menuButton->setMenu(menu);
        menuButton->setFixedSize(30, 30);

        QWidget* topBar = new QWidget(this);
        QHBoxLayout* topLayout = new QHBoxLayout(topBar);
        topLayout->setContentsMargins(0, 0, 0, 0);
        topLayout->addStretch();
//        topLayout->addWidget(menuButton);

        QWidget* central = new QWidget(this);
        QVBoxLayout* layout = new QVBoxLayout(central);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(topBar);

        setCentralWidget(central);
#endif

}
#endif

void MainWindow::closeEvent(QCloseEvent* event)
{
	QApplication::setOverrideCursor(Qt::WaitCursor);
    auto canvas = editor->textCanvas();
    const bool asyncBusy = canvas && canvas->asyncBusy;
    // Web小説取得中（HTTPリクエストが飛んでいる最中）にアプリを閉じると、
    // 話の途中でファイル出力が打ち切られたりレジューム情報が不整合になるため、
    // 取得完了まで終了を待つ。
    const bool fetchBusy = WebNovelFetchDialog::isAnyFetchInProgress();
    if (asyncBusy || fetchBusy) {
        event->ignore();
		waitingForClose = true;
		userCancelledWaiting = false;

		if (!waitingBox) {
			QMessageBox* box = new QMessageBox(QMessageBox::Information,
				tr("読み込み中"),
				(fetchBusy && !asyncBusy)
					? tr("Web小説を取得中です。\n取得が完了するまでお待ちください。\n")
					: tr("ファイルを読み込み中です。\n中断可能になるまでお待ちください。\n"),
				QMessageBox::NoButton,
				this);

			waitingBox = box;

			connect(box, &QMessageBox::rejected, this, [=]() {
				waitingForClose = false;
				userCancelledWaiting = true;
				if (TextCanvas* canvas = editor->textCanvas())
					canvas->requestAsyncAbort();  // 非同期処理に中止要求（なければ空でもOK）
				waitingBox = nullptr;
			});

			box->show();
		}

		if (fetchBusy && !fetchWaitPollActive) {
			// Web取得の完了はQNetworkReply::finished()（GUIスレッドのイベントループ依存）で
			// しか検知できず、asyncBusyのようにワーカースレッド側からclose()を再試行して
			// もらうpush通知の仕組みがない。ここではポーリングで完了を検知し、
			// 自動的にclose()を再試行する（ブロッキングsleepは使わない＝イベントループを
			// 止めるとfinished()シグナル自体が届かなくなるため）。
			fetchWaitPollActive = true;
			QTimer* poll = new QTimer(this);
			connect(poll, &QTimer::timeout, this, [=]() {
				if (userCancelledWaiting || !WebNovelFetchDialog::isAnyFetchInProgress()) {
					poll->stop();
					poll->deleteLater();
					fetchWaitPollActive = false;
					if (waitingForClose && !userCancelledWaiting) {
						this->close();  // 再試行（まだasyncBusyなら再度ここに来て待つ）
					}
				}
			});
			poll->start(300);
		}

		QApplication::restoreOverrideCursor();
        return;
    }
	// スレッドの停止前に infoWindow へのシグナルを全断切する。
	// MecabParserThread はポーズ中も mecabLineParsed を emit し続けるため、
	// runFlags が 0 になった直後にシグナルが飛び込み、削除済みオブジェクトに
	// アクセスするレースコンディションを防ぐ。
	// 起動時VOICEVOX先読みが実行中のままQApplication/QLibraryを破棄すると、
	// ワーカーがCore関数を呼んでいる途中でDLLが解放される競合が起きる。
	// 先読み完了を待ち、Synthesizer/OpenJTalkを破棄してから終了する。
	if (startupVvoxPreloadWatcher_) {
		QObject::disconnect(startupVvoxPreloadWatcher_, nullptr, this, nullptr);
		startupVvoxPreloadWatcher_->waitForFinished();
		delete startupVvoxPreloadWatcher_;
		startupVvoxPreloadWatcher_ = nullptr;
	}
	if (VoiceVoxCoreWrapper::instance().isLoaded())
		VoiceVoxCoreWrapper::instance().unloadLibrary();

	if (infoWindow) {
		QObject::disconnect(nullptr, nullptr, infoWindow, nullptr);
	}

	auto state = PlayStateManager::instance().getPlayState();
	if (state == PlayState::Play || state == PlayState::Pause) {
        PlayStateManager::instance().setPlayState(PlayState::PreStop);

		// ★ 2026-08-13: runFlagsが0になるまでGUIスレッドをブロッキングsleepで待つと、
		//   ワーカースレッドが何らかの理由（例: VoiceVox話者未選択時の異常終了）で
		//   ビットをクリアせず終了した場合にアプリ終了操作自体が完全無応答になる不具合が
		//   実機で発生した。fetchBusy待ちと同じくevent->ignore()+QTimerポーリングに変更し、
		//   タイムアウト時は強制クリアして終了を続行する（イベントループを止めない）。
		if (runFlags.load() != 0) {
			event->ignore();
			QApplication::restoreOverrideCursor();
			if (!runFlagsWaitPollActive) {
				runFlagsWaitPollActive = true;
				auto elapsed = std::make_shared<QElapsedTimer>();
				elapsed->start();
				QTimer* poll = new QTimer(this);
				connect(poll, &QTimer::timeout, this, [=]() {
					if (runFlags.load() == 0 || elapsed->elapsed() > 5000) {
						if (runFlags.load() != 0) {
							qWarning() << "[closeEvent] runFlags timeout, forcing clear. remaining=" << runFlags.load();
							runFlags.store(0);
						}
						poll->stop();
						poll->deleteLater();
						runFlagsWaitPollActive = false;
						this->close();  // 再試行
					}
				});
				poll->start(100);
			}
			return;
		}
    }
    if (infoWindow) {
        infoWindow->close();  // 強制終了
        delete infoWindow;
        infoWindow = nullptr;
    }
	if (editor->textCanvas()) {
		editor->textCanvas()->confirmClose(this);  // sessionHistoryへ追加（saveSettings前に必須）
		editor->textCanvas()->updateMruLine();
		editor->textCanvas()->saveSettings();
	}

#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
	if (editor->textCanvas()->wakatiWidget_) {
		// ジオメトリを保存してから閉じる
		ProfileManager::instance().settings().oper.WakatiCorrctGeo =
			editor->textCanvas()->wakatiWidget_->saveGeometry();
		editor->textCanvas()->wakatiWidget_->closeForAppShutdown();
		editor->textCanvas()->wakatiWidget_->hide();
		editor->textCanvas()->wakatiWidget_->deleteLater();
	}
#endif
	editor->saveSettings();
	saveSettings();
	QApplication::restoreOverrideCursor();
	ProfileManager::instance().save();  // ここで明示的に保存

    event->accept();
}

void MainWindow::loadSettings()
{
    // ジオメトリ復元は showEvent() の初回に行う（Windows ではフレームサイズが
    // show() 前は未確定のため、コンストラクタ時の move/resize が効かない）
    SettingValues& settings = ProfileManager::instance().settings();
    if (settings.oper.mainWindowWidth <= 0 || settings.oper.mainWindowHeight <= 0) {
        // 初回起動: デフォルトサイズを画面高さ 80% でキャップ
        QScreen* screen = QGuiApplication::primaryScreen();
        int maxH = screen ? screen->availableGeometry().height() * 80 / 100 : 800;
        resize(800, std::min(600, maxH));
    }
}

void MainWindow::saveSettings()
{
    auto& oper = ProfileManager::instance().settings().oper;
    oper.mainWindowX = x();
    oper.mainWindowY = y();
    oper.mainWindowWidth = width();
    oper.mainWindowHeight = height();
}

void MainWindow::resizeEvent(QResizeEvent* event)
{
    QMainWindow::resizeEvent(event);
#if 0

    // 左ボタンを縦中央に移動
    int h = leftEdgeFrame->height();
    if (leftToggleButton)
        leftToggleButton->move(0, (h - leftToggleButton->height()) / 2);

    // 右ボタンも同様
    h = rightEdgeFrame->height();
    if (rightToggleButton)
        rightToggleButton->move(0, (h - rightToggleButton->height()) / 2);
#endif
}

#if 0
void MainWindow::toggleLeftPanel()
{
    bool visible = leftPanel->isVisible();
    leftPanel->setVisible(!visible);
    leftToggleButton->setText(visible ? "▶" : "◀");
    resizeEvent(nullptr); // 位置更新
}

void MainWindow::toggleRightPanel()
{
    if (rightPanel->isVisible()) {
        rightPanel->hide();
    } else {
        rightPanel->show();
    }
}


void MainWindow::toggleLeftPanel() {
    if (leftPanel->isVisible()) {
        leftPanel->hide();
    } else {
        leftPanel->show();
    }
}
#endif

void MainWindow::showEvent(QShowEvent* event) {
    static bool first = true;
	const SettingValues& settings = ProfileManager::instance().settings();
    QMainWindow::showEvent(event);

    if (first) {
        // show() 後に位置・サイズ復元（Windows ではフレームサイズが show 後に確定する）
        if (settings.oper.mainWindowWidth > 0 && settings.oper.mainWindowHeight > 0) {
            resize(settings.oper.mainWindowWidth, settings.oper.mainWindowHeight);
            move(settings.oper.mainWindowX, settings.oper.mainWindowY);
            ensureOnScreen(this);
        }

        // 常にWakatiWidget分の左スペースを確保（保存位置の有無に関わらず）
        {
            constexpr int wakatiReserved = 380;  // 350pxクライアント幅 + 枠約16px + 隙間14px
            QScreen* sc = this->screen() ? this->screen() : QGuiApplication::primaryScreen();
            QRect avail = sc ? sc->availableGeometry() : QRect(0, 0, 1920, 1080);
            QRect cur = this->frameGeometry();
            if (cur.left() < avail.left() + wakatiReserved)
                this->move(avail.left() + wakatiReserved, cur.top());
        }
    }

    if (!infoWindow) {
        infoWindow = new InfoWindow(this);
		bool ok = connect(editor, &WindowedTextEditor::mecabThreadReady,
				this, [this](MecabParserThread* thread) {
					connect(thread, &MecabParserThread::mecabLineParsed,
							infoWindow, &InfoWindow::appendMecabLine);
				});
		connect(editor->canvas, &TextCanvas::requestMecabAnalysis,
				infoWindow, &InfoWindow::analyzeAll);
		connect(editor->canvas, &TextCanvas::requestNBestAnalysis,
				infoWindow, &InfoWindow::showNBest);
        qWarning() << "connect::" << ok;
        // 辞書ビルド中は WakatiCorrectionWidget の MeCab 依存機能を無効化 + Play ボタン無効化
        connect(infoWindow, &InfoWindow::mecabAvailabilityChanged,
                this, [this](bool available) {
#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
            WakatiCorrectionWidget* w = editor->textCanvas()->wakatiWidget_.get();
            if (w) w->setMecabBuildActive(!available);
#endif
            if (editor)
                editor->setPlayButtonEnabled(available);
        });
		infoWindow->setAttribute(Qt::WA_DontShowOnScreen, true);
		infoWindow->hide();

		if (settings.oper.infoWindowX >= 0 && settings.oper.infoWindowY >= 0) {
			// 前回位置・サイズを復元
			infoWindow->resize(settings.oper.infoWindowWidth, settings.oper.infoWindowHeight);
			infoWindow->move(settings.oper.infoWindowX, settings.oper.infoWindowY);
			ensureOnScreen(infoWindow);
		} else {
			// 初回起動: 3パネル想定で中央配置、高さを画面の 80% でキャップ
			QScreen* screen = this->screen();
			if (!screen) screen = QGuiApplication::primaryScreen();
			QRect screenGeometry = screen->availableGeometry();
			int maxH = screenGeometry.height() * 80 / 100;

			int infoW = settings.oper.infoWindowWidth;
			int infoH = std::min(this->geometry().height(), maxH);
			infoWindow->resize(infoW, infoH);

			int mainW = this->geometry().width();
			int mainH = this->geometry().height();
			if (mainH > maxH) {
				// 実際の高さが画面の80%を超える場合は、はみ出し防止のため実サイズもキャップする
				mainH = maxH;
				this->resize(mainW, mainH);
			}
			constexpr int wakatiReservedWidth = 360;
			int totalW = wakatiReservedWidth + mainW + infoW;
			int startX = screenGeometry.center().x() - totalW / 2;
			int topY   = screenGeometry.center().y() - mainH / 2;
			if (startX < 0) startX = 0;
			if (topY < screenGeometry.top()) topY = screenGeometry.top();
			if (topY + mainH > screenGeometry.bottom())
				topY = screenGeometry.bottom() - mainH;  // 保険: それでも下端がはみ出す場合の最終クランプ

			this->move(startX + wakatiReservedWidth, topY);
			infoWindow->move(startX + wakatiReservedWidth + mainW, topY);
		}
	}

	infoWindow->setAttribute(Qt::WA_DontShowOnScreen, false);
    infoWindow->show();
    if (first) {	// 辞書更新が不要な場合だけ、VOICEVOXのモデルをバックグラウンドで先読みする
        first = false;
        // 起動時辞書更新チェック（CSVやコーパスが sys.dic より新しければ確認）
        QTimer::singleShot(500, this, [this]() {
            const auto& currentSettings = ProfileManager::instance().settings();
            const bool rebuildRequired = currentSettings.oper.needDictIndexRetry
                                      || isDictRebuildRequired();
            if (rebuildRequired) {
                QString msg = tr("CSV またはコーパスが更新されています。\n辞書をビルドしますか？\n"
                                  "（Ctrl+Alt を押しながら「はい」を押すと corpus_large を強制フルリビルドします）");
                if (isCorpusLargeChangedSinceCheckpoint()) {
                    msg += tr("\n\n⚠ corpus_large が前回のビルド以降に変更されています。"
                              "通常ビルド（チェックポイントから再開）だと変更前後の学習結果が混在するおそれがあるため、"
                              "Ctrl+Alt を押しながら「はい」を押して強制フルリビルドすることをお勧めします。");
                }
                auto ret = QMessageBox::question(this, tr("辞書の更新"), msg,
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
                if (ret == QMessageBox::Yes && infoWindow)
                    infoWindow->onDictBuildTriggered();
                return;
            }

            if (currentSettings.ttsSelector != TTSNAME::VVoxCore)
                return;

            // 初回起動や公開テスト環境では、VOICEVOX本体やVVMがまだ配置・設定
            // されていないことがある。その場合は失敗すると分かっている先読みを
            // 起動せず、実際に再生しようとした時の既存案内に任せる。
            const QString appDir = QCoreApplication::applicationDirPath();
            const bool hasCoreDll = QFileInfo::exists(
                appDir + "/" + VoiceVoxCoreWrapper::CORE_DLL_NAME);
            const bool hasOnnxDll = QFileInfo::exists(
                appDir + "/" + VoiceVoxCoreWrapper::ONNXRUNTIME_DLL_NAME);
            const QDir vvmDir(currentSettings.vvox.vvmDir);
            const bool hasVvm = !currentSettings.vvox.vvmDir.isEmpty()
                && vvmDir.exists()
                && !vvmDir.entryInfoList({"*.vvm"}, QDir::Files).isEmpty();
            if (!hasCoreDll || !hasOnnxDll || !hasVvm) {
                qInfo() << "[VoiceVox] startup preload skipped:"
                        << "core=" << hasCoreDll
                        << "onnx=" << hasOnnxDll
                        << "vvm=" << hasVvm;
                return;
            }

            // initialize() はDLLだけでなく OpenJTalk、ONNX Runtime、選択中VVMも読み込む。
            // UIを固めないよう画面表示後に別スレッドで行う。辞書ビルド側は再生停止を
            // 確認してから unloadLibrary() するため、後で手動ビルドしても解放できる。
            const int speakerId = currentSettings.vvox.speakerId;
            const bool useGpu = currentSettings.vvox.useGpu;
            startupVvoxPreloadWatcher_ = new QFutureWatcher<bool>(this);
            auto* watcher = startupVvoxPreloadWatcher_;
            connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher]() {
                if (!watcher->result())
                    qWarning() << "[VoiceVox] startup model preload failed:"
                               << VoiceVoxCoreWrapper::instance().lastErrorDetail();
				if (startupVvoxPreloadWatcher_ == watcher)
					startupVvoxPreloadWatcher_ = nullptr;
                watcher->deleteLater();
            });
            watcher->setFuture(QtConcurrent::run([speakerId, useGpu]() {
                auto& voicevox = VoiceVoxCoreWrapper::instance();
                return voicevox.ensureInitialized()
                    && voicevox.initialize(speakerId, useGpu);
            }));
        });
    }
}

void MainWindow::onConsoleDisplayState()
{
    if (editor) {
        editor->onMonitorDisplayOff();
    }
}


void MainWindow::onAboutboxRequested()
{
}

void MainWindow::refreshTeikeibun()
{
    if (editor) editor->refreshTeikeibun();
}

void MainWindow::openSettingsDialog()
{
    SettingsDialog dlg(this);
    dlg.exec();
    if (editor) editor->refreshTeikeibun();
    if (editor && editor->textCanvas())
        editor->textCanvas()->setDarkMode(
            ProfileManager::instance().settings().other.selBackColorBlack);
    if (infoWindow) infoWindow->applyInfoWinLinesLimit();
}

QString MainWindow::getSelectedText() const
{
    if (editor && editor->canvas)
        return editor->canvas->getSelectedText();
    return QString();
}

