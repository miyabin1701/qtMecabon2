// WebNovelFetchDialog.cpp
#include "WebNovelFetchDialog.h"
#include "textcanvas.h"
#include "WindowedTextEditor.h"
#include "profilemanager.h"
#include "PlayState.h"

#include <QComboBox>
#include <QPushButton>
#include <QProgressBar>
#include <QLabel>
#include <QSlider>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <algorithm>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonValue>
#include <QRegularExpression>
#include <QMessageBox>
#include <QTimer>
#include <QDir>
#include <QFileInfo>
#include <QUrl>

namespace {
const char* kUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/120.0 Safari/537.36";
constexpr int kEpisodeWaitMs = 1500;  // 話間ウェイト（1〜2秒）
// 残り行数（30文字/行）がこの値以下になったら次話取得を開始する。
// 取得＋解析には数秒かかるため、読み上げが本当に末尾に到達してから取得を始めると
// 読み上げが一時停止して聞こえてしまう。読み終える前に十分な余裕を持って先取りする。
constexpr int kPrefetchRemainingLines = 15;
constexpr int kPrefetchCheckIntervalMs = 1000;  // 残り行数の監視間隔
}

int WebNovelFetchDialog::s_activeFetchCount = 0;

bool WebNovelFetchDialog::isAnyFetchInProgress()
{
    return s_activeFetchCount > 0;
}

WebNovelFetchDialog::WebNovelFetchDialog(TextCanvas* targetCanvas, QWidget* parent,
                                         const QString& preselectTitle)
    : QDialog(parent)
    , canvas_(targetCanvas)
    , nam_(new QNetworkAccessManager(this))
{
    setWindowTitle(tr("Web小説取得"));
    setAttribute(Qt::WA_DeleteOnClose);

    urlEdit_ = new QComboBox(this);
    urlEdit_->setEditable(true);
    urlEdit_->setPlaceholderText(tr("https://kakuyomu.jp/works/xxx または https://ncode.syosetu.com/nxxxxxx/"));
    urlEdit_->setMinimumWidth(340);
    populateUrlMru(preselectTitle);
    if (preselectTitle.isEmpty())
        urlEdit_->setCurrentIndex(-1);  // 空欄スタート（プレースホルダー表示、選ぶまで自動入力しない）

    startButton_ = new QPushButton(tr("取得開始"), this);
    stopButton_ = new QPushButton(tr("停止"), this);
    stopButton_->setEnabled(false);
    closeButton_ = new QPushButton(tr("閉じる"), this);

    progressBar_ = new QProgressBar(this);
    progressBar_->setMinimum(0);
    progressBar_->setValue(0);

    statusLabel_ = new QLabel(tr("カクヨム／小説家になろうの作品ページ（目次 or 話）のURLを入力してください"), this);
    statusLabel_->setWordWrap(true);

    // 再生中はこのダイアログが半透明になり裏のテキストの邪魔にならないようにしているが、
    // 透明度を固定にせずスライダーで調整できるようにする（設定に保存、次回起動時も維持）
    int opacityPercent = ProfileManager::instance().settings().oper.webNovelFetchDialogOpacityPercent;
    opacityPercent = std::clamp(opacityPercent, 10, 100);
    auto* opacityLabel = new QLabel(tr("再生中の透明度:"), this);
    opacitySlider_ = new QSlider(Qt::Horizontal, this);
    opacitySlider_->setRange(10, 100);  // 10%未満は文字が読めなくなるため下限を設ける
    opacitySlider_->setValue(opacityPercent);
    opacitySlider_->setToolTip(tr("再生中のこのダイアログの不透明度（小さいほど透明）"));
    auto* opacityLayout = new QHBoxLayout;
    opacityLayout->addWidget(opacityLabel);
    opacityLayout->addWidget(opacitySlider_, 1);
    connect(opacitySlider_, &QSlider::valueChanged, this, [this](int value) {
        ProfileManager::instance().settings().oper.webNovelFetchDialogOpacityPercent = value;
        // 現在再生中ならスライダー操作にすぐ追従させる
        if (PlayStateManager::instance().getPlayState() == PlayState::Play) {
            setWindowOpacity(value / 100.0);
        }
    });

    auto* urlLayout = new QHBoxLayout;
    urlLayout->addWidget(new QLabel(tr("URL:"), this));
    urlLayout->addWidget(urlEdit_);

    auto* buttonLayout = new QHBoxLayout;
    buttonLayout->addWidget(startButton_);
    buttonLayout->addWidget(stopButton_);
    buttonLayout->addWidget(closeButton_);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->addLayout(urlLayout);
    mainLayout->addLayout(buttonLayout);
    mainLayout->addWidget(progressBar_);
    mainLayout->addWidget(statusLabel_);
    mainLayout->addLayout(opacityLayout);

    resize(440, 150);

    // デフォルトでは親ウインドウの縦中央（＝丁度読み上げ位置付近）に表示されてしまい、
    // 目で追っている文字と重なるため、上寄りに表示する
    // （画面下側は目で先読みして画面下端まで到達しがちなので避ける）
    if (parent) {
        const QRect parentFrame = parent->window()->frameGeometry();
        const int x = parentFrame.left() + (parentFrame.width() - width()) / 2;
        const int y = parentFrame.top() + 80;
        move(x, y);
    }

    connect(startButton_, &QPushButton::clicked, this, &WebNovelFetchDialog::onStartClicked);
    connect(stopButton_, &QPushButton::clicked, this, &WebNovelFetchDialog::onStopClicked);
    connect(closeButton_, &QPushButton::clicked, this, &WebNovelFetchDialog::close);
    connect(&PlayStateManager::instance(), &PlayStateManager::playStateChanged,
            this, &WebNovelFetchDialog::onPlayStateChanged);

    // 残り行数を定期監視し、閾値を切ったら次話取得をトリガーする
    // （Play/Stop状態のシグナルではなく、実際の読み上げ位置=cursorLineに基づく判定なので、
    // 　再生していない間は誤発火せず、かつ読み終わる前に十分な余裕を持って先取りできる）
    prefetchTimer_ = new QTimer(this);
    prefetchTimer_->setInterval(kPrefetchCheckIntervalMs);
    connect(prefetchTimer_, &QTimer::timeout, this, &WebNovelFetchDialog::checkPrefetchTrigger);
}

