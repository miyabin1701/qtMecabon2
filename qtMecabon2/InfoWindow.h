#pragma once
// InfoWindow.h

#if 1

#include <QMainWindow>
#include <QWidget>
#include <QPlainTextEdit>
#include <QLineEdit>
#include <QComboBox>
#include <QTimer>
#include <QMutex>
#include <QMap>
#include <QSet>
#include <QStackedLayout>
#include <QDateTime>
#include <QFile>
#include <QQueue>
#include "BuildLogEdit.h"
#include "BuildSysDicThread.h"
#include "WakatiCorrectionWidget.h"

class MainWindow;           // ← 🔹前方宣言に変更！
class DictWindow;           // ← 🔹前方宣言に変更！
class AccentAdjustDialog;   // アクセント調整ダイアログ

struct WordEntry {
	QString surface;      // 表層形（例: ホネホネ）
	QString pos;          // 品詞（名詞,一般など）
	int freq;             // 出現頻度（任意）
	bool isKatakana;      // 判定済みかどうか
//	...
};

class InfoWindow : public QMainWindow {
    Q_OBJECT

public:
	explicit InfoWindow(MainWindow* mainWindow);
	void appendText(const QString& text);
	void updateLastLine(const QString& text);
    void clearText();
    void applyFilter();
    void applyInfoWinLinesLimit();  // 設定ダイアログ保存後に行数制限を即時反映
    // 誤読レポート機能用：読みログ（【読み】/MeCab/Juman++/VoiceVox/最終読み）の全文を取得
    QString readingLogPlainText() const { return infoEdit_->toPlainText(); }
    // Pause中の履歴ナビ連動用：指定チャンクのoriginalTextに対応する【読み】ブロックへ
    // フォーカスを奪わずスクロールする（該当ブロックが見つからなければ何もしない）。
    // skipFromEnd: 同一originalTextのヘッダーがログ内に複数存在する場合、末尾（最新）側
    // から何個スキップして探すか。playbackHistory側のPlaybackHistoryBuffer::newerDuplicateCount()
    // に対応させることで、同じ文が複数箇所で再生済みでも正しい出現へスクロールできる。
    void scrollToReadingBlock(const QString& originalText, int skipFromEnd = 0);


signals:
    // MeCab DLL のアンロード/リロード時に emit される
    // available=false → ビルド開始（DLL アンロード済み）
    // available=true  → ビルド完了（DLL リロード済み）
    void mecabAvailabilityChanged(bool available);

public slots:
	void appendMecabLine(const QString& line);
	void analyzeSelectedText(const QString& text);
	void analyzeAll(const QString& text);
	void showNBest(const QString& text);

public slots:
	void switchToInfoEdit();
	void switchToBuildLog();
	void appendBuildLogLine(const QString& line); // ログ追加用
	void onDictBuildTriggered();

protected:
	void showEvent(QShowEvent* event) override;
	void closeEvent(QCloseEvent* event) override;
	void resizeEvent(QResizeEvent* event) override;
	void moveEvent(QMoveEvent* event) override;
	void contextMenuEvent(QContextMenuEvent* event) override;
	void wheelEvent(QWheelEvent* event) override;
	void timerEvent(QTimerEvent* event) override;
	// InfoWindowは別トップレベルウィンドウのため、infoEdit_がOSキーボードフォーカスを
	// 持っている間はKey_Up/DownがTextCanvasに届かず、Pause中の履歴ナビ（反転表示）が
	// 全く動かなくなる不具合があった。infoEdit_にインストールしてKey_Up/Downだけを
	// 横取りしTextCanvas::navigateHistory()へ委譲することで、どちらのウィンドウが
	// フォーカスを持っていても履歴ナビが機能するようにする。
	bool eventFilter(QObject* watched, QEvent* event) override;

private:
	void enterEvent(QEnterEvent* event);
	void leaveEvent(QEvent* event);
	void onMessageTimerTick();
	void onCsvSearchRequested();
	void onTextContextMenuRequested(const QPoint& pos);
	void exportSharedCorrectionDb();
	void auditSharedCorrectionDb();
	void importSharedCorrectionDb();
	void onFindRequested();
	QString defaultInfoLogPath() const;
	bool openInfoLogFile(const QString& path);
	void closeInfoLogFile();
	void appendInfoLogLine(const QString& text);
	void enqueueMorphologyTest(const QString& text);
	void startNextMorphologyTest();
	void findNext(const QString& query, bool forward = true);
	void adjustFontSize(int delta);
	void onRequestBuildDictionary();
//	QStringList searchCsvDictionaries(const QString& word, std::function<void(const QString&)> log = {});
	void jumpToTagFromCursor();
	void appendParsedMeCabResultToCorpus();
	void convertCorpusToWakati();
	void convertWakatiToCorpus();
	void convertWakatiToPlainText();
	bool formatCheckLine(QString lineText);
	bool formatCheck(QString selected_text);
	int findCorpusLineNumber(const QString& corpusFilePath, const QString& nodeLine);
	void analyzeBuildErrors();
	QString searchCorpusFile(const QString& seedDir, const QString& surfaceForm);
    void runDictIndexFinal();
    void applyWindowTitle(const QString& base);  // タイトル末尾にAPI累計課金額を付加

// InfoWindow.h 側に必要な変更
private:
    QString baseWindowTitle_;  // applyWindowTitle() に渡した素のタイトル（課金額更新時の再構築用）
    QPlainTextEdit* infoEdit_;
    BuildLogEdit* buildLogEdit_;      // 新規
    QStackedLayout* stackedLayout_;   // 切り替え用
    QToolButton* dictToggleButton;
	QToolButton* fontSizeUpButton;      // フォントサイズ拡大
	QToolButton* fontSizeDownButton;    // フォントサイズ縮小
	QToolButton* showMainButton;        // メイン画面表示
    QTimer* hoverTimer;
    QTimer* hideTimer;
    QTimer* messageTimer;
    QStringList pendingMessages;
    QMutex messageMutex;
    QFile infoLogFile_;
    QMutex infoLogFileMutex_;
	QQueue<QString> morphologyTestQueue_;
	bool morphologyTestRunning_ = false;
    QString lastSearchQuery_;  // 検索（Ctrl+F/F3）の直近クエリ
    QWidget* searchBarWidget_ = nullptr;  // 常設検索バー（Ctrl+Fでトグル表示）
    QComboBox* searchComboBox_ = nullptr;  // 検索文字列（履歴付き）
    void addSearchHistory(const QString& text);
//	private:
    BuildSysDicThread* m_buildThread = nullptr;
    QDateTime m_buildStartTime;  // 辞書ビルド所要時間計測用

//    DictWindow* DictWindow_ = nullptr;
    MainWindow* mainWindow_ = nullptr;
//	BuildSysDicThread * buildManager_ = nullptr;  //

    bool showOnlyKanji = false;
    bool buildLogLastWasCr_ = false;  // 直前のbuildLog行が\rプログレスだったか
    bool showKatakana = true;
// InfoWindow.h に追加
	QColor infoTextColor_;
	QColor infoBackgroundColor_;

    // N-best候補マップ：行テキスト→候補データ（次のshowNBest実行まで有効）
    QMap<QString, WakatiCorrectionWidget::NBestCandidate> m_nbestMap;
    void showNBestCorpus(const QString& lineText);

    // 同形異音語サーフェスセット（corpus_freq.db から初回ロード）
    QSet<QString> m_homographSurfaces;
    void ensureHomographSurfaces();
    void appendReadingLogLine(const QString& line);  // 【読み】行を色付きで追記

};
#else

#endif
