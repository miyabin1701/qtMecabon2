// WebNovelFetchDialog.h
// カクヨム／小説家になろう作品の全話を取得し、textcanvas末尾への追記＋txt保存、
// ルビ一覧のCSV出力（work/seed/{作品名}.csv）を行うダイアログ
#pragma once

#include <QDialog>
#include <QFile>
#include <QStringList>

class QComboBox;
class QPushButton;
class QProgressBar;
class QLabel;
class QSlider;
class QNetworkAccessManager;
class QNetworkReply;
class QTimer;
class TextCanvas;
enum class PlayState;

class WebNovelFetchDialog : public QDialog {
    Q_OBJECT
public:
    explicit WebNovelFetchDialog(TextCanvas* targetCanvas, QWidget* parent = nullptr,
                                  const QString& preselectTitle = QString());
    ~WebNovelFetchDialog();

    // 現在どこかのWebNovelFetchDialogインスタンスでHTTP取得（目次 or 話）が
    // 実行中かどうか。アプリ終了時（MainWindow::closeEvent）が、取得中に
    // アプリを閉じてファイルが中途半端な状態にならないよう待つために使う。
    static bool isAnyFetchInProgress();

    // 再生開始時にTextCanvasから呼ばれる。まだ「取得開始」が押されていない
    // （＝startButton_が有効なまま）場合のみ、押されたのと同じ処理を行う。
    // 取得中・停止済み・URL未入力などで既にボタンが無効化されている場合は何もしない。
    void autoStartIfIdle();

private slots:
    void onStartClicked();
    void onStopClicked();
    void onPlayStateChanged(PlayState state);

private:
    // サイト判別（URLパターンで自動判定）。episodeIds_の意味が変わる：
    // Kakuyomu＝JSONから得た不透明なエピソードID文字列、Narou＝話数（"1","2",...）文字列。
    enum class NovelSite { Kakuyomu, Narou };

    void startTocFetch(const QString& workId);
    void onTocFinished(QNetworkReply* reply);
    void startNarouTocFetch(const QString& ncode, int page);
    void onNarouTocFinished(QNetworkReply* reply, int page);
    void finalizeTocAndStartFetching();  // 目次解析後の共通処理（保存先決定・レジューム確認・取得開始）
    void fetchNextEpisode();
    void onEpisodeFinished(QNetworkReply* reply);
    void processNarouTanpenBody();  // 短編（話一覧なしでTOCページ自体が本文）用、再取得せず即処理
    void parseKakuyomuEpisodeHtml(const QString& html, int episodeNo, QString& outTitle, QString& outBody);
    void parseNarouEpisodeHtml(const QString& html, int episodeNo, QString& outTitle, QString& outBody);
    void finishFetch(const QString& message);
    void appendOutput(const QString& text);
    void appendRubyRow(const QString& surface, const QString& reading,
                        int episodeNo, const QString& episodeTitle, const QString& context);
    void scheduleNextFetch();
    void checkPrefetchTrigger();  // 残り行数を監視し、閾値を切ったら次話取得をトリガー
    void saveResumeState();
    void populateUrlMru(const QString& preselectTitle = QString());

    static bool matchKakuyomuUrl(const QString& text, QString& outWorkId);
    static bool matchNarouUrl(const QString& text, QString& outNcode);
    static QString sanitizeFileName(QString name);
    static QString stripTags(QString html);
    static QString unescapeHtml(QString text);
    static QString csvEscape(const QString& field);
    static QString wrapParagraphForDisplay(const QString& paragraph);

    NovelSite site_ = NovelSite::Kakuyomu;
    bool narouIsTanpen_ = false;  // 短編（話一覧が存在せず、TOCページ自体が本文）
    QString narouTanpenHtml_;     // 短編時、目次取得時点で既に得ている本文HTML（再取得しない）

    TextCanvas* canvas_ = nullptr;
    QNetworkAccessManager* nam_ = nullptr;
    bool waitingForCatchUp_ = false;  // 話取得済み、まだ残り行数閾値を切っていない（次話取得待ち）
    bool stopped_ = false;
    QNetworkReply* activeReply_ = nullptr;
    QTimer* prefetchTimer_ = nullptr;  // 残り行数を定期監視し、閾値以下になったら次話取得

    QComboBox* urlEdit_ = nullptr;
    QPushButton* startButton_ = nullptr;
    QPushButton* stopButton_ = nullptr;
    QPushButton* closeButton_ = nullptr;
    QProgressBar* progressBar_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QSlider* opacitySlider_ = nullptr;  // 再生中の透明度調整（値=不透明度%、小さいほど透明）

    QString workId_;
    QString workTitle_;
    QStringList episodeIds_;
    int currentIndex_ = -1;

    QFile outputFile_;
    QFile reviewFile_;  // ルビ目視選別用（surface,reading,episode_no,episode_title,context）。
                        // *.csv だと MeCab辞書ビルドに誤読み込みされるため拡張子は .tsv にする
    QFile dicCsvFile_;  // MeCab辞書CSV形式のルビ候補一覧（x接頭辞で無効化済み）。
                        // reviewFile_ で目視確認後、有効にしたい行だけ x を外して本来の辞書CSVへ移す運用
    QString resumeFilePath_;  // {workDir}/{作品名}.resume.json（前回取得済み話の記録、新章追いかけ用）

    // 全インスタンス共通のHTTP取得中カウンタ（isAnyFetchInProgress()用）。
    // ダイアログは複数開ける可能性があり、MainWindow側は個々のインスタンスへの
    // ポインタを保持していないため、静的カウンタで横断的に判定する。
    static int s_activeFetchCount;
};