WebNovelFetchDialog::~WebNovelFetchDialog()
{
    // 取得中（activeReply_が生きている）にダイアログ自体が閉じられた場合、
    // connect(reply, finished, this, ...) はコンテキストオブジェクトthisの破棄と同時に
    // 自動切断されるため、onTocFinished/onEpisodeFinished側のカウンタ減算が実行されない。
    // ここで確実に帳尻を合わせ、s_activeFetchCountが残留してisAnyFetchInProgress()が
    // 永久にtrueのまま＝アプリが二度と閉じられなくなる不具合を防ぐ。
    if (activeReply_) {
        --s_activeFetchCount;
    }
}

void WebNovelFetchDialog::onPlayStateChanged(PlayState state)
{
    // 読み上げ中はダイアログを半透明にして裏のテキストの邪魔にならないようにする
    // （透明度はダイアログ上のスライダーで調整可能）
    const int opacityPercent = opacitySlider_ ? opacitySlider_->value() : 35;
    setWindowOpacity(state == PlayState::Play ? opacityPercent / 100.0 : 1.0);
}

void WebNovelFetchDialog::checkPrefetchTrigger()
{
    if (stopped_ || !waitingForCatchUp_) return;
    if (!canvas_) return;
    if (currentIndex_ >= episodeIds_.size()) return;

    const int remaining = canvas_->totalLines() - canvas_->getCursorLine();
    if (remaining > kPrefetchRemainingLines) return;

    waitingForCatchUp_ = false;
    statusLabel_->setText(tr("%1 / %2話 完了").arg(currentIndex_).arg(episodeIds_.size()));
    QTimer::singleShot(kEpisodeWaitMs, this, &WebNovelFetchDialog::fetchNextEpisode);
}

void WebNovelFetchDialog::onStopClicked()
{
    if (stopped_) return;
    stopped_ = true;
    waitingForCatchUp_ = false;
    if (prefetchTimer_) prefetchTimer_->stop();

    if (activeReply_) {
        activeReply_->abort();  // finished() は発火するが onTocFinished/onEpisodeFinished 側で stopped_ を見て何もしない
    }

    if (outputFile_.isOpen()) outputFile_.close();
    if (reviewFile_.isOpen()) reviewFile_.close();
    if (dicCsvFile_.isOpen()) dicCsvFile_.close();

    stopButton_->setEnabled(false);
    statusLabel_->setText(tr("%1 / %2話で停止しました").arg(currentIndex_).arg(episodeIds_.size()));
}

void WebNovelFetchDialog::scheduleNextFetch()
{
    if (stopped_) return;

    // 連続取得によるボット判定を避けつつ、読み上げが途切れないようにするため、
    // 「即座に次話取得」でも「読み終わるまで待つ」でもなく、残り行数を定期監視して
    // 閾値（kPrefetchRemainingLines）を切った時点で先取りする方式にしている
    // （実装はcheckPrefetchTrigger()。ここではその監視を開始するだけ）。
    // 再生していない間は残り行数が減らないため誤って先走ることはなく、
    // 逆に読み終わる直前まで待ってから取得を始めると取得＋解析の数秒間だけ
    // 読み上げが一時停止して聞こえてしまう問題を、この方式で解消している。
    waitingForCatchUp_ = true;
    statusLabel_->setText(tr("%1 / %2話 完了（残り%3行で次話取得）")
                               .arg(currentIndex_).arg(episodeIds_.size()).arg(kPrefetchRemainingLines));
    if (prefetchTimer_ && !prefetchTimer_->isActive()) prefetchTimer_->start();
}

bool WebNovelFetchDialog::matchKakuyomuUrl(const QString& text, QString& outWorkId)
{
    static const QRegularExpression workIdRe(R"(kakuyomu\.jp/works/(\d+))");
    const QRegularExpressionMatch m = workIdRe.match(text);
    if (!m.hasMatch()) return false;
    outWorkId = m.captured(1);
    return true;
}

