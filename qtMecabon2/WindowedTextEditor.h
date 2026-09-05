#ifndef WINDOWEDTEXTEDITOR_H
#define WINDOWEDTEXTEDITOR_H
// WindowedTextEditor.h
#pragma once

#include <QObject>
#include <functional>
#include <QFile>
#include <QVector>
#include <QHash>
#include <QString>
#include <QColor>
#include <QWidget>
#include <QScrollBar>
#include <QPainter>
#include <QTimer>
#include <QFutureWatcher>
#include <QMenu>
#include <QAudioDevice>
#include <QMediaDevices>
#include <QMediaPlayer>
#include <QAudioOutput>
#include <QDropEvent>
#include <QMimeData>
#include <QContextMenuEvent>
#include <QPushButton>
#include <QToolButton>
#include <QGraphicsOpacityEffect>
#include <QDial>
#include "textcanvas.h"
#include "PlaybackThread.h"
#include "MecabParserThread.h"
#include "PlayState.h"

class TeikeibunWindow;
struct PlaybackLineEvent;  // Globals.h（onLinePlaybackStarted()引数用の前方宣言）

// 定型文再生の状態
enum class TeikeibunPlayState { Idle, BellPlaying };


struct LineEntry {
    qint64 offset;  // ファイル内のバイトオフセット
    int lineNo;     // 論理行番号（挿入・削除対応用）
};

struct MRUEntry {
    QString filename;
    int lastLine;
};

//class WindowedTextEditor : public QObject {
class WindowedTextEditor : public QWidget {
    Q_OBJECT

    public:
        explicit WindowedTextEditor(QWidget* parent = nullptr);
        ~WindowedTextEditor();

           // ファイル操作
 //   bool loadFile(const QString& filename);
    bool loadFile(const QString& filename);
    bool saveFile();
    bool saveFileAs(const QString& newFilename);

           // テキスト取得
    QString getLine(int lineNo);
    void highlightLine(int lineNo, const QColor& fg, const QColor& bg);

           // 編集操作
    void editLine(int lineNo, const QString& newText);
    void insertLine(int lineNo, const QString& text);
    void deleteLine(int lineNo);
    void insertTextAtCursor(const QString& text);
    void setCursorLine(int lineNo);
    int currentCursorLine() const;

           // ドロップ処理
    void handleTextDrop(const QString& text);
    void handleFileDrop(const QStringList& files);

           // ポップアップメニュー関連
    QMenu* createContextMenu(QWidget* parentWidget);
    void searchWithMecab(const QString& text);
    void jumpToLineDialog(QWidget* parent);
    void openMRUEntry(const MRUEntry& entry);

           // インデックス構築（非同期対応用）
    void buildIndex();

           // 表示・読み上げ連携
    QVector<LineEntry> visibleLines(int topLine, int count) const;

           // MRU管理
    void addToMRU(const QString& filename, int lastLine);
    const QList<MRUEntry>& getMRUList() const;

