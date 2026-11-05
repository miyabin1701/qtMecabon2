// WindowedTextEditor.cpp（独立エディタ用）
#include "WindowedTextEditor.h"
#include "mainwindow.h"
#include "TeikeibunWindow.h"
#include "TextCanvas.h"
#include "decodefileautoencoding.h"
#include "PlayState.h"
#include "Globals.h"
#include "profilemanager.h"
#include "VoiceVoxTtsEngine.h"
#include "VoiceVoxCoreWrapper.h"
#include "VoiceVoxApiSwitch.h"
#include "SapiTtsEngine.h"
#include "settingValuesQt.h"
#include <memory>
#include <QDir>
#include <QtConcurrent/QtConcurrent>
#include <windows.h>
#include <thread>
#include <chrono>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QDial>
#include <QLineEdit>
#include <QLabel>
#include <QPainter>
#include <QTimer>
#include <QElapsedTimer>
#include <QMessageBox>
#include <QDialog>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QSettings>
#include <QThread>
#include <QCoreApplication>
#include <QEventLoop>
#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <algorithm>

//using namespace PlayStateController;

namespace {
void warnWithSettingsButton(QWidget* widget, const QString& title, const QString& message);
}

WindowedTextEditor::WindowedTextEditor(QWidget* parent)
    : QWidget(parent) {
//    , zoomInButton(nullptr),
//      zoomOutButton(nullptr),
//      zoomHoverTimer(new QTimer(this)) {

//    zoomInButton = new QPushButton("A＋", this);
//    zoomOutButton = new QPushButton("A−", this);
//    zoomInButton->hide();
//    zoomOutButton->hide();

//    setupZoomButtons();
//    zoomHoverTimer->setSingleShot(true);
//    zoomHoverTimer->setInterval(2000); // 2秒
//    connect(zoomHoverTimer, &QTimer::timeout, this, &WindowedTextEditor::showZoomButtons);

    setMouseTracking(true);
    canvas = new TextCanvas(this);
    canvas->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    canvas->setMinimumHeight(0);  // 最低200px確保
//    canvas->setMinimumHeight(200);  // 最低200px確保
//    canvas->setStyleSheet("background-color: yellow;");  // 枠が見えるようにする
    canvas->setMouseTracking(true);
    canvas->installEventFilter(this);

    // ==== 下部ボタンスペース ====
    buttonPanel = new QWidget(this);
    auto* buttonLayout = new QHBoxLayout(buttonPanel);
    buttonLayout->setContentsMargins(5, 2, 5, 2);

    volumeDial = new QDial();
    volumeDial->setRange(0, 100);
//    volumeDial->setValue(50);
    volumeDial->setValue(volumeLevel);  // ← ダイヤルと連動
    volumeDial->setFixedSize(40, 40);
    volumeDial->setNotchesVisible(true);   // ← これが目盛表示
    volumeDial->setPageStep(5);            // ← 5刻みの目盛
    buttonLayout->addWidget(volumeDial);
    connect(volumeDial, &QDial::valueChanged,
            this, &WindowedTextEditor::onDialValueChanged);

    // 定型文ボタン（設定で有効のときのみ表示）
    teikeibunButton = new QToolButton();
    teikeibunButton->setText(tr("定型"));
    teikeibunButton->setFixedSize(70, 40);
    teikeibunButton->setToolTip(tr("定型文"));
    teikeibunButton->setVisible(ProfileManager::instance().settings().teikeibun.enabled);
    buttonLayout->addWidget(teikeibunButton);

    // 定型文ウィンドウ生成
    teikeibunWindow = new TeikeibunWindow(this);
    connect(teikeibunButton, &QToolButton::clicked,
            this, &WindowedTextEditor::onTeikeibunButtonClicked);
    connect(teikeibunWindow, &TeikeibunWindow::phraseSelected,
            this, &WindowedTextEditor::onTeikeibunPhraseSelected);
    connect(teikeibunWindow, &TeikeibunWindow::windowClosedByUser, this, [this]() {
        // ×ボタンで閉じた → 先に Idle にしてから stop()（StoppedState シグナルのガードが効くように）
        ++ttsGeneration_;  // 進行中のフレーズ再生があればループ再開を無効化
        teikeibunState_ = TeikeibunPlayState::Idle;
        teikeibunPendingPhrase_.clear();
        if (bellPlayer_) bellPlayer_->stop();  // Idle セット後なので onBellPlayerFinished は無視される
    });

    // bellAudioSink_ は再生時に都度生成する

    buttonLayout->addStretch();
    searchBox = new QLineEdit();
    searchBox->setPlaceholderText("検索...");
    searchBox->setFixedWidth(200);
    buttonLayout->addWidget(searchBox);

    // 単独の「検索」実行ボタンは↑（前を検索）ボタンと機能が重複していたため統合。
    // Enter/このボタンで前を検索、↓ボタンで次を検索。サイズも↑↓で揃える
    searchUpButton = new QToolButton();
    searchUpButton->setText(QStringLiteral("↑"));
    searchUpButton->setToolTip(tr("前を検索"));
    searchUpButton->setFixedWidth(28);
    buttonLayout->addWidget(searchUpButton);

    searchDownButton = new QToolButton();
    searchDownButton->setText(QStringLiteral("↓"));
    searchDownButton->setToolTip(tr("次を検索"));
    searchDownButton->setFixedWidth(28);
    buttonLayout->addWidget(searchDownButton);

    buttonLayout->addStretch();
    connect(searchUpButton, &QToolButton::clicked, this, [this]() { onSearchDirectionClicked(false); });
    connect(searchBox, &QLineEdit::returnPressed, this, [this]() { onSearchDirectionClicked(false); });
    connect(searchDownButton, &QToolButton::clicked, this, [this]() { onSearchDirectionClicked(true); });

    playPauseButton = new QPushButton("▶");
    stopButton = new QPushButton("■");
    buttonLayout->addWidget(playPauseButton);
    buttonLayout->addWidget(stopButton);
	connect(playPauseButton, &QPushButton::clicked,
			this, &WindowedTextEditor::onPlayPauseClicked);

	// Pause中、Key_Rightで既にポーズ位置へ戻っている状態からもう一度Key_Rightを
	// 押すと再生再開したいという要望対応。Playボタンと同じ処理（Pause中なら
	// resume分岐）を呼ぶだけでよい。
	connect(canvas, &TextCanvas::resumePlaybackRequested,
			this, &WindowedTextEditor::onPlayPauseClicked);

	connect(stopButton, &QPushButton::clicked,
			this, &WindowedTextEditor::onStopClicked);
	connect(&PlayStateManager::instance(), &PlayStateManager::playStateChanged,
			this, &WindowedTextEditor::onPlayStateChanged);
	PlayStateManager::instance().setPlayState(PlayState::Stop);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);
    mainLayout->addWidget(canvas, 1);
    mainLayout->addWidget(buttonPanel, 0);

    canvas->setDarkMode(false);
//    canvas->setDarkMode(true);
    setLayout(mainLayout);
//    setAcceptDrops(true);
    setAcceptDrops(false);  // TextCanvas にドロップ処理を任せる
#if 0
    // test
    zoomInButton->move(width() / 2 + 10, height() - 35);
    zoomOutButton->move(width() / 2 - 40, height() - 35);
    zoomInButton->show();
    zoomOutButton->show();
    zoomInButton->raise();
    zoomOutButton->raise();
