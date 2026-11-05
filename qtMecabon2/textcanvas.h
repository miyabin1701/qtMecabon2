
// TextCanvas.h
#pragma once

#include <QWidget>
#include "lineoffsetindex.h"
#include "findreplacedialog.h"
#include "mainwindow.h"
#include "MecabParserThread.h"

#include <QString>
#include <QSet>
#include <QVector>
#include <QResizeEvent>
#include <QKeyEvent>
#include <QScrollBar>
#include <deque>
//#include <QTextCodec>
#include <QStringConverter>
#include <QPointer>
#include "VocabDb.h"
#include "ConfirmRequestDb.h"

class MainWindow;  // ← 🔹前方宣言に変更！
class WakatiCorrectionWidget;
class WebNovelFetchDialog;
struct PlaybackHistoryEntry;  // Globals.h（historySearchOffsetForChunk()引数用の前方宣言）


QString parseEscapes(const QString& text);
//QTextCodec* codecFromCodePage(int codePage);

class QResizeEvent;
class QPaintEvent;

enum class LineType { Original, Modified, Inserted };
enum class LineEnding { LF, CRLF, CR };

struct Line {
    LineType type;
    int originalLineIndex = -1;
    qint64 byteOffset = -1;
    qint64 nextByteOffset = -1;
    QString updatedText;
};

// Undo履歴の最大件数
constexpr static int MAX_UNDO_DEPTH = 100;

enum class EditType { Insert, Delete, Overwrite };

struct EditAction {
    EditType type;
    int line;
    int column;
    QString text;
    QString extra;  // ← 挿入時の元の末尾（"販売すること..."）を保存する
};