bool WebNovelFetchDialog::matchNarouUrl(const QString& text, QString& outNcode)
{
    // R18(novel18.syosetu.com)は対象外。一般向けncode.syosetu.comのみ対応する。
    static const QRegularExpression ncodeRe(R"(ncode\.syosetu\.com/(n[0-9a-z]+))",
                                             QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = ncodeRe.match(text);
    if (!m.hasMatch()) return false;
    outNcode = m.captured(1).toLower();
    return true;
}

void WebNovelFetchDialog::autoStartIfIdle()
{
    // startButton_がまだ有効＝ユーザーがまだ「取得開始」を押していない状態。
    if (!startButton_ || !startButton_->isEnabled()) return;

    // URLが未入力／不正な場合、onStartClicked()はそのまま呼ぶと警告ダイアログを
    // 出してしまう。自動起動（再生ボタン経由）でそれをユーザーに見せるのは
    // 意図しない割り込みになるため、有効なURLが入っている場合のみ自動開始する
    // （右クリックメニューから何も入力せずに開いただけのダイアログでは何もしない）。
    QString dummy;
    if (!urlEdit_) return;
    const QString text = urlEdit_->currentText();
    if (!matchKakuyomuUrl(text, dummy) && !matchNarouUrl(text, dummy)) return;

    onStartClicked();
}

void WebNovelFetchDialog::onStartClicked()
{
    const QString text = urlEdit_->currentText();
    QString workId;
    QString ncode;
    const bool isKakuyomu = matchKakuyomuUrl(text, workId);
    const bool isNarou = !isKakuyomu && matchNarouUrl(text, ncode);
    if (!isKakuyomu && !isNarou) {
        QMessageBox::warning(this, tr("URLエラー"),
                              tr("カクヨムまたは小説家になろうの作品URLが見つかりません。\n"
                                 "例: https://kakuyomu.jp/works/1234567890123456789\n"
                                 "例: https://ncode.syosetu.com/n1234ab/"));
        return;
    }

    startButton_->setEnabled(false);
    stopButton_->setEnabled(true);
    urlEdit_->setEnabled(false);
    progressBar_->setValue(0);
    stopped_ = false;
    statusLabel_->setText(tr("作品情報を取得中..."));

    if (isKakuyomu) {
        site_ = NovelSite::Kakuyomu;
        startTocFetch(workId);
    } else {
        site_ = NovelSite::Narou;
        narouIsTanpen_ = false;
        narouTanpenHtml_.clear();
        startNarouTocFetch(ncode, 1);
    }
}

void WebNovelFetchDialog::startTocFetch(const QString& workId)
{
    workId_ = workId;

    QNetworkRequest req(QUrl(QString("https://kakuyomu.jp/works/%1").arg(workId_)));
    req.setRawHeader("User-Agent", kUserAgent);

    QNetworkReply* reply = nam_->get(req);
    activeReply_ = reply;
    ++s_activeFetchCount;
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        onTocFinished(reply);
    });
}

