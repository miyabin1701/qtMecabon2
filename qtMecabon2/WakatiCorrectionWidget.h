#pragma once

#include <QWidget>
#include <QListView>
#include <QLabel>
#include <QTextBrowser>
#include <QTextEdit>
#include <QLineEdit>
#include <QToolButton>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QSplitter>
#include <QFrame>
#include <QStandardItemModel>
#include <QAbstractItemModel>
#include <QSortFilterProxyModel>
#include <QCloseEvent>
#include <QTimer>
#include <QMenu>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QJsonArray>
#include <QTabWidget>

#include <QMap>
#include <QFuture>
#include <QFutureWatcher>
#include "VocabularyDb.h"
#include "JMdictDb.h"
#include "ConfirmRequestDb.h"
#include "AozoraCorpusDb.h"
#include "FlowLayout.h"

class InfoWindow;
class ClaudeReadingClient;

class WakatiCorrectionWidget : public QWidget {
    Q_OBJECT
public:
    explicit WakatiCorrectionWidget(QWidget* parent = nullptr);
    void closeForAppShutdown();

    struct NBestCandidate {
        QStringList surfaces;
        QStringList features;
        QVector<bool> unknownFlags;  // MeCabの未知語ノード。読み欄で欠落理由を表示するため保持
        QVector<int> posids;         // MeCab品詞ID（node->posid、ContextReadingDb照合用）
        QString display;
        long cost = 0;  // 文章全体の累積コスト（EOSノードのcost）
    };
    void setCurrentFilePath(const QString& path) { currentFilePath_ = path; }
    void setInfoWindow(InfoWindow* infoWindow) { infoWindow_ = infoWindow; }

signals:
    void requestScrollToLine(int lineNumber);  // リスト選択時にエディタをジャンプさせる

public slots:
    // 辞書ビルド中は MeCab 依存機能を無効化する
    void setMecabBuildActive(bool active);

private slots:
    void onUpdateClicked();
    void onSkipClicked();
    void onIgnoreClicked();
    void onWordSelected(const QModelIndex& index);
    void refreshWordList();
    void onVocabContextMenu(const QPoint& pos);
    // ★ Tab1 確定済み
    void onConfirmedWordSelected(const QModelIndex& index);
    void onConfirmedUpdateClicked();
    void onConfirmedRevertClicked();
    void refreshConfirmedList();
    // Claude API
    void onClaudeReadingReady(const QString& surface, const QString& reading);

protected:
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* obj, QEvent* event) override;