class TextCanvas : public QWidget {
    Q_OBJECT
public:
    explicit TextCanvas(QWidget* parent = nullptr);
	~TextCanvas();
    void setLines(const QVector<QString>& lines);
    void scrollBy(int delta);  // スクロール処理用
    void setDarkMode(bool enabled);
//    void setFile(const QString& path);
public:
    void setFile(const QString& path, int codePage = 0);
    void insertTextAtCursor(const QString& text);
    void appendTextAtEnd(const QString& text);  // 末尾追記。現在のカーソル（＝読み上げ位置）は退避・復元して動かさない
    void setDisplayTitle(const QString& title);  // タイトルバー表示用の題名を上書き（Web小説取得等、未保存でも作品名を表示するため）
    // ファイル未オープン（新規/無題）のキャンバスに、直接書き込み先のファイルパスだけを関連付ける。
    // setFile()と異なりディスクからの再読み込みは行わない（Web小説取得のように、
    // 既にキャンバス側へappendTextAtEnd()で追記済みの内容と、ファイル側への直接追記を
    // 同じパスとして扱うためのもの）。これを呼んでおくことで、閉じる際の未保存確認で
    // 正しい保存先へ上書き保存できるようになる（ユーザーがキャンバス上で手動削除等の
    // 編集をしていた場合もその内容がファイルへ反映される）。
    void setAssociatedFilePath(const QString& path);
    // Web小説取得のappendTextAtEnd()直後、その内容を出力ファイルへ直接書き込み済みで
    // 別途保存不要と判明した場合に、その1回分のmodifiedCount増分だけを打ち消す。
    // ユーザーが手動で行った他の編集分はそのまま残るため、未保存確認自体は
    // 従来通り正しく機能する（Web取得分のみを未保存扱いから除外する）。
    void cancelLastAutoSavedModification();
    void moveCursorToEnd();
    void selectAll();
    void deleteSelectedText();
    QString getSelectedText() const;
	void setPlaybackLine(int line);
    QString getEffectiveLineText(int lineIndex) const;
    int totalLines() const;
	void startFeedToMecab(QObject* parent);
	// TextCanvas.h
	void setMecabThread(MecabParserThread* thread);
	void selectByOriginalText(int lineNumber, const QString& wakatiText, const QString& rawText = QString(), int searchFromOffset = 0);
	bool selectHistoryEntryAtClick(int lineNumber, int column);
	// Pause中の再生履歴ナビ（Key_Up/Down相当）を、TextCanvasがキーボードフォーカスを
	// 持っていなくても外部（InfoWindow等の別トップレベルウィンドウ）から起動できるように
	// 公開したもの。delta=-1で1つ前、+1で1つ後のチャンクへ移動しTextCanvas/InfoWindow
	// 両方を同期する。移動できなければfalseを返す。
	bool navigateHistory(int delta);
	// Key_Up/Down相当の履歴ナビをPlayState込みで判定して実行する共通処理。
	// Pause中はそのままnavigateHistory(delta)。Play中はdelta<0（前へ）の場合のみ
	// 自動でPauseへ移行してからnavigateHistory(delta)する（delta>0はPlay中は何もしない）。
	// どちらでもなければfalseを返し、呼び出し側は通常のキー処理にフォールバックする。
	// TextCanvas自身のhandleNavigationKeys()と、InfoWindow::eventFilter()（フォーカスが
	// InfoWindow側のQPlainTextEditにあってキー入力がTextCanvasまで届かないケース）の
	// 両方から呼ばれる共通ロジック。
	bool historyNavigateOnKey(int delta);
	// Pause中、Up/Down履歴ナビや編集操作で今いる位置が分からなくなった際に、
	// Pauseした瞬間に反転表示されていたチャンクへピンポイントで戻る（Key_Right相当）。
	// pausedHistoryIndex_未設定（-1）またはPause中でなければ何もせずfalseを返す。
	bool returnToPausedPosition();
#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
	void registerCurrentSelectionToConfirmDb();
#endif
	void exportMisreadReport();
	int  getCursorLine() const { return cursorLine; }
	int  getPausedCursorLine() const { return pausedCursorLine; }  // [pauseRace調査用]
	bool hasCursorMovedSincePause() const {
        return pausedCursorLine >= 0 && cursorLine != pausedCursorLine;
    }

//----------------------------------------------
    // --- 以下は仮の補助関数の定義（中身は TextCanvas 側で実装） ---
    void copySelectionToClipboard();
    void pasteFromClipboard();
    bool hasSelection() const;
    void replaceSelectionWithText(const QString& text);
    bool confirmClose(QWidget* parent);
    void openFileWithDialog(QWidget* parent);
    void loadSettings();
    void saveSettings();
    void setMainWindow(MainWindow* mw) {
        parentMainWindow = mw;
    }
    MainWindow* mainWindow() const { return parentMainWindow; }
	void updateMruLine();

	void requestAsyncAbort() { asyncAbortFlag = true; }
	bool isAsyncAbortRequested() const { return asyncAbortFlag; }
#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
    QPointer<WakatiCorrectionWidget> wakatiWidget_; // 破棄検知もできる安全ポインタ
#endif