void WebNovelFetchDialog::onTocFinished(QNetworkReply* reply)
{
    reply->deleteLater();
    if (activeReply_ == reply) activeReply_ = nullptr;
    --s_activeFetchCount;

    if (stopped_) return;

    if (reply->error() != QNetworkReply::NoError) {
        finishFetch(tr("目次の取得に失敗しました: %1").arg(reply->errorString()));
        startButton_->setEnabled(true);
        stopButton_->setEnabled(false);
        urlEdit_->setEnabled(true);
        return;
    }

    const QString html = QString::fromUtf8(reply->readAll());

    static const QRegularExpression nextDataRe(
        R"(<script id="__NEXT_DATA__" type="application/json">(.*?)</script>)");
    const QRegularExpressionMatch m = nextDataRe.match(html);
    if (!m.hasMatch()) {
        finishFetch(tr("作品情報(__NEXT_DATA__)の解析に失敗しました。ページ構造が変わった可能性があります。"));
        startButton_->setEnabled(true);
        stopButton_->setEnabled(false);
        urlEdit_->setEnabled(true);
        return;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(m.captured(1).toUtf8());
    const QJsonObject state = doc.object()
        .value("props").toObject()
        .value("pageProps").toObject()
        .value("__APOLLO_STATE__").toObject();

    const QJsonObject work = state.value(QString("Work:%1").arg(workId_)).toObject();
    if (work.isEmpty()) {
        finishFetch(tr("作品情報が見つかりません。URLを確認してください。"));
        startButton_->setEnabled(true);
        stopButton_->setEnabled(false);
        urlEdit_->setEnabled(true);
        return;
    }

    workTitle_ = work.value("title").toString();
    if (canvas_) canvas_->setDisplayTitle(workTitle_);  // タイトルバーの「無題」を作品名表示に差し替える

    episodeIds_.clear();
    const QJsonArray tocRefs = work.value("tableOfContentsV2").toArray();
    for (const QJsonValue& chapterRefVal : tocRefs) {
        const QString chapterKey = chapterRefVal.toObject().value("__ref").toString();
        const QJsonObject chapter = state.value(chapterKey).toObject();
        const QJsonArray unions = chapter.value("episodeUnions").toArray();
        for (const QJsonValue& epRefVal : unions) {
            const QString epRef = epRefVal.toObject().value("__ref").toString();  // "Episode:12345"
            const int colonIdx = epRef.indexOf(':');
            if (colonIdx >= 0) {
                episodeIds_ << epRef.mid(colonIdx + 1);
            }
        }
    }

    if (episodeIds_.isEmpty()) {
        finishFetch(tr("話一覧が取得できませんでした。"));
        startButton_->setEnabled(true);
        stopButton_->setEnabled(false);
        urlEdit_->setEnabled(true);
        return;
    }

    finalizeTocAndStartFetching();
}

// 目次解析後の共通処理（保存先決定・レジューム確認・取得開始）。
// カクヨム／なろう双方の目次パース完了後、ここから合流する。
void WebNovelFetchDialog::finalizeTocAndStartFetching()
{
    // 出力先（本文.txt/resume.json）: oper.novelSaveFolder。
    // ルビCSV（辞書ビルド素材）だけは別に mecab.systemDictionaryBuildFolder/seed 配下に保存する
    // （目的が違う2つのフォルダ設定を混同しないよう分離している）。
    const QString novelDir = ProfileManager::instance().settings().oper.novelSaveFolder;
    const QString workDir = ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder;
    if (novelDir.isEmpty()) {
        finishFetch(tr("Web小説取得の保存先フォルダが設定に未設定のため保存先を決定できません。設定ダイアログで指定してください。"));
        startButton_->setEnabled(true);
        stopButton_->setEnabled(false);
        urlEdit_->setEnabled(true);
        return;
    }
    QDir().mkpath(novelDir);

    // ルビCSVは辞書ビルド対象の seedDir 直下（*.csv ワイルドカードでMeCab辞書CSVとして
    // 誤読み込みされてしまう）を避け、専用サブフォルダに保存する。
    // 辞書ビルドフォルダが未設定の場合はルビ抽出自体をスキップする（本文取得は継続）。
    const QString seedDir = workDir + "/seed";
    const QString rubyDir = seedDir + "/webnovel_ruby";
    if (!workDir.isEmpty()) {
        QDir().mkpath(workDir);
        QDir().mkpath(seedDir);
        QDir().mkpath(rubyDir);
    }

    const QString safeTitle = sanitizeFileName(workTitle_);
    // outputFile_はファイル名の保持のみに使い、常時openしたままにはしない
    // （appendOutput()で書き込みの都度open/closeする。理由は下記コメント参照）
    outputFile_.setFileName(novelDir + "/" + safeTitle + ".txt");

    // キャンバスにこのファイルパスを関連付けておく。appendTextAtEnd()での追記は
    // キャンバスの編集フラグを立てるため、これをしておかないと閉じる際の未保存確認で
    // 保存先パスが空のまま保存を試みて失敗する（".tmp"という名前のテンポラリファイルだけ
    // 作られて本来のファイルへリネームできない不具合の原因だった）。
    // また、outputFile_を常時openしたままにしないのも同じ理由：TextCanvas側の保存
    // （閉じる際の上書き保存）はファイルの削除→リネームを行うため、このファイルが
    // 別ハンドルでopenされたままだとWindowsのファイルロックで削除・リネームに失敗する。
    if (canvas_) canvas_->setAssociatedFilePath(outputFile_.fileName());

    // 目視選別用（.csv だと MeCab辞書ビルドに誤読み込みされるため拡張子は .tsv）。
    // 辞書ビルドフォルダ未設定時はルビファイルを開かない（isOpen()==falseのまま→書き込みはスキップされる）。
    if (!workDir.isEmpty()) {
        const QString reviewPath = rubyDir + "/" + safeTitle + ".tsv";
        const bool reviewExists = QFileInfo::exists(reviewPath) && QFileInfo(reviewPath).size() > 0;
        reviewFile_.setFileName(reviewPath);
        reviewFile_.open(QIODevice::Append);
        if (!reviewExists) {
            reviewFile_.write("surface,reading,episode_no,episode_title,context\n");
        }

        // MeCab辞書CSV形式のルビ候補（x接頭辞で無効化済み）。正しい辞書CSVフォーマットなので
        // 誤って辞書ビルドに読み込まれても壊れない（無効エントリとして無視されるだけ）
        const QString dicCsvPath = rubyDir + "/" + safeTitle + ".csv";
        dicCsvFile_.setFileName(dicCsvPath);
        dicCsvFile_.open(QIODevice::Append);
    }

    // レジュームファイル（前回取得済み話の記録）を確認し、続きから取得できるようにする
    resumeFilePath_ = novelDir + "/" + safeTitle + ".resume.json";
    currentIndex_ = 0;
    int resumedFromCount = -1;  // -1: レジューム情報なし（初回取得）

    QFile resumeFile(resumeFilePath_);
    if (resumeFile.open(QIODevice::ReadOnly)) {
        const QJsonObject resumeObj = QJsonDocument::fromJson(resumeFile.readAll()).object();
        resumeFile.close();
        const QString lastEpisodeId = resumeObj.value("lastEpisodeId").toString();
        if (!lastEpisodeId.isEmpty()) {
            const int idx = episodeIds_.indexOf(lastEpisodeId);
            currentIndex_ = (idx >= 0)
                ? idx + 1
                : qBound(0, resumeObj.value("lastEpisodeIndex").toInt(-1) + 1, episodeIds_.size());
            resumedFromCount = currentIndex_;
        }
    }

    progressBar_->setMaximum(episodeIds_.size());
    progressBar_->setValue(currentIndex_);

    if (resumedFromCount >= 0 && currentIndex_ >= episodeIds_.size()) {
        finishFetch(tr("%1 : 既に最新話まで取得済みです（全%2話、新章なし）")
                        .arg(workTitle_).arg(episodeIds_.size()));
        startButton_->setEnabled(true);
        stopButton_->setEnabled(false);
        urlEdit_->setEnabled(true);
        return;
    }

    statusLabel_->setText(resumedFromCount >= 0
        ? tr("%1 : 前回%2話まで取得済み。続き（%3話目〜全%4話）を取得します")
              .arg(workTitle_).arg(resumedFromCount).arg(resumedFromCount + 1).arg(episodeIds_.size())
        : tr("%1 : 全%2話の取得を開始します").arg(workTitle_).arg(episodeIds_.size()));

    // カーソル（＝読み上げ位置）を動かさない方針のため、ここでの moveCursorToEnd() は行わない。
    // 実際の末尾追記は appendOutput() -> TextCanvas::appendTextAtEnd() が退避・復元しつつ行う。
    fetchNextEpisode();
}

void WebNovelFetchDialog::startNarouTocFetch(const QString& ncode, int page)
{
    workId_ = ncode;  // なろうではworkId_にncodeを保持する（カクヨムの数値IDと役割は同じ）

    const QString url = (page <= 1)
        ? QString("https://ncode.syosetu.com/%1/").arg(ncode)
        : QString("https://ncode.syosetu.com/%1/?p=%2").arg(ncode).arg(page);
    QNetworkRequest req((QUrl(url)));
    req.setRawHeader("User-Agent", kUserAgent);

    QNetworkReply* reply = nam_->get(req);
    activeReply_ = reply;
    ++s_activeFetchCount;
    connect(reply, &QNetworkReply::finished, this, [this, reply, page]() {
        onNarouTocFinished(reply, page);
    });
}

void WebNovelFetchDialog::onNarouTocFinished(QNetworkReply* reply, int page)
{
    reply->deleteLater();
    if (activeReply_ == reply) activeReply_ = nullptr;
    --s_activeFetchCount;

    if (stopped_) return;

    if (reply->error() != QNetworkReply::NoError) {
        finishFetch(tr("目次の取得に失敗しました: %1").arg(reply->errorString()));
        startButton_->setEnabled(true);
        stopButton_->setEnabled(false);
        urlEdit_->setEnabled(true);
        return;
    }

    const QString html = QString::fromUtf8(reply->readAll());

    if (page == 1) {
        static const QRegularExpression titleRe(R"(<h1 class="p-novel__title[^"]*">(.*?)</h1>)");
        const QRegularExpressionMatch tm = titleRe.match(html);
        if (!tm.hasMatch()) {
            finishFetch(tr("作品タイトルの解析に失敗しました。ページ構造が変わった可能性があります。"));
            startButton_->setEnabled(true);
            stopButton_->setEnabled(false);
            urlEdit_->setEnabled(true);
            return;
        }
        workTitle_ = unescapeHtml(stripTags(tm.captured(1)));
        if (canvas_) canvas_->setDisplayTitle(workTitle_);
        episodeIds_.clear();
        narouIsTanpen_ = false;

        // 話一覧(p-eplist__sublist)が存在しない＝短編（TOCページ自体が本文）。
        // この場合は本文を取得済みなので再取得せず、そのままHTMLを保持しておく。
        if (!html.contains(QLatin1String("p-eplist__sublist"))) {
            narouIsTanpen_ = true;
            narouTanpenHtml_ = html;
            episodeIds_ << QStringLiteral("1");
            finalizeTocAndStartFetching();
            return;
        }
    }

    // 連載: このページに含まれる話番号（/{ncode}/{N}/ のN）を抽出
    const QRegularExpression epRe(
        QString(R"(<a href="/%1/(\d+)/" class="p-eplist__subtitle")")
            .arg(QRegularExpression::escape(workId_)));
    auto epIt = epRe.globalMatch(html);
    while (epIt.hasNext()) {
        episodeIds_ << epIt.next().captured(1);
    }

    // 次ページの有無を確認（100話/ページ、"最後へ"リンクの?p=N番号で最終ページを判定）
    static const QRegularExpression lastPageRe(R"re(\?p=(\d+)"\s+class="c-pager__item--last")re");
    const QRegularExpressionMatch lastM = lastPageRe.match(html);
    const int lastPage = lastM.hasMatch() ? lastM.captured(1).toInt() : 1;

    if (page < lastPage) {
        startNarouTocFetch(workId_, page + 1);
        return;
    }

    if (episodeIds_.isEmpty()) {
        finishFetch(tr("話一覧が取得できませんでした。"));
        startButton_->setEnabled(true);
        stopButton_->setEnabled(false);
        urlEdit_->setEnabled(true);
        return;
    }

    finalizeTocAndStartFetching();
}

void WebNovelFetchDialog::fetchNextEpisode()
{
    if (stopped_) return;

    if (currentIndex_ >= episodeIds_.size()) {
        finishFetch(tr("完了しました（全%1話）").arg(episodeIds_.size()));
        startButton_->setEnabled(true);
        stopButton_->setEnabled(false);
        urlEdit_->setEnabled(true);
        return;
    }

    statusLabel_->setText(tr("%1 / %2話 取得中...").arg(currentIndex_ + 1).arg(episodeIds_.size()));

    if (site_ == NovelSite::Narou && narouIsTanpen_) {
        // 短編は目次取得時点で既に本文HTMLを得ているため、再取得せず即処理する
        processNarouTanpenBody();
        return;
    }

    const QString url = (site_ == NovelSite::Kakuyomu)
        ? QString("https://kakuyomu.jp/works/%1/episodes/%2").arg(workId_, episodeIds_[currentIndex_])
        : QString("https://ncode.syosetu.com/%1/%2/").arg(workId_, episodeIds_[currentIndex_]);
    QNetworkRequest req((QUrl(url)));
    req.setRawHeader("User-Agent", kUserAgent);

    QNetworkReply* reply = nam_->get(req);
    activeReply_ = reply;
    ++s_activeFetchCount;
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        onEpisodeFinished(reply);
    });
}