private:
    void setupUi();
    void setupConfirmedTab(QWidget* tab);   // ★ Tab1 セットアップ
    void populateReadings(const QString& surface,
                          const QStringList& mecab, const QStringList& voicevox,
                          const QStringList& juman, const QStringList& kojien,
                          const QStringList& jmdict = {},
                          const QStringList& aozora = {},
                          const QMap<QString, QStringList>& kojienExamplesMap = {},
                          bool updateInfoWindow = true);
    QToolButton* createReadingButton(const QString& label, const QString& tooltip = {});

    // ★ タブウィジェット
    QTabWidget* tabWidget_ = nullptr;

    // Tab0 左側：語彙一覧
    QListView* wordListView_;
    QStandardItemModel* wordListModel_;
    QSortFilterProxyModel* wordListProxy_ = nullptr;
    QLineEdit* wordSearchEdit_ = nullptr;

    // 右側：原文と解析情報
    QLabel* sourceLabel_;          // 【誤読候補】/【未知語】バッジ（originalText_の上）
    QPushButton* locationButton_ = nullptr;  // ファイル名:行番号 ジャンプボタン
    QTextBrowser* originalText_;
    QLabel* mecabLabel_;
    QWidget* mecabAreaContent_;
    FlowLayout* mecabLayout_;
    QLabel* voicevoxLabel_;
    QWidget* voicevoxAreaContent_;
    FlowLayout* voicevoxLayout_;
    QLabel* jumanLabel_;
    QWidget* jumanAreaContent_;
    FlowLayout* jumanLayout_;
    QLabel* kojienLabel_;
    QWidget* kojienAreaContent_;
    FlowLayout* kojienLayout_;

    QLabel* jmdictLabel_;
    QWidget* jmdictAreaContent_;
    FlowLayout* jmdictLayout_;

    QLabel* aozoraLabel_;
    QWidget* aozoraAreaContent_;
    FlowLayout* aozoraLayout_;

    QPushButton* claudeLabel_ = nullptr;   // クリックでAPI問い合わせ
    QWidget* claudeAreaContent_ = nullptr;
    FlowLayout* claudeLayout_ = nullptr;

    QLineEdit* correctedEdit_;
    QLineEdit* commentEdit_ = nullptr;   // AIレビュー用コメント（任意）
    QPushButton* updateButton_;
    QPushButton* skipButton_;
    QPushButton* ignoreButton_;

    // 現在表示中の語彙
    UnconfirmedWord currentWord_;
    QString currentExample_;    // 選択語彙の原文（buildReadingsJson の "example" フィールド）
    QString currentFilePath_;   // 現在開いているファイルパス（textcanvas から設定）

    // ★ Tab1 確定済みリスト
    QListView* confirmedListView_ = nullptr;
    QStandardItemModel* confirmedListModel_ = nullptr;
    QSortFilterProxyModel* confirmedListProxy_ = nullptr;
    QLineEdit* confirmedSearchEdit_ = nullptr;
    QLabel* confirmedSurfaceLabel_ = nullptr;
    QLineEdit* confirmedReadingEdit_ = nullptr;
    QPushButton* confirmedUpdateButton_ = nullptr;
    QPushButton* confirmedRevertButton_ = nullptr;
    int confirmedCurrentId_ = -1;  // 確定済みタブで現在選択中の confirmDb_ ID
    Vocabulary confirmedCurrent_;       // 現在選択中の確定語彙

    // DB
    VocabularyDb vocabDb_;
    JMdictDb jmdictDb_;
    AozoraCorpusDb aozoraDb_;
    ConfirmRequestDb confirmDb_;
    QTimer* refreshTimer_ = nullptr;

    // Claude API
    ClaudeReadingClient* claudeClient_ = nullptr;
    QString currentDisplaySurface_;  // 現在表示中の語彙（Claude 応答の遅延マッチ用）

    bool appShuttingDown_ = false;
    InfoWindow* infoWindow_ = nullptr;

    // N-best 分かち書き候補
    QVector<NBestCandidate> nbestCandidates_;
    int selectedNBestIndex_ = -1;  // ユーザーが選択した候補インデックス（-1=未選択）
    QFutureWatcher<QVector<NBestCandidate>>* nbestWatcher_ = nullptr;

    // トークンナビ用
    struct TokenInfo {
        QString surface;
        QString mecab;
        QString baseForm;   // MeCab 原形（活用形の辞書検索フォールバック用）
        QString vvox;       // VoiceVox per-token 読み
        bool    isKanji = false;
        int     posid   = 0;  // MeCab 品詞ID
    };
    QVector<TokenInfo> tokens_;         // 現在文章のトークン一覧
    int  currentOccurrenceIndex_ = -1; // 現在選択中の出現indexindex（occurrenceIndices_内）
    QVector<int> occurrenceIndices_;   // tokens_ 中の対象語彙（currentWord_.originalWord）のindex一覧
    bool isNavigatingToken_ = false;   // 再入防止フラグ（キーリピートによるスタックオーバーフロー対策）
    bool isInOnWordSelected_ = false;      // onWordSelected 再入防止（Juman++ waitForFinished でイベントループが回る対策）
    QPersistentModelIndex pendingWordIndex_; // 再入中に受け取った選択（完了後に処理。モデルリセットで自動無効化）
    QMap<QString, QStringList> jumanppCache_; // surface→Juman++読みキャッシュ（loadTokens時にクリア）
    int currentPosid_     = 0;  // 現在選択語彙の品詞ID
    int currentPrevPosid_ = 0;  // 前トークンの品詞ID
    int currentNextPosid_ = 0;  // 後トークンの品詞ID

    // onWordSelected で取得した JMdict/Aozora をキャッシュ（showTokenReadings でDB引き直し失敗時のフォールバック用）
    QString     cachedDictSurface_;
    QStringList cachedJmdict_;
    QStringList cachedAozora_;

    // populateReadings() が最後に受け取った各ソースの読み候補（AIレビュー用クリップボードコピーに使用）
    // ★ infoウィンドウのログはmaximumBlockCount(既定1000行)で古いブロックが消えるため、
    // 確認ウィジェットを開いた時点で対象語彙のログが残っている保証がない。パネル表示と同じ
    // その場の解析結果（populateReadings への直近の引数）を都度保持し、それを報告に使う。
    QString     lastReadingsSurface_;
    QStringList lastMecabList_;
    QStringList lastVoicevoxList_;
    QStringList lastJumanList_;
    QStringList lastKojienList_;
    QStringList lastJmdictList_;
    QStringList lastAozoraList_;

    void loadTokens(const QJsonObject& topJson); // tokens配列+voicevoxKanaを持つトップレベルJSON
    void navigateToken(int delta, bool allowListNav = false);  // -1=前, +1=次
    void updateTokenHighlight();      // originalText_ のHTMLを現在選択に応じて更新
    void showTokenReadings();         // 選択中トークンの読みを下部パネルに表示
    void startNBestAnalysis(const QString& rawText);   // N-best解析を非同期起動
    void onNBestFinished();                            // 解析完了後に候補を表示
    void showNBestCandidates();                        // originalText_ 下部に候補を追記
    void selectNBestCandidate(int index);              // 候補クリック時
};

// N-best分かち書き解析（InfoWindow等から利用可能）
QVector<WakatiCorrectionWidget::NBestCandidate> runNBestAnalysis(const QString& rawText, int N = 5);