    // 再生開始時、このキャンバスに紐づくWebNovelFetchDialogが開いたまま
    // まだ取得開始されていなければ自動的に取得開始する（取得し忘れ防止）。
    QPointer<WebNovelFetchDialog> webFetchDialog_;
    void autoStartWebFetchIfDialogOpen();
//----------------------------------------------
public slots:
    void handleReplaceAll(const QString& searchText, const QString& replacement);
private slots:
    void onMecabFeedRequested();
	void showAboutDialog();
#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
    void showWakatiCorrection();   // メニューから呼ぶ
#endif

signals:
    void requestMecabAnalysis(const QString& text);
    void requestNBestAnalysis(const QString& text);
    // Pause中、Key_Rightで既にポーズ位置へ戻っている状態から更にKey_Rightを
    // 押した場合に発行（＝再生再開の意思表示）。WindowedTextEditor側で
    // Playボタンと同じ再開処理を呼んでもらう。
    void resumePlaybackRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    QSize sizeHint() const override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    bool focusNextPrevChild(bool next) override;
	void closeEvent(QCloseEvent* event) override;

private:
	QString defaultVocabPath();
//    void copySelectionToClipboard();
//    void pasteFromClipboard();
//    QString getSelectedText();
//    void insertTextAtCursor(const QString& text);
    void loadLinesAround(int startLine);
//    void loadCluster();
    void ensureCursorVisible(bool center = false);
    QString readTextLineRaw(qint64 offset, qint64 nextOffset) const;
    void loadLinesAroundBinary(int targetLine);
    void onOffsetsReady();
    bool isReady() const;
    void buildLinesFromFileAsync();
    QString getLine(int lineIndex);
    int getLineLength(int lineIndex);
    void updateHorizontalScroll();
    void increaseFontSize();
    void decreaseFontSize();
    void activateZoomButtons();
    bool handleTextInput(QKeyEvent* event);
    bool handleEditingKeys(QKeyEvent* event);
    bool handleBackspace();
    bool handleDelete();
    bool handleReturn();
    bool handleNavigationKeys(QKeyEvent* event);
    void handlePaste();
    void pushUndo(const EditAction& action);
    void handleUndo();
    void handleRedo();
    void copySelectedTextToClipboard();
    QRect characterRect(int line, int column) const;
    bool isWithinSelection(int line, int col) const;
    int positionToColumn(int line, int x);
    void showFindDialog();
    void showBookmarkListDialog();
public:
    void findNext(const QString& searchText, bool forward);
    // historySearchOffsetForChunk()（private）の公開ラッパー。再生中のリアルタイム
    // 反転表示（onChunkPlaybackStarted）から、同一行内チャンクの検索開始オフセットを
    // 取得するために使う。lineNumber/chunkIdのみを使う簡易PlaybackHistoryEntryを内部で構築する。
    int historySearchOffsetForLineChunk(int lineNumber, uint32_t chunkId);
    // selectByOriginalText()はselectionEndLineをcursorLineに設定するため、複数行に
    // またがるチャンクだとcursorLineがそのチャンク本来のlineNumberと一致しなくなる。
    // これによりPause時のpausedHistoryIndex_算出（findIndexForLine(cursorLine)）が失敗し、
    // returnToPausedPosition()（Key_Right）が機能しなくなる回帰が発生した。
    // onChunkPlaybackStarted()からselectByOriginalText()呼び出し直後にcursorLineを
    // チャンク本来のlineNumberへ強制的に合わせ直すための公開セッター。
    // ★selectByOriginalText()はcursorLine=selectionEndLine（チャンク末尾行）で
    // scrollToCursorIfNeeded()を実行済みのため、複数行にまたがる長いチャンク
    // （短い行が連結された場合）だと画面がチャンク末尾を中心に大きくジャンプし、
    // 次の短いチャンクで手前に戻る…という上下スクロールで目が追えなくなる不具合があった。
    // ここでcursorLineをチャンク本来の開始行に戻した上で再度スクロール位置を
    // 合わせ直すことで、常に「読んでいる文の先頭」を基準に画面が動くようにする。
    void syncCursorLineForPlayback(int lineNumber) { cursorLine = lineNumber; scrollToCursorIfNeeded(); }
private:
    void replaceCurrent(const QString& replacement);
    void replaceAll(const QString& searchText,
    const QString& replacement,
    QWidget* dialogWindow); // ← ダイアログポインタ追加
    void replaceAll(const QString& searchText, const QString& replacement);
    void scrollToCursorIfNeeded();
    // searchFromOffset: combined（正規化後連結テキスト）内でこのオフセット以降のみを検索する。
    // 同一lineNumberを共有する複数チャンクが同じ文字列を含む場合（例:「一団と、」が同一行に
    // 複数回出現）、indexOf()は常に最初の出現にマッチしてしまい、2番目以降のチャンクが
    // 誤って1番目の位置にハイライトされる不具合があった。チャンクは生成順=原文中の出現順その
    // ものなので、直前の同一lineNumberチャンクの一致終了位置以降から検索すれば正しい出現に
    // 一致する（historySearchOffsetForChunk()が呼び出し側でこれを計算する）。
    // outMatchEndOffset: 一致した場合、combined座標系での一致終了位置（次チャンクのsearchFromOffset
    // に使う）を返す。フォールバック時や不一致時はsearchFromOffsetのまま変化しない。
    void resolveOriginalTextRange(int lineNumber, const QString& wakatiText, const QString& rawText,
                                   int& outStartLine, int& outStartCol,
                                   int& outEndLine, int& outEndCol,
                                   bool* outWasFallback = nullptr,
                                   int searchFromOffset = 0,
                                   int* outMatchEndOffset = nullptr);
    // playbackHistory内で指定エントリeと同一lineNumberを共有する、eより前（chunkId昇順で手前）の
    // チャンクをすべて順に解決し、その一致終了位置（combined座標）を返す。resolveOriginalTextRange()
    // のsearchFromOffsetとして渡すことで、同一文字列の2回目以降の出現を正しく選べるようにする。
    int historySearchOffsetForChunk(const PlaybackHistoryEntry& e);
    bool safeOverwriteToFile(const QString& path);
    void saveFileAs();
    void updateWindowTitle(bool force = false);
    bool isModified() const;
	void showMenuPopup(); // メニューを開く処理（任意で定義）