void WebNovelFetchDialog::processNarouTanpenBody()
{
    // 短編（目次取得時点で既に得ている本文HTMLを再取得せず処理する）
    QString episodeTitle;
    QString bodyText;
    parseNarouEpisodeHtml(narouTanpenHtml_, 1, episodeTitle, bodyText);
    if (episodeTitle.isEmpty()) episodeTitle = workTitle_;

    const QString chunk = wrapParagraphForDisplay(episodeTitle) + "\n\n" + bodyText + "\n\n";
    appendOutput(chunk);

    progressBar_->setValue(1);
    statusLabel_->setText(tr("取得完了（短編）"));

    ++currentIndex_;
    saveResumeState();
    scheduleNextFetch();
}

void WebNovelFetchDialog::onEpisodeFinished(QNetworkReply* reply)
{
    reply->deleteLater();
    if (activeReply_ == reply) activeReply_ = nullptr;
    --s_activeFetchCount;

    if (stopped_) return;

    const int episodeNo = currentIndex_ + 1;

    if (reply->error() != QNetworkReply::NoError) {
        statusLabel_->setText(tr("%1話目の取得に失敗、スキップします: %2")
                                   .arg(episodeNo).arg(reply->errorString()));
        ++currentIndex_;
        saveResumeState();  // 失敗話も「処理済み」として記録し、次回以降リトライループしないようにする
        QTimer::singleShot(kEpisodeWaitMs, this, &WebNovelFetchDialog::fetchNextEpisode);
        return;
    }

    const QString html = QString::fromUtf8(reply->readAll());

    QString episodeTitle;
    QString bodyText;
    if (site_ == NovelSite::Kakuyomu) {
        parseKakuyomuEpisodeHtml(html, episodeNo, episodeTitle, bodyText);
    } else {
        parseNarouEpisodeHtml(html, episodeNo, episodeTitle, bodyText);
    }

    // 話タイトルも本文と同じく30文字で折り返す（長いタイトルだけ折り返し漏れして
    // 横スクロールバーが伸びる不具合があったため）
    const QString chunk = wrapParagraphForDisplay(episodeTitle) + "\n\n" + bodyText + "\n\n";
    appendOutput(chunk);

    progressBar_->setValue(episodeNo);
    statusLabel_->setText(tr("%1 / %2話 完了").arg(episodeNo).arg(episodeIds_.size()));

    ++currentIndex_;
    saveResumeState();
    scheduleNextFetch();
}