           // タイトルバーに表示ファイル名を
    QString getCurrentFilename() const;
//    void positionZoomButtons();
    void resizeEvent(QResizeEvent* event);

public:
    TextCanvas* textCanvas() const;
    void saveSettings();
    void loadSettings();
public:
    MecabParserThread* getMecabThread() const { return mecabThread; }
	void onMonitorDisplayOff();
    void setPlayButtonEnabled(bool enabled) {
        if (playPauseButton) playPauseButton->setEnabled(enabled);
        if (teikeibunButton) teikeibunButton->setEnabled(enabled);
    }
    /** 設定変更後にボタン表示とフレーズリストを更新する */
    void refreshTeikeibun();
    /** Stop状態であれば再生を開始する（Web小説取得等、外部からの再開トリガー用） */
    void triggerPlaybackIfStopped();

signals:
    void indexReady();
    void fileLoaded();
    void requestScrollToLine(int lineNo);
    void mecabThreadReady(MecabParserThread* thread);

protected:
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;

protected:
    void wheelEvent(QWheelEvent* event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void onDialValueChanged(int value);
	bool checkfiles();

private:
    PlaybackThread* playbackThread = nullptr;
//    SharedQueue<PlaybackEntry> playbackQueue;
	MecabParserThread* mecabThread = nullptr;
	TtsSynthesisThread* m_TtsSynthesisThread = nullptr;
//    QTimer* playTimer = nullptr;
//    int currentPlayLine = 0;  // 再生行インデックス

public:
    TextCanvas* canvas = nullptr;  // ← これを追加
private:
    QFile file;
    QString currentFilename;
//    QPushButton* zoomInButton = nullptr;
//    QPushButton* zoomOutButton = nullptr;
//    QPushButton* zoomInButton;
//    QPushButton* zoomOutButton;
    QWidget* editorCanvas = nullptr;
    QWidget* buttonPanel = nullptr;
	QPushButton* playPauseButton = nullptr;
    QPushButton* stopButton = nullptr;
    QDial* volumeDial = nullptr;
    QLineEdit* searchBox = nullptr;
    QToolButton* searchUpButton = nullptr;    // 「前を検索」（旧・単独の「検索」実行ボタンを統合）
    QToolButton* searchDownButton = nullptr;
    QToolButton* teikeibunButton = nullptr;
    TeikeibunWindow* teikeibunWindow = nullptr;
    TeikeibunPlayState teikeibunState_ = TeikeibunPlayState::Idle;
    QString teikeibunPendingPhrase_;
    int bellLoopCount_ = 0;
    QMediaPlayer*  bellPlayer_      = nullptr;
    QAudioOutput*  bellAudioOutput_ = nullptr;
    int ttsGeneration_ = 0;  // TTS合成結果の世代管理（古い結果を破棄）
    QFutureWatcher<bool>* vvoxInitWatcher_ = nullptr;  // 起動時モデルロード監視
    int volumeLevel = 50; // 仮のボリュームレベル（0〜100）
private slots:
//    void showZoomButtons();
//    void hideZoomButtons();
    void onLinePlaybackStarted(int lineNumber);
    void onChunkPlaybackStarted(const PlaybackLineEvent& event);  // チャンク単位（1文相当）の反転表示
    void onSearchDirectionClicked(bool forward);
    void onBellPlayerFinished();

private:
//    QPushButton *zoomInButton;
//    QPushButton *zoomOutButton;
//    QTimer *zoomHoverTimer;
//    QRect zoomHoverArea;

//    void setupZoomButtons();

    QVector<LineEntry> lineOffsets;
    QHash<int, QString> lineBufferCache;
    QHash<int, QString> lineEdits;
    QList<MRUEntry> mruList;

    int cursorLine = 0;

    bool loadLineToCache(int lineNo);
    void clearCache();
    void updateOffsetsAfterInsert(int atLine);
    void updateOffsetsAfterDelete(int atLine);
	void onPlayPauseClicked();
	void onStopClicked();
	void onPlayStateChanged(PlayState state);
	void onUpdateTimerTimeout();
	void startPlayback();
	// runFlagsが0になるまでGUIスレッドをブロッキングsleepせずQTimerでポーリング待機し、
	// 完了後（またはタイムアウトで強制クリア後）にonDoneを呼ぶ。ワーカースレッドが何らかの
	// 理由でビットをクリアせず終了した場合でもGUIが完全無応答にならないようにするため。
	void waitForRunFlagsThen(std::function<void()> onDone, const char* callerTag, int timeoutMs = 5000);

    // 定型文再生
    void onTeikeibunButtonClicked();
    void onTeikeibunPhraseSelected(const QString& phrase);
    void onBellFinished(bool canceled);
    void startBellLoop();
    void playTeikeibunPhrase(const QString& phrase);
    void onTeikeibunPhrasePlaybackFinished(int gen, const QString& phrase);

};


#endif // WINDOWEDTEXTEDITOR_H