    QRect zoomInRect() const { return QRect(width() - 90, height() - 45, 60, 30); }
    QRect zoomOutRect() const { return QRect(width() - 160, height() - 45, 60, 30); }
    QRect infoButtonRect() const { return QRect(width() - 230, height() - 45, 60, 30); }
    QRect menuButtonRect() const { 
		QFontMetrics metrics(editorFont);
		int buttonWidth = 40;
		int buttonHeight = metrics.height();
		return QRect(width() - buttonWidth - 10, 5, buttonWidth, buttonHeight); }

    QPointer<MainWindow> parentMainWindow = nullptr;
//    QPointer<WakatiCorrectionWidget> wakatiWidget_; // 破棄検知もできる安全ポインタ
	VocabDb VocabDb_;
	ConfirmRequestDb confirmDb_;

	bool asyncAbortFlag = false;
//private:
//	MecabParserThread* mecabThread = nullptr;
	QPointer<MecabParserThread> mecabThread = nullptr;

	bool initialResizeHandled = false;
//    std::deque<Line> lines;  // または QList<Line>
    QVector<QString> lineBuffer;
//    QVector<QString> lines;
    QFont editorFont;
    bool darkModeEnabled = false;
    int lineHeight = 0; // ← 追加
    QScrollBar* vScroll = nullptr;
    QScrollBar* hScroll = nullptr;
//    QTimer* zoomHoverTimer = nullptr;
    QTimer* testTextTimer = nullptr;
//    bool showZoomButtons = false;
    bool showTestText = false;
    int cursorLineIndex = 0;  // ← これを追加
    QTimer* zoomHoverTimer = nullptr;
    bool hoveringZoomArea = false;
    bool zoomButtonsVisible = false;
	QTimer* menuHoverTimer = nullptr;
	bool hoveringMenuArea = false;
	bool menuButtonVisible = false;

    FindReplaceDialog* findDialog = nullptr;

    bool loadPending = false;
    QString pendingFilePath;
    int pendingCodePage;
    int pendingJumpLine = -1;  // ブックマークジャンプ時のMRU復元行を上書きする一時指定（-1=未指定）
    bool pendingJumpCenter = false;  // pendingJumpLine適用後、画面上下中央に表示するか

    QString titleOverride_;  // setDisplayTitle() で設定。空でなければタイトルバーのファイル名表示をこれに差し替える

    bool insertModeOnDrop = false;  // デフォルト：置き換え
    int fileCodePage = 65001;
    LineEnding fileLineEnding = LineEnding::LF; // デフォルトはLF
//    int fileCodePage = 65001; // default UTF-8
//    LineEnding fileLineEnding = LineEnding::LF;
//    std::deque<Line> lines;
    std::vector<Line> lines;