void WebNovelFetchDialog::parseKakuyomuEpisodeHtml(const QString& html, int episodeNo,
                                                    QString& outTitle, QString& outBody)
{
    // 話タイトル
    static const QRegularExpression titleRe(
        R"(<p class="widget-episodeTitle[^"]*"[^>]*>(.*?)</p>)");
    if (const auto tm = titleRe.match(html); tm.hasMatch()) {
        outTitle = unescapeHtml(stripTags(tm.captured(1)));
    }

    // 本文div抽出（widget-episodeBody は入れ子divを含まないため、直後の最初の</div>まで）
    const int bodyKeyIdx = html.indexOf("widget-episodeBody js-episode-body");
    if (bodyKeyIdx < 0) return;

    const int tagOpenEnd = html.indexOf('>', bodyKeyIdx) + 1;
    const int bodyEnd = html.indexOf("</div>", tagOpenEnd);
    const QString bodyHtml = (tagOpenEnd > 0 && bodyEnd > tagOpenEnd)
        ? html.mid(tagOpenEnd, bodyEnd - tagOpenEnd) : QString();

    static const QRegularExpression pRe(R"(<p\b([^>]*)>(.*?)</p>)");
    static const QRegularExpression rubyRe(
        R"(<ruby><rb>(.*?)</rb><rp>[^<]*</rp><rt>(.*?)</rt><rp>[^<]*</rp></ruby>)");

    QStringList bodyLines;
    auto pIt = pRe.globalMatch(bodyHtml);
    while (pIt.hasNext()) {
        const QRegularExpressionMatch pm = pIt.next();
        const QString attrs = pm.captured(1);
        const QString inner = pm.captured(2);

        if (attrs.contains(QLatin1String("class=\"blank\""))) {
            bodyLines << QString();
            continue;
        }

        // ルビ抽出（本文置換前に、この段落のプレーンテキストをcontextとして使う）
        QString plain = inner;
        plain.replace(rubyRe, QStringLiteral("\\1"));
        plain = unescapeHtml(stripTags(plain));

        auto rubyIt = rubyRe.globalMatch(inner);
        while (rubyIt.hasNext()) {
            const QRegularExpressionMatch rm = rubyIt.next();
            const QString surface = unescapeHtml(stripTags(rm.captured(1)));
            const QString reading = unescapeHtml(stripTags(rm.captured(2)));
            if (!surface.isEmpty() && !reading.isEmpty()) {
                appendRubyRow(surface, reading, episodeNo, outTitle, plain);
            }
        }

        bodyLines << wrapParagraphForDisplay(plain);
    }
    outBody = bodyLines.join('\n');
}

void WebNovelFetchDialog::parseNarouEpisodeHtml(const QString& html, int episodeNo,
                                                 QString& outTitle, QString& outBody)
{
    static const QRegularExpression titleRe(R"(<h1 class="p-novel__title[^"]*">(.*?)</h1>)");
    if (const auto tm = titleRe.match(html); tm.hasMatch()) {
        outTitle = unescapeHtml(stripTags(tm.captured(1)));
    }

    // 本文は最大3つの兄弟div（前書き・本文・あとがき、いずれもDOM順）に分かれる。
    // なろうのルビは<rb>を使わない点がカクヨムと異なる。
    static const QRegularExpression sectionRe(
        R"(<div class="js-novel-text p-novel__text( p-novel__text--(?:preface|afterword))?">)");
    static const QRegularExpression pRe(R"(<p\b[^>]*>(.*?)</p>)");
    static const QRegularExpression rubyRe(
        R"(<ruby>(.*?)<rp>[^<]*</rp><rt>(.*?)</rt><rp>[^<]*</rp></ruby>)");

    QStringList prefaceLines, bodyLines, afterwordLines;

    auto secIt = sectionRe.globalMatch(html);
    while (secIt.hasNext()) {
        const QRegularExpressionMatch sm = secIt.next();
        const QString modifier = sm.captured(1);  // "", " p-novel__text--preface", " p-novel__text--afterword"
        const int tagOpenEnd = sm.capturedEnd(0);
        const int sectionEnd = html.indexOf("</div>", tagOpenEnd);
        if (sectionEnd < 0) continue;
        const QString sectionHtml = html.mid(tagOpenEnd, sectionEnd - tagOpenEnd);

        QStringList* targetLines = &bodyLines;
        if (modifier.contains(QLatin1String("preface"))) targetLines = &prefaceLines;
        else if (modifier.contains(QLatin1String("afterword"))) targetLines = &afterwordLines;

        auto pIt = pRe.globalMatch(sectionHtml);
        while (pIt.hasNext()) {
            const QRegularExpressionMatch pm = pIt.next();
            const QString inner = pm.captured(1);

            // ルビ抽出（本文置換前に、この段落のプレーンテキストをcontextとして使う）
            QString plain = inner;
            plain.replace(rubyRe, QStringLiteral("\\1"));
            plain = unescapeHtml(stripTags(plain));  // <p id="LN"><br /></p>の空行はここで空文字列になる

            auto rubyIt = rubyRe.globalMatch(inner);
            while (rubyIt.hasNext()) {
                const QRegularExpressionMatch rm = rubyIt.next();
                const QString surface = unescapeHtml(stripTags(rm.captured(1)));
                const QString reading = unescapeHtml(stripTags(rm.captured(2)));
                if (!surface.isEmpty() && !reading.isEmpty()) {
                    appendRubyRow(surface, reading, episodeNo, outTitle, plain);
                }
            }

            *targetLines << wrapParagraphForDisplay(plain);
        }
    }

    QStringList sections;
    if (!prefaceLines.isEmpty()) sections << prefaceLines.join('\n');
    sections << bodyLines.join('\n');
    if (!afterwordLines.isEmpty()) sections << afterwordLines.join('\n');
    outBody = sections.join(QStringLiteral("\n\n"));
}

void WebNovelFetchDialog::populateUrlMru(const QString& preselectTitle)
{
    // Web小説取得の保存先フォルダに残っている *.resume.json を新しい順（＝最後に取得した順）に
    // 並べてURLコンボボックスに列挙する。再検索してURLをコピーし直す手間をなくすため。
    const QString novelDir = ProfileManager::instance().settings().oper.novelSaveFolder;
    if (novelDir.isEmpty()) return;

    QDir dir(novelDir);
    QFileInfoList resumeFiles = dir.entryInfoList(QStringList() << "*.resume.json",
                                                   QDir::Files, QDir::Time | QDir::Reversed);  // 更新日時の新しい順

    int preselectIndex = -1;
    for (const QFileInfo& fi : resumeFiles) {
        QFile f(fi.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly)) continue;
        const QJsonObject obj = QJsonDocument::fromJson(f.readAll()).object();
        f.close();

        const QString workId = obj.value("workId").toString();
        const QString workTitle = obj.value("workTitle").toString();
        if (workId.isEmpty()) continue;

        // {作品名}.resume.json の {作品名} 部分（sanitizeFileName済みのタイトル）で照合する
        QString safeTitle = fi.fileName();
        safeTitle.chop(QStringLiteral(".resume.json").length());

        // "site"フィールドが無い場合（このフィールド追加前の旧resumeファイル）は
        // カクヨムとして扱う（従来カクヨムのみ対応だったため）
        const QString siteStr = obj.value("site").toString();
        const QString url = (siteStr == QStringLiteral("narou"))
            ? QString("https://ncode.syosetu.com/%1/").arg(workId)
            : QString("https://kakuyomu.jp/works/%1").arg(workId);
        const QString label = workTitle.isEmpty() ? url : tr("%1 - %2").arg(workTitle, url);
        urlEdit_->addItem(label);
        if (!preselectTitle.isEmpty() && safeTitle == preselectTitle)
            preselectIndex = urlEdit_->count() - 1;
    }

    if (preselectIndex >= 0)
        urlEdit_->setCurrentIndex(preselectIndex);
}

void WebNovelFetchDialog::saveResumeState()
{
    // 取得済み話（currentIndex_-1）を記録。次回起動時、続きの話（新章追加分）だけを取得できるようにする。
    if (resumeFilePath_.isEmpty() || currentIndex_ <= 0 || currentIndex_ > episodeIds_.size())
        return;

    QJsonObject obj;
    obj["workId"] = workId_;
    obj["workTitle"] = workTitle_;
    obj["site"] = (site_ == NovelSite::Narou) ? QStringLiteral("narou") : QStringLiteral("kakuyomu");
    obj["lastEpisodeId"] = episodeIds_[currentIndex_ - 1];
    obj["lastEpisodeIndex"] = currentIndex_ - 1;
    obj["totalEpisodesAtSave"] = episodeIds_.size();

    QFile f(resumeFilePath_);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
        f.close();
    }
}