#endif
    setMinimumSize(0, 0);  // ← 明示的に最小サイズをゼロに解放//    QTimer::singleShot(0, this, &WindowedTextEditor::positionZoomButtons);
    playbackThread = new PlaybackThread(&playbackQueue, this);

    // 100msごとにチェックするタイマー（連続）
    QTimer* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &WindowedTextEditor::onUpdateTimerTimeout);
    timer->start(1000);  // 100ms周期
    // 再生行通知を受けて処理（例：カーソル移動）
#if 0
	connect(playbackThread, &PlaybackThread::linePlaybackStarted,
            this, &WindowedTextEditor::onLinePlaybackStarted, Qt::QueuedConnection);
	connect(ttsSynthesisThread, &TtsSynthesisThread::linePlaybackStarted,
			this, &WindowedTextEditor::onLinePlaybackStarted,
			Qt::QueuedConnection);
#endif
}

WindowedTextEditor::~WindowedTextEditor()
{
	if (canvas) {
		canvas->asyncAbortRequested = true;
		while (canvas->asyncBusy) {
			QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
			QThread::msleep(10);
		}
	}
	while ((runFlags.load() & ThreadBit::Thread_Playback) != 0) {
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}
	delete playbackThread;
	if (mecabThread && mecabThread->isRunning()) {
		auto currentState = PlayStateManager::instance().getPlayState();
		if (currentState != PlayState::Stop && currentState != PlayState::PreStop) {
			PlayStateManager::instance().setPlayState(PlayState::PreStop);
		}
		mecabThread->wait();			// 終了待ち（安全）
		mecabThread->deleteLater();		// ← これが抜けている
		mecabThread = nullptr;			// deleteLater() に任せるならこれは不要
	}
    qDebug() << "WindowedTextEditor exit:" << this;
 }

#if 0
void WindowedTextEditor::positionZoomButtons() {
    if (!zoomInButton || !zoomOutButton || !canvas) return;

    int margin = 8;
    QPoint bottomRight = canvas->mapTo(this, canvas->rect().bottomRight());
    int x1 = bottomRight.x() - zoomInButton->width() - margin;
    int x2 = bottomRight.x() - zoomInButton->width() * 2 - margin - 4;
    int y  = bottomRight.y() - zoomInButton->height() - margin;

    zoomInButton->move(x1, y);
    zoomOutButton->move(x2, y);
}
#endif

void WindowedTextEditor::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
//    positionZoomButtons();
    // ウィンドウサイズ変更時にもボタン位置を再配置
//    if (zoomInButton->isVisible() || zoomOutButton->isVisible())
//        showZoomButtons();
    update();
}

#include <QFile>
#include <QTextStream>
#include <QFileInfo>
#include <QMainWindow>
#include <QMenu>

#if 1
bool WindowedTextEditor::loadFile(const QString& filename) {
    QFile f(filename);
    if (!f.open(QIODevice::ReadOnly)) return false;
    f.close();

    currentFilename = filename;

    if (canvas) {
        canvas->setFile(filename);  // ★ クラスタ読み込みの初期化
    }

    emit fileLoaded();
    return true;
}

#else
bool WindowedTextEditor::loadFile(const QString& filename) {
    QFile f(filename);
    if (!f.open(QIODevice::ReadOnly)) return false;

    file.setFileName(filename);
    file.open(QIODevice::ReadOnly);
    currentFilename = filename;

    lineOffsets.clear();
    qint64 offset = 0;
    QVector<QString> visibleText;

    while (!file.atEnd()) {
        LineEntry entry;
        entry.offset = offset;
        entry.lineNo = lineOffsets.size();
        lineOffsets.append(entry);

        QByteArray line = file.readLine();
        visibleText.append(QString::fromUtf8(line));
        offset += line.length();
    }

    if (canvas) {
        canvas->setLines(visibleText);
    }

    emit fileLoaded();
    return true;
}
#endif

QString WindowedTextEditor::getLine(int lineNo) {
    if (lineNo < 0 || lineNo >= lineOffsets.size()) return "";
    file.seek(lineOffsets[lineNo].offset);
    QByteArray raw = file.readLine();
    return QString::fromUtf8(raw);
}

QVector<LineEntry> WindowedTextEditor::visibleLines(int startLine, int count) const {
    QVector<LineEntry> result;
    for (int i = 0; i < count && (startLine + i) < lineOffsets.size(); ++i) {
        result.append(lineOffsets[startLine + i]);
    }
    return result;
}

QMenu* WindowedTextEditor::createContextMenu(QWidget* parent) {
    QMenu* menu = new QMenu(parent);
    menu->setStyleSheet("QMenu { border: 1px solid #808080; }");
    menu->addAction("ジャンプ...");
    return menu;
}

void WindowedTextEditor::handleFileDrop(const QStringList& files) {
    if (!files.isEmpty()) {
        loadFile(files.first());
    }
}

void WindowedTextEditor::handleTextDrop(const QString& text) {
    Q_UNUSED(text);
    // 実装は任意
}

QString WindowedTextEditor::getCurrentFilename() const {
    return currentFilename;
}

#if 0
void WindowedTextEditor::setupZoomButtons()
{
    zoomInButton->hide();
    zoomOutButton->hide();

    connect(zoomInButton, &QPushButton::clicked, [=]() {
        QFont f = font();
        f.setPointSize(f.pointSize() + 1);
        setFont(f);
        update();
    });

    connect(zoomOutButton, &QPushButton::clicked, [=]() {
        QFont f = font();
        f.setPointSize(std::max(1, f.pointSize() - 1));
        setFont(f);
        update();
    });
}
#endif

void WindowedTextEditor::mouseMoveEvent(QMouseEvent *event)
{
#if 0
    QRect zoomButtonArea = QRect(width() / 2 - 60, height() - 50, 120, 50);

    if (zoomButtonArea.contains(event->pos()) ||
        zoomInButton->underMouse() || zoomOutButton->underMouse()) {
        if (!zoomHoverTimer->isActive()) {
            zoomHoverTimer->start();  // 2秒後に表示
        }
    } else {
        zoomHoverTimer->stop();
        hideZoomButtons();
    }
#endif
}

void WindowedTextEditor::leaveEvent(QEvent *)
{
//    zoomHoverTimer->stop();
//    hideZoomButtons();
}

#if 0
void WindowedTextEditor::showZoomButtons()
{
    int buttonY = canvas->y() + canvas->height() - 35;
    int buttonHeight = zoomInButton->sizeHint().height();
    int buttonWidth = zoomInButton->sizeHint().width();

    int spacing = 10;  // ボタン間の間隔

    int centerX = width() / 2;
    zoomOutButton->move(centerX - buttonWidth - spacing / 2, buttonY);
    zoomInButton->move(centerX + spacing / 2, buttonY);

    zoomOutButton->raise();
    zoomInButton->raise();
    zoomOutButton->show();
    zoomInButton->show();
}

void WindowedTextEditor::hideZoomButtons()
{
    zoomInButton->hide();
    zoomOutButton->hide();
}
#endif

bool WindowedTextEditor::eventFilter(QObject *obj, QEvent *event)
{
#if 0
    if (obj == canvas && event->type() == QEvent::MouseMove) {
        QMouseEvent* mouseEvent = static_cast<QMouseEvent*>(event);
        QPoint pos = mouseEvent->pos();  // canvas内座標

               // canvasの下端 40px を横いっぱいホバーエリアに設定
        QRect canvasRect = canvas->rect();
        QRect hoverArea(0, canvasRect.height() - 40, canvasRect.width(), 40);

        if (hoverArea.contains(pos)) {
            if (!zoomHoverTimer->isActive()) {
                zoomHoverTimer->start();  // 2秒後に表示
            }
        } else {
            zoomHoverTimer->stop();
            hideZoomButtons();
        }
        return true;
    }
#endif
    return QWidget::eventFilter(obj, event);
}