    QPair<int, int> selectionStart = {-1, -1};
    QPair<int, int> selectionEnd = {-1, -1};
    LineOffsetIndex* offsetIndex;
    int scrollOffset = 0;  // クラスのprivateメンバとして定義
    int hScrollOffset = 0;  // クラスのprivateメンバとして定義
    // appendTextAtEnd()からinsertTextAtCursor()を呼ぶ間だけtrueにする。
    // 末尾追記時はカーソルが一時的にファイル末尾へ移動するため、
    // insertTextAtCursor()内の自動スクロール調整が読み上げ位置とは無関係な
    // 末尾方向へスクロールを飛ばしてしまう（→復元後に再センタリングされるまでの
    // 間、画面がガクッと動いて見える）。これを避けるため一時的に抑制する。
    bool suppressScrollAdjustOnInsert_ = false;
//    QVector<QString> lineBuffer;       // 現在表示中の行群（クラスタ分）
    QString filePath;                  // 読み込み対象ファイルのパス
    qint64 fileSize = 0;               // ファイルサイズ（バイト単位）
    int fontSize = 14;  // 初期フォントサイズ
    int modifiedCount = 0;
    int cursorLine = 0;
    int cursorColumn = 0;
    // Pause中に本文をクリックして選んだ、誤読報告の対象語彙。
    // 文（再生チャンク）の選択とは分けて保持し、N-best学習画面へ渡す。
    QString misreadTargetSurface_;
    bool pendingReviewContinuous_ = false; // FIFO確認中は登録後すぐ次の未確認例を開く
    bool pendingReviewHeldMode_ = false; // trueならpendingではなくheld_ai（保留分）を順送りする
    bool misreadReportDialogOpen_ = false; // 非モーダル誤読レポートの二重起動防止
    bool reopenMisreadSameContext_ = false;
    QString reopenMisreadPreviousText_;
    QString reopenMisreadCurrentText_;
    QString reopenMisreadNextText_;
    int reopenMisreadLineNumber_ = -1;
    quint32 reopenMisreadChunkId_ = 0;
    // 「スキップして次へ」で見送った例のid。ステータスは変更せず(pendingのまま)、
    // このセッション中だけ同じ例を再表示しないようにする。
    QSet<qlonglong> skippedPendingReviewIds_;
    bool cursorVisible = true;
    bool insertMode = true;
    int selectionStartLine = -1;
    int selectionStartColumn = -1;
    int selectionEndLine = -1;
    int selectionEndColumn = -1;
    bool selecting = false;
	QTimer* cursorTimer = nullptr;
	QTimer* mecabFeedTimer = nullptr;
	int feedLineIndex = 0;
	QString mecabFeedNextText;          // onMecabFeedRequested の行マージ用（セッション間リセット）
	QString mecabSentenceBuffer_;       // 文単位バッファ
	int mecabSentenceStartLine_ = 0;    // バッファ先頭の行番号
	int maxLineLenSeen_ = 0;            // 文書中の最大行長（箇条書き判定の相対閾値用）
    bool dragging = false;   // マウスでドラッグ中か
    int  pausedCursorLine = -1;  // Pause時点のカーソル行（-1=未Pause）
    int  pausedHistoryIndex_ = -1;  // Pause時点でplaybackHistoryが指していたチャンクのindex（-1=未Pause）
                                     // Key_Right（returnToPausedPosition）で、Up/Down履歴ナビや
                                     // 編集でカーソルがPause時点から動いてしまった後も、
                                     // 元の反転位置へピンポイントで戻れるようにするため保持する。
    // Key_Rightで既にポーズ位置へ戻っているかどうか。trueの状態で更にKey_Rightを
    // 押すと再生再開（resumePlaybackRequested）を発行する。他のキー操作やマウス
    // クリックでカーソルが動いたら false に戻す（handleNavigationKeys/mousePressEvent）。
    bool atPausedPosition_ = false;
    // 操作履歴
    std::vector<EditAction> undoStack;
    std::vector<EditAction> redoStack;


public:

    std::atomic_bool asyncBusy = false;
    volatile std::atomic_bool asyncAbortRequested = false;
 
};