void WebNovelFetchDialog::finishFetch(const QString& message)
{
    statusLabel_->setText(message);
    if (prefetchTimer_) prefetchTimer_->stop();
    if (outputFile_.isOpen()) outputFile_.close();
    if (reviewFile_.isOpen()) reviewFile_.close();
    if (dicCsvFile_.isOpen()) dicCsvFile_.close();
}

void WebNovelFetchDialog::appendOutput(const QString& text)
{
    if (canvas_) {
        // 再生中の読み上げ位置（カーソル）を動かさずに末尾へ追記する
        canvas_->appendTextAtEnd(text);
    }
    // 書き込みの都度open→write→closeする（常時openにしない）。
    // アプリ終了時にTextCanvas側が同じファイルへ上書き保存しようとした際、
    // このファイルが別ハンドルでopenされたままだと削除・リネームに失敗するため。
    if (outputFile_.open(QIODevice::Append)) {
        outputFile_.write(text.toUtf8());
        outputFile_.flush();
        outputFile_.close();
        // この追記分は既にファイルへ直接書き込み済み（安全に永続化済み）なので、
        // canvas_->appendTextAtEnd()が立てたmodifiedCountの増分だけを打ち消す。
        // ユーザーが別途キャンバス上で手動編集していた場合はそちらのフラグは
        // 残るため、閉じる際の未保存確認は実際の手動編集がある場合のみ出る。
        if (canvas_) canvas_->cancelLastAutoSavedModification();
    }
}