void WindowedTextEditor::dragEnterEvent(QDragEnterEvent *event)
{
    event->ignore();  // もしくは setAcceptDrops(false); を使って完全移譲
//    if (event->mimeData()->hasUrls()) {
//        QList<QUrl> urls = event->mimeData()->urls();
//        if (!urls.isEmpty() && urls.first().toLocalFile().endsWith(".txt", Qt::CaseInsensitive)) {
//            event->acceptProposedAction();
//        }
//    }
}

void WindowedTextEditor::dropEvent(QDropEvent *event)
{
    event->ignore();  // 同上
#if 0
    const QMimeData* mime = event->mimeData();

           // テキストドロップ対応（コピー＆ペーストなど）
    if (mime->hasText() && !mime->hasUrls()) {
        QString droppedText = mime->text();
        if (!droppedText.isEmpty() && canvas) {
            if (canvas->hasSelection()) {
                canvas->replaceSelectionWithText(droppedText);
            } else {
                canvas->insertTextAtCursor(droppedText);
            }
        }
        return;
    }

           // ファイルドロップ対応
    if (event->mimeData()->hasUrls()) {
        QList<QUrl> urlList = event->mimeData()->urls();
        if (urlList.isEmpty()) { return; }
        QString filePath = urlList.first().toLocalFile();
        if (!filePath.isEmpty()) { return; }
        int codepage = detectFileCodePage(filePath);
        if (codepage == -1) {
            QMessageBox::warning(this, tr("読み込み失敗"),
                                 tr("このファイルは対応していない文字コード形式です。"));
            return;
        }
        QFileInfo info(filePath);
        QString ext = info.suffix().toLower();

        if (ext == "pdf") {
            // 将来的に「小説家になろう PDF」専用処理へ
            QString originalPath = filePath;

            // 変換後の .txt パスを決定
            QString txtPath = filePath;
            txtPath.replace(QRegularExpression("\\.pdf$", QRegularExpression::CaseInsensitiveOption), ".txt");

                   // 外部ツールで変換（例: pdftotext）
//            QProcess process;
//            process.start("pdftotext", QStringList() << filePath << txtPath);
//            if (!process.waitForFinished() || !QFile::exists(txtPath)) {
                QMessageBox::warning(this, tr("PDF変換失敗"),
                                     tr("PDFファイルをテキストに変換できませんでした。"));
                return;
//                }

            filePath = txtPath;
            ext = "txt"; // 変換成功 → 拡張子を明示更新
        }

               // .txt など含め拡張子に関係なく判定・読み込み
        // ファイルを読み込み（デコードなしでバイナリとして）
        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(this, tr("読み込み失敗"),
                                 tr("ファイルを開けませんでした。"));
            return;
        }
        QByteArray raw = file.readAll();
        file.close();

        // コードページに応じてデコード
        QString droppedText;
        switch (codepage) {
        case 65001:
            droppedText = QString::fromUtf8(raw);
            break;
        case 932:
            droppedText = QString::fromLocal8Bit(raw);
            break;
        case 1200:
            droppedText = QString::fromUtf16(reinterpret_cast<const ushort*>(raw.constData()), raw.size() / 2);
            break;
        case 1201:
            droppedText = QStringDecoder(QStringDecoder::Utf16BE).decode(raw);
            break;
        default:
            QMessageBox::warning(this, tr("読み込み失敗"),
                                 tr("この文字コード形式には対応していません。"));
            return;
        }

        // 挿入 or 置換 の確認ダイアログ
        QMessageBox::StandardButton reply = QMessageBox::question(
            this,
            tr("ファイルの読み込み"),
            tr("ファイルをカーソル位置に挿入しますか？\n[はい] 挿入, [いいえ] 置き換え"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No
            );

        if (reply == QMessageBox::Yes && canvas) {
            if (canvas->hasSelection()) {
                canvas->replaceSelectionWithText(droppedText); // ※ここで行ごとに分解
            } else {
                canvas->insertTextAtCursor(droppedText);
            }
        } else {
            // 置き換え → 正式にファイル読み込み
//            fileCodePage = codepage;
            canvas->setFile(filePath, codepage);
        }
    }
#endif
}

void WindowedTextEditor::wheelEvent(QWheelEvent* event)
{
#if 0
    if (!(event->modifiers() & Qt::ControlModifier)) {
        int delta = event->angleDelta().y();
        int step = (delta > 0) ? 1 : -1;

        int proposedValue = std::clamp(volumeLevel + step * 5, 0, 100); // 5刻みで調整
        if (volumeDial) {
            volumeDial->setWrapping(false); // ラップ動作を無効化
            int currentValue = volumeDial->value();
            // volumeLevel を dial で許可された場合のみ更新
//            int currentValue = dial->value();
//            int diff = proposedValue - currentValue;
            // 大きなジャンプ（最小→最大 or 最大→最小）を防ぐ
            qDebug() << "[Volume] currentValue:" << currentValue << "proposedValue:" << proposedValue;
            if (std::abs(proposedValue - currentValue) < 25) {
                volumeDial->setValue(proposedValue);
                volumeLevel = proposedValue;
            } else {
                qDebug() << "[Volume] large jump blocked:" << currentValue << "->" << proposedValue;
            }
        }
        qDebug() << "[Volume] level =" << volumeLevel;
        event->accept();
    } else {
#endif
    QWidget::wheelEvent(event); // Ctrl+ホイールは他に渡す（ズームなど）
//    }
}

// スロット関数（QDialの値が変わったときに呼ばれる）
void WindowedTextEditor::onDialValueChanged(int value)
{	SettingValues& settings = ProfileManager::instance().settings();
    int currentValue = volumeDial->value();
    // 大きなジャンプ（最小→最大 or 最大→最小）を防ぐ
    qDebug() << "[Volume] currentValue:" << currentValue << "value:" << value;
    if (std::abs(value - volumeLevel) > 50) {
        volumeDial->setValue(volumeLevel);
        qDebug() << "[Volume] large jump blocked:" << currentValue << "->" << value;
    } else {
        volumeLevel = value;
    }
	settings.oper.volumeDialValue = volumeLevel;
    // ここに値に応じた処理を書く
    qDebug() << "Dial value changed:" << value;
#if 0
    // 🔽 ここに PlaybackThread への音量設定を追加（例: ダイヤル0〜100 → 1000〜32768）
    if (playbackThread) {
		float volume = volumeLevel / 100.0f;
		playbackThread->setVolume(volume);
        qDebug() << "[Volume] applied to playbackThread:" << volume;
    }
#endif
    // 例: ラベルに表示する
//    volumeDial->setText(QString("現在値: %1").arg(value));
}

TextCanvas* WindowedTextEditor::textCanvas() const {
    return canvas;
}

void WindowedTextEditor::saveSettings()
{
    QSettings settings("YourApp", "TextEditor");
    settings.setValue("editor/volumeLevel", volumeLevel);
}

void WindowedTextEditor::loadSettings()
{
    QSettings settings("YourApp", "TextEditor");
    volumeLevel = settings.value("editor/volumeLevel", 100).toInt();

           // UIに反映（QDial等）
    volumeDial->setValue(volumeLevel);
}

void WindowedTextEditor::onLinePlaybackStarted(int lineNumber) {
    qDebug() << "[Playback] 行番号:" << lineNumber;

    if (canvas) {
        canvas->setPlaybackLine(lineNumber);  // 再生行番号を伝える（仮）
		QCoreApplication::processEvents();  // 明示的にイベント処理（テスト目的）
    }
}

// 読み上げ中の反転表示をチャンク単位（≒1文）で行う。onLinePlaybackStarted()は
// 行全体を反転してしまうため、実際に読み上げているoriginalText（無ければ行全体に
// フォールバック）で範囲を絞り込むselectByOriginalText()を使う。
// 同一行内に同じ文字列が複数回出現する場合（例:「一団と、」が2回登場）に単純な
// オフセット0検索だと常に最初の出現に一致してしまうため、historySearchOffsetForChunk()
// で「前のチャンクの一致終了位置以降」を検索開始位置として渡す（履歴ナビ/誤読レポート
// クリックの反転先解決と同じロジック）。
void WindowedTextEditor::onChunkPlaybackStarted(const PlaybackLineEvent& event) {
    qDebug() << "[Playback] 行番号:" << event.lineNumber << "chunk=" << event.originalText;

    if (!canvas) return;
    if (event.originalText.isEmpty()) {
        // originalTextが空（旧経路や異常系）の場合は行全体反転にフォールバック
        canvas->setPlaybackLine(event.lineNumber);
    } else {
        int searchFromOffset = canvas->historySearchOffsetForLineChunk(event.lineNumber, event.chunkId);
        canvas->selectByOriginalText(event.lineNumber, event.originalText, event.rawOriginalText, searchFromOffset);
        // selectByOriginalText()はselectionEndLineをcursorLineに設定するため、複数行に
        // またがるチャンクだとcursorLineがこのチャンク本来のlineNumberとずれる場合がある。
        // Pause時のpausedHistoryIndex_算出（findIndexForLine(cursorLine)）はcursorLineが
        // PlaybackHistoryEntry.lineNumberと一致することに依存するため、ここで合わせ直す。
        canvas->syncCursorLineForPlayback(event.lineNumber);
    }
    QCoreApplication::processEvents();  // 明示的にイベント処理（テスト目的）
}

void WindowedTextEditor::startPlayback()
{
    // ★ 再生開始ボタンの反応が数秒遅れる不具合の切り分け用タイミングログ。
    // どの処理で時間を消費しているか特定できたら削除してよい。
    QElapsedTimer startupTimer;
    startupTimer.start();
    // ★ onPlayPauseClicked()側で見た目の応答性のため先にボタンを⏸へ切り替えているが、
    // ここから下の事前チェックで再生を中止する場合は必ずボタンとPlayStateを▶/Stopへ戻す。
    auto abortStartup = [this]() {
        if (playPauseButton) playPauseButton->setText("▶");
        PlayStateManager::instance().setPlayState(PlayState::Stop);
    };
    if (!checkfiles()) { abortStartup(); return; }
    qDebug() << "[startPlayback timing] checkfiles done:" << startupTimer.elapsed() << "ms";

    // 設定の「その他」タブにある自動収集がOFFのまま発声スキップを開始すると、
    // 長編を高速走査しても誤読語彙が1件も収集されないため、開始前に確認する。
    SettingValues& playbackSettings = ProfileManager::instance().settings();
    if (playbackSettings.oper.soundOutputSkip
        && !playbackSettings.other.misreadAutoCollectionEnabled) {
        QMessageBox prompt(this);
        prompt.setIcon(QMessageBox::Question);
        prompt.setWindowTitle(tr("発声スキップで開始"));
        prompt.setText(tr(
            "発声スキップが有効ですが、誤読語彙の自動収集は無効です。\n\n"
            "収集目的で実行する場合は、設定の「その他」タブにある\n"
            "「登録済み誤読語彙の出現例を自動収集する」を有効にします。"));
        auto* enableCollection = prompt.addButton(
            tr("自動収集をONにして開始"), QMessageBox::AcceptRole);
        prompt.addButton(tr("収集せず開始"), QMessageBox::DestructiveRole);
        auto* cancelStart = prompt.addButton(QMessageBox::Cancel);
        prompt.setDefaultButton(enableCollection);
        prompt.exec();

        if (prompt.clickedButton() == cancelStart) {
            abortStartup();
            return;
        }
        if (prompt.clickedButton() == enableCollection) {
            playbackSettings.other.misreadAutoCollectionEnabled = true;
            ProfileManager::instance().save();
        }
    }

    if (g_dictBuildInProgress) {
        QMessageBox::warning(this, tr("再生不可"),
            tr("辞書ビルド中のため、再生できません。"));
        abortStartup();
        return;
    }
#if !OLDVOICEVOXversionNo
    // VC++ 再頒布可能パッケージ / ONNXランタイムDLLの存在・バージョンチェック
    // （旧・起動時チェックから移動）。起動時は必ずしもVoiceVoxで読み上げるとは
    // 限らないため、実際にPLAYするこのタイミング（VVMフォルダチェックの直前）まで遅延させる。
    if (ProfileManager::instance().settings().ttsSelector == TTSNAME::VVoxCore) {
        // VoiceVoxコアDLL本体の存在チェック（VC再頒布/ONNXランタイムより手前で確認）。
        // ※設定ダイアログの s.vvox.corePath は旧APIの名残の未使用設定で、新API(0.16.x)
        // では実際は applicationDirPath 直下の voicevox_core.dll 固定パスをロードするため、
        // そちらの実パスでチェックする（設定項目自体が無いのはこのため＝バグではない）。
        const QString coreDllPath = QCoreApplication::applicationDirPath() + "/"
                                   + VoiceVoxCoreWrapper::CORE_DLL_NAME;
        if (!QFileInfo::exists(coreDllPath)) {
            warnWithSettingsButton(this, tr("再生不可"),
                tr("VoiceVoxコアDLLが見つかりません。\n  %1").arg(coreDllPath));
            abortStartup();
            return;
        }

        // VC++ 再頒布可能パッケージのバージョン（古いと voicevox_onnxruntime.dll の
        // 初期化中にクラッシュするため、ONNXランタイムDLL自体のチェックより先に確認する）
        QString detectedVer;
        if (!VoiceVoxCoreWrapper::checkVCRedistVersion(&detectedVer)) {
            warnWithSettingsButton(this, tr("再生不可"),
                tr("VC++ 再頒布可能パッケージが古い可能性があります"
                   "（検出バージョン: %1）:\n"
                   "  https://aka.ms/vc14/vc_redist.x64.exe から"
                   "最新版をインストールしてください")
                       .arg(detectedVer.isEmpty() ? tr("取得失敗") : detectedVer));
            abortStartup();
            return;
        }

        const QString onnxDllPath = QCoreApplication::applicationDirPath() + "/"
                                   + VoiceVoxCoreWrapper::ONNXRUNTIME_DLL_NAME;
        if (!QFileInfo::exists(onnxDllPath)) {
            warnWithSettingsButton(this, tr("再生不可"),
                tr("VoiceVox ONNXランタイムDLLが見つかりません。\n  %1").arg(onnxDllPath));
            abortStartup();
            return;
        }
        QString detectedOnnxVer;
        if (!VoiceVoxCoreWrapper::checkOnnxRuntimeVersion(&detectedOnnxVer) &&
            !detectedOnnxVer.isEmpty()) {
            warnWithSettingsButton(this, tr("再生不可"),
                tr("VoiceVox ONNXランタイムDLLが古い可能性があります"
                   "（検出バージョン: %1）:\n  %2").arg(detectedOnnxVer, onnxDllPath));
            abortStartup();
            return;
        }

        // ★ 指定speakerId(styleId)に対応するVVMモデルが実際にロードできるか確認。
        // フォルダに.vvmが存在していても、選択中の音声（話者/スタイル）に対応する
        // ものが1つも無ければ音声合成は全チャンクで失敗し続ける（以前はこの状態で
        // 再生を進めてしまい、原因不明のハングにつながっていた）。ここで実際に
        // initialize()を呼んで確認し、失敗ならPlay開始前にユーザーへ知らせて止める。
        {
            const int speakerId = ProfileManager::instance().settings().vvox.speakerId;
            const bool useGpu = ProfileManager::instance().settings().vvox.useGpu;
            auto& voicevox = VoiceVoxCoreWrapper::instance();

            // 初回はONNX RuntimeとVVMモデルの読み込みに時間が掛かるため、
            // PLAYが無反応に見えないよう処理中だけ待機ダイアログを表示する。
            std::unique_ptr<QDialog> loadingDialog;
            if (!voicevox.isInitialized()) {
                loadingDialog = std::make_unique<QDialog>(this);
                loadingDialog->setWindowTitle(tr("VOICEVOX 初期化中"));
                loadingDialog->setWindowModality(Qt::ApplicationModal);
                loadingDialog->setWindowFlag(Qt::WindowCloseButtonHint, false);
                auto* layout = new QVBoxLayout(loadingDialog.get());
                layout->setContentsMargins(24, 18, 24, 18);
                layout->addWidget(new QLabel(
                    tr("VOICEVOXの音声モデルを読み込んでいます…"), loadingDialog.get()));
                loadingDialog->adjustSize();
                loadingDialog->show();
                // initialize()は同期処理なので、処理へ入る前に表示を描画させる。
                QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            }

            const bool initialized = voicevox.ensureInitialized()
                && voicevox.initialize(speakerId, useGpu);
            if (loadingDialog)
                loadingDialog->close();

            if (!initialized) {
                warnWithSettingsButton(this, tr("再生不可"),
                    tr("VoiceVoxの初期化または音声モデルの読み込みに失敗しました。\n"
                       "speakerId: %1\n\n詳細:\n%2")
                        .arg(speakerId)
                        .arg(voicevox.lastErrorDetail().isEmpty()
                                 ? tr("詳細情報なし") : voicevox.lastErrorDetail()));
                abortStartup();
                return;
            }
        }
    }
    // 新API(0.16.x)は VVM モデルフォルダの設定が必須。未設定/フォルダ不正/
    // *.vvm が1つも無い場合は音声合成が全て失敗し続ける（無音のまま解析だけ進む）ため、
    // Play開始前に検知してユーザーに知らせて再生を止める。
    {
        const auto& vvmDirSetting = ProfileManager::instance().settings().vvox.vvmDir;
        QDir vvmDir(vvmDirSetting);
        const bool hasVvm = vvmDir.exists() && !vvmDir.entryInfoList({"*.vvm"}, QDir::Files).isEmpty();
        if (!hasVvm) {
            warnWithSettingsButton(this, tr("再生不可"),
                tr("VoiceVox VVMモデルフォルダの設定が正しくありません。\n"
                   "設定ダイアログの「VoiceVox VVMフォルダ」を確認してください。\n"
                   "現在の設定: %1").arg(vvmDirSetting.isEmpty() ? tr("(未設定)") : vvmDirSetting));
            abortStartup();
            return;
        }
    }
#endif
    qDebug() << "[startPlayback timing] VVM check done:" << startupTimer.elapsed() << "ms";
    PlayStateManager::instance().setPlayState(PlayState::Play);
    qDebug() << "Play ボタン　プッシュ";

    // Web小説取得ダイアログが開いたまま取得開始し忘れているケースの救済:
    // 再生開始時に、このキャンバスに紐づくダイアログがまだ取得開始されていなければ
    // 自動的に開始する（ユーザーが取得を忘れたまま読み上げを始めても、追記が
    // 続くように取得も一緒に始める）。
    if (canvas) {
        canvas->autoStartWebFetchIfDialogOpen();
    }

    // ★ TtsSynthesisThread の起動直後誤PreStop防止:
    // mecabThread.run() が Thread_Mecab をセットする前に TtsSynthesisThread が
    // runFlags==0 を見てしまうレースを回避するため、先行してフラグを立てておく。
    // mecabThread.run() の先頭で fetch_or(Thread_Mecab) するので上書きされ、
    // 終了時に fetch_and(~Thread_Mecab) で正しく落とされる。
    runFlags.fetch_or(Thread_Mecab);

    if (!mecabThread || !mecabThread->isRunning()) {
        MecabParserThread* t = new MecabParserThread();
        connect(t, &QThread::finished, this, [this, t]() {
            t->deleteLater();
            if (mecabThread == t) mecabThread = nullptr;
        });
        mecabThread = t;
        if (canvas) {
            canvas->setMecabThread(mecabThread);
        }
        mecabThread->start();
        if (canvas) {
            canvas->startFeedToMecab(this);
        }
        emit mecabThreadReady(mecabThread);
    }
    qDebug() << "[startPlayback timing] mecabThread started:" << startupTimer.elapsed() << "ms";
    if (!playbackThread || !playbackThread->isRunning()) {
        PlaybackThread* t = new PlaybackThread(&playbackQueue, this);  // ★ ctor内でPa_Initialize()実行
        connect(t, &QThread::finished, this, [this, t]() {
            t->deleteLater();
            if (playbackThread == t) playbackThread = nullptr;
        });
        playbackThread = t;
    }
    qDebug() << "[startPlayback timing] PlaybackThread constructed (Pa_Initialize):" << startupTimer.elapsed() << "ms";
    if (!m_TtsSynthesisThread || !m_TtsSynthesisThread->isRunning()) {
        TtsSynthesisThread* t = new TtsSynthesisThread(this);
        connect(t, &QThread::finished, this, [this, t]() {
            t->deleteLater();
            if (m_TtsSynthesisThread == t) m_TtsSynthesisThread = nullptr;
        });
        m_TtsSynthesisThread = t;
    }
    m_TtsSynthesisThread->start();
    playbackThread->start();
    qDebug() << "[startPlayback timing] all threads started:" << startupTimer.elapsed() << "ms";
}

void WindowedTextEditor::triggerPlaybackIfStopped()
{
    if (PlayStateManager::instance().getPlayState() == PlayState::Stop) {
        if (playPauseButton) playPauseButton->setText("⏸");
        startPlayback();
    }
}

void WindowedTextEditor::waitForRunFlagsThen(std::function<void()> onDone, const char* callerTag, int timeoutMs)
{
	// ★ 2026-08-13: VoiceVox話者未選択（またはワーカースレッドの異常終了）時に、
	//   ここを std::this_thread::sleep_for によるブロッキングbusy-waitにしていたため
	//   runFlagsが0に戻らずGUIスレッドが完全無応答（ウィンドウごとハング）になる不具合が
	//   実機で発生した。MainWindow::closeEvent()のWeb取得完了待ちと同じ理由
	//   （ブロッキングsleepでイベントループを止めるとその後何も処理できなくなる）で、
	//   QTimerポーリングに変更する。タイムアウト後も実ワーカーの終了を待ち、
	//   runFlagsを強制クリアして新旧パイプラインを二重生存させない。
	if (runFlags.load() == 0) {
		onDone();
		return;
	}
	auto elapsed = std::make_shared<QElapsedTimer>();
	elapsed->start();
	auto lastTimeoutLogMs = std::make_shared<qint64>(0);
	QTimer* waitTimer = new QTimer(this);
	connect(waitTimer, &QTimer::timeout, this,
		[this, waitTimer, elapsed, lastTimeoutLogMs, onDone, callerTag, timeoutMs]() {
		const int remaining = runFlags.load();
		if (remaining != 0) {
			const qint64 nowMs = elapsed->elapsed();
			if (nowMs >= timeoutMs && nowMs - *lastTimeoutLogMs >= timeoutMs) {
				*lastTimeoutLogMs = nowMs;
				qWarning() << "[" << callerTag << "] worker shutdown still pending after"
				           << nowMs << "ms; restart is blocked. remaining=" << remaining;

				// Never forge completion by clearing runFlags. Keep every pipeline
				// worker in PreStop and repeat the audio stop request. A replacement
				// pipeline is created only after all workers clear their own bits.
				PlayStateManager::instance().setPlayState(PlayState::PreStop);
				if (playbackThread && playbackThread->isRunning())
					playbackThread->stop();
			}
			return;
		}
		waitTimer->stop();
		waitTimer->deleteLater();
		onDone();
	});
	waitTimer->start(100);
}

void WindowedTextEditor::onPlayPauseClicked() {
	auto state = PlayStateManager::instance().getPlayState();

    if (state == PlayState::Play) {
		PlayStateManager::instance().setPlayState(PlayState::Pause);
    } else if (state == PlayState::Pause) {
        bool needRestart = canvas && canvas->hasCursorMovedSincePause();
        // [pauseRace調査] Pause→再開時にcursorLineがpausedCursorLineからどれだけ
        // ズレているか（レースで追い越していないか）を確認するための一時ログ。
        if (canvas) {
            qDebug() << "[onPlayPauseClicked resume] cursorLine=" << canvas->getCursorLine()
                     << "pausedCursorLine=" << canvas->getPausedCursorLine()
                     << "needRestart=" << needRestart;
        }
        if (needRestart) {
            // ★ Stop→Playの時と同じ理由（setText()直後のrepaint()だけではDWM合成が
            // 間に合わず数秒表示が変わらない不具合があった）で、ここでも先にボタンを
            // ⏸へ切り替えてイベントループを一度回してから、後続の重い処理
            // （playbackThread->stop()の完了待ちbusy-wait等）へ進むようにする。
            playPauseButton->setText("⏸");
            playPauseButton->repaint();
            QTimer::singleShot(0, this, [this]() {
                // 全キューをフラッシュして新しい位置から再スタート
                PlayStateManager::instance().setPlayState(PlayState::PreStop);
                if (playbackThread && playbackThread->isRunning())
                    playbackThread->stop();
                waitForRunFlagsThen([this]() {
                    mecabQueue.clear();
                    fastTextQueue.clear();
                    dbLookupQueue.clear();
                    openjtalkQueue.clear();
                    ttsQueue.clear();
                    playbackQueue.clear();
                    lineQueue.clear();
                    g_dbResultMap.clear();
                    // aiAnalysisQueue はクリアしない（AnalysisThread が処理し終えてからDB登録）
                    PlayStateManager::instance().setPlayState(PlayState::Stop);
                    startPlayback();  // 再帰呼び出し不要、直接起動
                }, "onPlayPauseClicked resume");
            });
        } else {
            // シームレス再開
            PlayStateManager::instance().setPlayState(PlayState::Play);
        }
    } else if (state == PlayState::Stop) {
        playPauseButton->setText("⏸");  // 即座にポーズ記号に切替（VoiceVox初期化中でも視覚応答）
        // ★ setText()+repaint()だけでは足りなかった（数秒間ボタン表示が変わらない不具合が
        // 実機で再現）。repaint()は同期的にpaintEvent()を呼ぶだけで、Windows側の実際の
        // 画面フリップ（DWM合成）にはイベントループが一度回る必要がある場合がある。
        // startPlayback()自体がcheckfiles()のファイルI/Oや、PlaybackThreadコンストラクタの
        // Pa_Initialize()（オーディオデバイス列挙）等でUIスレッドを長時間（数秒）ブロックし
        // 得るため、setText()の反映をイベントループに確実に一度戻してから
        // （＝ボタンの見た目が確実に切り替わったのを確認してから）startPlayback()の重い
        // 処理へ進むよう、QTimer::singleShot(0, ...)で1イベントループ分遅延させる。
        playPauseButton->repaint();
        QTimer::singleShot(0, this, [this]() { startPlayback(); });
    }

    // ★ ボタンクリック後はplayPauseButton自身がキーボードフォーカスを持ったままになり、
    // 直後にカーソル上キー（Play中の自動Pause+前文ナビ等）を押してもTextCanvasまで
    // 届かない不具合があった。ボタン操作後は必ずフォーカスをcanvasへ戻す。
    if (canvas) canvas->setFocus();
}

void WindowedTextEditor::onStopClicked() {
    if (PlayStateManager::instance().getPlayState() != PlayState::Stop) {
		PlayStateManager::instance().setPlayState(PlayState::PreStop);
//        setPlayState(PlayState::PreStop);  // 再生中やPause中ならPreStopへ
//		if (playTimer) playTimer->stop();
		if (playbackThread && playbackThread->isRunning())
			playbackThread->stop();
		waitForRunFlagsThen([this]() {
			PlayStateManager::instance().setPlayState(PlayState::Stop);
			// ★ playbackThread->stop()はplaybackQueueしかクリアしないため、
			// mecabQueue/openjtalkQueue/ttsQueueに残った前回再生分の先読み済みデータが
			// 次回Play時に新しいカーソル位置より先に消費され、「前に止まった所から
			// 再生される」ように見える不具合があった。Pause→再開のneedRestart分岐と
			// 同様に、Stop時も全キューをフラッシュする。
			mecabQueue.clear();
			fastTextQueue.clear();
			dbLookupQueue.clear();
			openjtalkQueue.clear();
			ttsQueue.clear();
			playbackQueue.clear();
			lineQueue.clear();
			g_dbResultMap.clear();
			if (canvas) {
				canvas->updateMruLine();
			}
//			ProfileManager::instance().updateMruLineForCurrent(currentFilePath, cursorLine);
			qDebug() << "Stop ボタン　プッシュ";
		}, "onStopClicked");
	}
}

void WindowedTextEditor::onPlayStateChanged(PlayState state)
{
    if (state == PlayState::Play) {
        playPauseButton->setText("⏸");
    } else if (state == PlayState::PreStop) {
        // ★ 全文終端による自動 PreStop → 全スレッド終了後に Stop へ遷移
        // QTimer でポーリング（メインスレッドをブロックしない）
        QTimer* waitTimer = new QTimer(this);
        waitTimer->setInterval(50);
        connect(waitTimer, &QTimer::timeout, this, [this, waitTimer]() {
            if (runFlags.load() == 0) {
                waitTimer->stop();
                waitTimer->deleteLater();
                PlayStateManager::instance().setPlayState(PlayState::Stop);
                if (canvas) canvas->updateMruLine();
            }
        });
        waitTimer->start();
        playPauseButton->setText("▶");
    } else {
        playPauseButton->setText("▶");
    }
}

namespace {
// 「設定を開く」ボタン付き警告ダイアログ。押されたら設定画面を開いて再生系の
// 状態（並体文/ダークモード/インフォ行数）を再同期する。widget から MainWindow が
// 取れない場合（親を辿れない等）はボタンを出さず通常の警告のみ表示する。
void warnWithSettingsButton(QWidget* widget, const QString& title, const QString& message)
{
    MainWindow* mw = widget ? qobject_cast<MainWindow*>(widget->window()) : nullptr;
    if (!mw) {
        QMessageBox::warning(widget, title, message);
        return;
    }
    QMessageBox box(QMessageBox::Warning, title, message, QMessageBox::Ok, widget);
    QPushButton* openSettingsBtn = box.addButton(QObject::tr("設定を開く"), QMessageBox::ActionRole);
    QPushButton* copyUrlBtn = nullptr;
    QString detectedUrl;
    const QRegularExpressionMatch urlMatch =
        QRegularExpression(QStringLiteral("https://[^\\s]+")) .match(message);
    if (urlMatch.hasMatch()) {
        detectedUrl = urlMatch.captured(0);
        copyUrlBtn = box.addButton(QObject::tr("URLをコピー"), QMessageBox::ActionRole);
    }
    box.exec();
    if (box.clickedButton() == openSettingsBtn) {
        mw->openSettingsDialog();
    } else if (copyUrlBtn && box.clickedButton() == copyUrlBtn) {
        QApplication::clipboard()->setText(detectedUrl);
    }
}
}

bool WindowedTextEditor::checkfiles()
{
    const SettingValues& settings = ProfileManager::instance().settings();

    // 確認すべきファイル一覧（パス, エラーメッセージ）
    const QVector<QPair<QString, QString>> requiredFiles = {
        { settings.mecab.systemDictionaryFolder,
            tr("Mecabの辞書フォルダーが見つかりません！") },
        { settings.mecab.systemDictionaryFolder,
            tr("openJtalkの辞書フォルダーが見つかりません！") },

        { settings.mecab.systemDictionaryBuildFolder + "/final/sys.dic",
            tr("/final/sys.dic辞書が見つかりません！解凍しましたか？") },
    };
    // VVMモデルフォルダの存在チェックは startPlayback() 側（settings.vvox.vvmDir を実際に見る
    // 現行チェック）で行うため、ここでの固定パス "model/metas.json" チェックは削除（旧VoiceVoxコアAPI時代の
    // 名残りで、常にこのフォルダ配置だと誤認する死んだチェックだった）。
    // seedフォルダ（sys.dic/model/mecab-ipadic-*.model）と /final/model.def は読み上げ再生に一切使われず
    // （実行時に参照している箇所が無い＝辞書再ビルド時のみ必要）、Release配布物には含めないためチェック対象から除外。

    for (const auto& [path, message] : requiredFiles) {
        if (!QFile::exists(path)) {
            warnWithSettingsButton(this, tr("ファイルが見つかりません"), message);
            return false;
        }
    }

    // mecabrc の存在チェック（MecabDllWrapper::buildArgumentsForModelNew と同じ導出ロジック）。
    // 欠落しているとMecab初期化がparam.cppレベルで静かに失敗し、MecabParserThreadが
    // 即座にreturnして解析・音声とも完全に無反応になる（ログにも出ない）ため、事前に検出する。
    {
        QString sysDic = settings.mecab.systemDictionaryFolder;
        sysDic.replace("/", "\\");
        int idx = sysDic.indexOf("work\\", Qt::CaseInsensitive);
        if (idx != -1) {
            QString rcPath = sysDic;
            rcPath.replace(idx + 5, rcPath.length() - (idx + 5), "etc\\mecabrc");
            if (!QFile::exists(rcPath)) {
                warnWithSettingsButton(this, tr("ファイルが見つかりません"),
                    tr("mecabrcが見つかりません！(%1)").arg(rcPath));
                return false;
            }
        }
    }

    return true;
}

void WindowedTextEditor::onMonitorDisplayOff()
{	const SettingValues& settings = ProfileManager::instance().settings();

	if (settings.other.displayOutputOffThenPause) {		// データ収集と思われるのでモニター休止ポーズを無効化 
		if (!settings.oper.soundOutputSkip) {				// 再生スキップ時はラーニング関係の 
			qDebug() << "モニター休止によりPauseへ移行";
			if ( PlayStateManager::instance().getPlayState() == PlayState::Play )
			{	PlayStateManager::instance().setPlayState(PlayState::Pause);
				QMessageBox::warning(this, tr("MessageBox"), tr("モニター休止を検出しました"));
    }   }	}
}

void WindowedTextEditor::onUpdateTimerTimeout() {
    // ★ Pause中はlineQueueに溜まった分（Pause確定前に既にキュー投入済みの先読み分）を
    // 空読みして捨てるだけにし、onLinePlaybackStarted()（cursorLineを進める）は呼ばない。
    // Pause後もこれを呼んでしまうと、目で見た反転位置がPause後に後から動いてしまい、
    // 誤読レポート対象（cursorLine基準）が画面表示とズレる原因になる。
    auto state = PlayStateManager::instance().getPlayState();
    bool suppressHighlightUpdate = (state == PlayState::Pause || state == PlayState::Stop || state == PlayState::PreStop);
    PlaybackLineEvent event;
    while (lineQueue.tryPop(event)) {
        if (!suppressHighlightUpdate)
            onChunkPlaybackStarted(event);
//        qDebug() << "Processed line:" << event.lineNumber;
    }
}

void WindowedTextEditor::onSearchDirectionClicked(bool forward)
{
    if (!canvas || !searchBox) return;
    const QString text = searchBox->text();
    if (text.isEmpty()) return;
    canvas->findNext(text, forward);
}

void WindowedTextEditor::refreshTeikeibun()
{
    const auto& s = ProfileManager::instance().settings().teikeibun;
    if (teikeibunButton)
        teikeibunButton->setVisible(s.enabled);
    if (teikeibunWindow)
        teikeibunWindow->rebuildPhraseButtons(s.phrases, s.bellWavPath);
}

// ─── 定型文再生ロジック（MCI API: MP3/WAV両対応、Windowsネイティブ）────────

// ─── 定型文再生ロジック（QMediaPlayer: MP3/WAV対応、デバイス指定可）─────────

static QAudioDevice findAudioDevice(const QString& deviceId)
{
    if (deviceId.isEmpty()) return QMediaDevices::defaultAudioOutput();
    const auto devices = QMediaDevices::audioOutputs();
    for (const QAudioDevice& dev : devices) {
        if (dev.mode() != QAudioDevice::Output) continue;
        if (QString::fromLatin1(dev.id()) == deviceId) return dev;
    }
    return QMediaDevices::defaultAudioOutput();
}

void WindowedTextEditor::onTeikeibunButtonClicked()
{
    if (teikeibunState_ == TeikeibunPlayState::BellPlaying) {
        // 再生中 → キャンセル
        teikeibunState_ = TeikeibunPlayState::Idle;
        teikeibunPendingPhrase_.clear();
        if (teikeibunWindow) teikeibunWindow->hide();
        if (bellPlayer_) { bellPlayer_->stop(); }
        return;
    }

    // Idle → ベル再生開始＋リスト表示
    ++ttsGeneration_;
    const auto& s = ProfileManager::instance().settings().teikeibun;
    teikeibunPendingPhrase_.clear();
    bellLoopCount_ = 0;

    if (teikeibunWindow) teikeibunWindow->show();

    const QString bellPath = s.bellWavPath;
    if (bellPath.isEmpty() || !QFile::exists(bellPath)) {
        qDebug() << "[Bell] bellPath empty or not found:" << bellPath;
        teikeibunState_ = TeikeibunPlayState::Idle;
        return;
    }

    // QMediaPlayer を初回のみ生成（以降は使い回す）
    if (!bellPlayer_) {
        bellPlayer_ = new QMediaPlayer(this);
        bellAudioOutput_ = new QAudioOutput(this);
        bellPlayer_->setAudioOutput(bellAudioOutput_);
        // 再生終了検知（stop()呼び出し時は teikeibunState_ が Idle になっているのでガード済み）
        connect(bellPlayer_, &QMediaPlayer::playbackStateChanged, this,
            [this](QMediaPlayer::PlaybackState state) {
                if (state == QMediaPlayer::StoppedState
                        && teikeibunState_ == TeikeibunPlayState::BellPlaying)
                    onBellPlayerFinished();
            });
    }

    // デバイス・音量設定（ループごとに更新）
    QAudioDevice dev = findAudioDevice(s.audioDevice);
    bellAudioOutput_->setDevice(dev);
    float fraction = (bellLoopCount_ == 0) ? 0.4f : (bellLoopCount_ == 1) ? 0.7f : 1.0f;
    bellAudioOutput_->setVolume((s.bellVolume / 100.0f) * fraction);

    teikeibunState_ = TeikeibunPlayState::BellPlaying;
    bellPlayer_->setSource(QUrl::fromLocalFile(bellPath));
    bellPlayer_->play();  // Qt6: setSource後にそのままplay()可
    qDebug() << "[Bell] play" << bellPath << "device=" << dev.description()
             << "error=" << bellPlayer_->errorString();

    // ベル再生中にバックグラウンドでVoiceVoxモデルをロード
    // （未初期化の場合のみ。初期化済みなら即ボタン有効のまま）
    if (!VoiceVoxCoreWrapper::instance().isInitialized()
            && ProfileManager::instance().settings().ttsSelector == TTSNAME::VVoxCore) {
        if (teikeibunWindow) teikeibunWindow->setEnabled(false);
        if (vvoxInitWatcher_) {
            vvoxInitWatcher_->cancel();
            vvoxInitWatcher_->deleteLater();
        }
        vvoxInitWatcher_ = new QFutureWatcher<bool>(this);
        connect(vvoxInitWatcher_, &QFutureWatcher<bool>::finished, this, [this]() {
            vvoxInitWatcher_->deleteLater();
            vvoxInitWatcher_ = nullptr;
            if (teikeibunWindow) teikeibunWindow->setEnabled(true);
            // ベル終了後にフレーズ待ちになっていた場合は即再生
            if (teikeibunState_ == TeikeibunPlayState::Idle
                    && !teikeibunPendingPhrase_.isEmpty()) {
                QString phrase = teikeibunPendingPhrase_;
                teikeibunPendingPhrase_.clear();
                playTeikeibunPhrase(phrase);
            }
        });
        vvoxInitWatcher_->setFuture(QtConcurrent::run([]() -> bool {
            auto& wrapper = VoiceVoxCoreWrapper::instance();
            if (!wrapper.ensureInitialized()) return false;  // DLLロード・関数解決
            const auto& s = ProfileManager::instance().settings();
            return wrapper.initialize(s.vvox.speakerId, s.vvox.useGpu);  // Core初期化+モデルロード
        }));
    }
}

void WindowedTextEditor::startBellLoop()
{
    const auto& s = ProfileManager::instance().settings().teikeibun;

    // 音量ランプ更新（2ループ目以降）
    float fraction = (bellLoopCount_ == 0) ? 0.4f : (bellLoopCount_ == 1) ? 0.7f : 1.0f;
    bellAudioOutput_->setVolume((s.bellVolume / 100.0f) * fraction);

    // 2ループ目以降: setSource 不要、先頭から再生
    bellPlayer_->setPosition(0);
    bellPlayer_->play();
    qDebug() << "[Bell] loop" << bellLoopCount_;
}

void WindowedTextEditor::onBellPlayerFinished()
{
    onBellFinished(false);
}

void WindowedTextEditor::onTeikeibunPhraseSelected(const QString& phrase)
{
    if (teikeibunState_ == TeikeibunPlayState::BellPlaying) {
        // ベル再生中 or モデルロード中 → 完了後に再生
        teikeibunPendingPhrase_ = phrase;
    } else if (vvoxInitWatcher_ && vvoxInitWatcher_->isRunning()) {
        // ベルは終わったがモデルロードが未完 → 完了後に再生
        teikeibunPendingPhrase_ = phrase;
    } else {
        playTeikeibunPhrase(phrase);
    }
}

void WindowedTextEditor::onBellFinished(bool canceled)
{
    if (canceled) {
        if (bellPlayer_) bellPlayer_->stop();
        teikeibunState_ = TeikeibunPlayState::Idle;
        return;
    }

    if (!teikeibunPendingPhrase_.isEmpty()) {
        if (bellPlayer_) bellPlayer_->stop();
        teikeibunState_ = TeikeibunPlayState::Idle;
        // ウィンドウは閉じない: チェックOFFのフレーズでも聞こえなかった場合に
        // 同じボタンをもう一度押すだけで再送できるようにするため
        QString phrase = teikeibunPendingPhrase_;
        teikeibunPendingPhrase_.clear();
        playTeikeibunPhrase(phrase);
        return;
    }

    // まだ待機中 → 音量を上げて次のループへ
    bellLoopCount_++;
    startBellLoop();
}

void WindowedTextEditor::playTeikeibunPhrase(const QString& phrase)
{
    if (phrase.isEmpty()) return;

    ++ttsGeneration_;
    const int myGen = ttsGeneration_;
    const int phraseVolume = ProfileManager::instance().settings().teikeibun.phraseVolume;

    // 本の読み上げ中なら一時停止
    const bool wasPlaying = (PlayStateManager::instance().getPlayState() == PlayState::Play);
    if (wasPlaying) {
        PlayStateManager::instance().setPlayState(PlayState::Pause);
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);

    auto* watcher = new QFutureWatcher<QByteArray>(this);
    connect(watcher, &QFutureWatcher<QByteArray>::finished, this, [this, watcher, phraseVolume, myGen, phrase]() {
        QApplication::restoreOverrideCursor();
        QByteArray wav = watcher->result();
        watcher->deleteLater();
        // 世代が変わっていたら破棄（新しいシーケンスが始まった）
        if (myGen != ttsGeneration_) return;
        if (wav.isEmpty()) return;

        auto* playWatcher = new QFutureWatcher<void>(this);
        connect(playWatcher, &QFutureWatcher<void>::finished, this, [this, playWatcher, myGen, phrase]() {
            playWatcher->deleteLater();
            onTeikeibunPhrasePlaybackFinished(myGen, phrase);
        });
        playWatcher->setFuture(QtConcurrent::run([wav, phraseVolume]() {
            Q_UNUSED(phraseVolume);
            PlaySound(reinterpret_cast<LPCWSTR>(wav.constData()),
                      NULL, SND_MEMORY | SND_SYNC | SND_NODEFAULT);
        }));
    });

    // バックグラウンドで TTS 合成
    watcher->setFuture(QtConcurrent::run([phrase]() -> QByteArray {
        const auto& settings = ProfileManager::instance().settings();
        QByteArray wav;
        QString kana;

        if (settings.ttsSelector == TTSNAME::VVoxCore) {
            VoiceVoxTtsEngine engine;
            engine.synthesize(phrase, kana, wav);
        } else {
            // SAPI は COM スレッドアパートメント初期化が必要
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            SapiTtsEngine engine;
            engine.synthesize(phrase, kana, wav);
            CoUninitialize();
        }
        return wav;
    }));
}

void WindowedTextEditor::onTeikeibunPhrasePlaybackFinished(int gen, const QString& phrase)
{
    if (gen != ttsGeneration_) return;  // 別のシーケンスが開始済み → 無視

    const auto& loopPhrases = ProfileManager::instance().settings().teikeibun.loopPhrases;
    if (!loopPhrases.contains(phrase)) return;  // ループ対象外フレーズ → そのまま終了

    // ループ対象フレーズ: 呼び鈴ループへ戻り、同じフレーズを再度キューして自動継続させる
    bellLoopCount_ = 0;
    teikeibunPendingPhrase_ = phrase;
    if (teikeibunWindow) teikeibunWindow->show();
    teikeibunState_ = TeikeibunPlayState::BellPlaying;
    startBellLoop();
}