void WebNovelFetchDialog::appendRubyRow(const QString& surface, const QString& reading,
                                         int episodeNo, const QString& episodeTitle,
                                         const QString& context)
{
    if (reviewFile_.isOpen()) {
        const QString line = QStringList{
            csvEscape(surface),
            csvEscape(reading),
            QString::number(episodeNo),
            csvEscape(episodeTitle),
            csvEscape(context)
        }.join(',') + "\n";

        reviewFile_.write(line.toUtf8());
        reviewFile_.flush();
    }

    if (dicCsvFile_.isOpen() && !surface.contains(',') && !reading.contains(',')) {
        // MeCab辞書CSV正規形式（x接頭辞で無効化）。目視確認後、有効化したい行だけ
        // 先頭の x を外して本来の辞書CSVへ移す運用を想定
        const QString dicLine = QStringLiteral("x%1,1285,1285,15000,名詞,一般,*,*,*,*,%1,%2,%2\n")
            .arg(surface, reading);
        dicCsvFile_.write(dicLine.toUtf8());
        dicCsvFile_.flush();
    }
}

QString WebNovelFetchDialog::sanitizeFileName(QString name)
{
    static const QRegularExpression invalidChars(R"([\\/:*?"<>|])");
    name.replace(invalidChars, QStringLiteral("_"));
    name = name.trimmed();
    if (name.isEmpty()) name = QStringLiteral("untitled");
    return name;
}

QString WebNovelFetchDialog::stripTags(QString html)
{
    static const QRegularExpression tagRe(R"(<[^>]*>)");
    html.remove(tagRe);
    return html;
}

QString WebNovelFetchDialog::unescapeHtml(QString text)
{
    text.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
    text.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
    text.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    text.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
    text.replace(QStringLiteral("&apos;"), QStringLiteral("'"));
    text.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    return text;
}

QString WebNovelFetchDialog::csvEscape(const QString& field)
{
    QString escaped = field;
    escaped.replace(QStringLiteral("\""), QStringLiteral("\"\""));
    return "\"" + escaped + "\"";
}

QString WebNovelFetchDialog::wrapParagraphForDisplay(const QString& paragraph)
{
    // TextCanvasは折り返し表示非対応（横スクロール前提）のため、
    // 取得時点で一定文字数ごとに改行を入れて1行が横に長くなりすぎないようにする
    // （句点・読点ごとの改行だと分割しすぎになるため、PDF抽出と同じ30文字固定幅方式に統一）
    constexpr int kWrapWidth = 30;

    QString result;
    result.reserve(paragraph.size() + paragraph.size() / kWrapWidth + 1);
    int col = 0;
    for (int i = 0; i < paragraph.size(); ++i) {
        result += paragraph.at(i);
        ++col;
        if (col >= kWrapWidth && i + 1 < paragraph.size()) {
            result += QLatin1Char('\n');
            col = 0;
        }
    }
    return result;
}
